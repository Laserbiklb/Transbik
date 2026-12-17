#include "Transform.h"
#include <QPolygonF>
#include <QThread>
#include <QtConcurrent>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace Transform {
namespace {

const double kPi = 3.14159265358979323846;

template <typename F> void parallelRows(int rows, qint64 cells, F &&work) {
    const int threads = std::max(1, QThread::idealThreadCount());
    if (threads == 1 || rows < 32 || cells < 150000) {
        work(0, rows);
        return;
    }
    const int chunk = std::max(8, (rows + threads * 4 - 1) / (threads * 4));
    QList<int> starts;
    for (int y = 0; y < rows; y += chunk)
        starts << y;
    QtConcurrent::blockingMap(starts, [&](int y0) { work(y0, std::min(rows, y0 + chunk)); });
}

// Исходная картинка в дробных числах, цвет умножен на прозрачность (иначе из прозрачных точек в край тянется чёрное),
// и её уменьшенные вдвое, вчетверо и так далее копии: при сильном уменьшении точки берутся из подходящей копии,
// иначе мелкий рисунок превращается в рябь.
struct Level {
    int w = 0, h = 0;
    std::vector<float> v; // w × h × 4
    const float *at(int x, int y) const { return v.data() + (size_t(y) * size_t(w) + size_t(x)) * 4; }
};

struct Source {
    int w = 0, h = 0;
    std::vector<Level> levels;

    explicit Source(const QImage &in) {
        const QImage img = in.format() == QImage::Format_RGBA8888 ? in : in.convertToFormat(QImage::Format_RGBA8888);
        w = img.width();
        h = img.height();
        Level l;
        l.w = w;
        l.h = h;
        l.v.resize(size_t(w) * size_t(h) * 4);
        parallelRows(h, qint64(w) * h, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                const uchar *s = img.constScanLine(y);
                float *d = l.v.data() + size_t(y) * size_t(w) * 4;
                for (int x = 0; x < w; ++x, s += 4, d += 4) {
                    const float a = s[3] * (1.0f / 255.0f);
                    d[0] = s[0] * (1.0f / 255.0f) * a;
                    d[1] = s[1] * (1.0f / 255.0f) * a;
                    d[2] = s[2] * (1.0f / 255.0f) * a;
                    d[3] = a;
                }
            }
        });
        levels.push_back(std::move(l));
    }

    // Достроить уменьшенные копии до номера level включительно (каждая вдвое меньше предыдущей)
    void ensure(int level) {
        while (int(levels.size()) <= level) {
            const Level &p = levels.back();
            if (p.w <= 1 && p.h <= 1)
                break;
            Level l;
            l.w = std::max(1, (p.w + 1) / 2);
            l.h = std::max(1, (p.h + 1) / 2);
            l.v.resize(size_t(l.w) * size_t(l.h) * 4);
            for (int y = 0; y < l.h; ++y) {
                const int ya = std::min(p.h - 1, y * 2), yb = std::min(p.h - 1, y * 2 + 1);
                float *d = l.v.data() + size_t(y) * size_t(l.w) * 4;
                for (int x = 0; x < l.w; ++x, d += 4) {
                    const int xa = std::min(p.w - 1, x * 2), xb = std::min(p.w - 1, x * 2 + 1);
                    const float *a = p.at(xa, ya), *b = p.at(xb, ya), *c = p.at(xa, yb), *e = p.at(xb, yb);
                    for (int k = 0; k < 4; ++k)
                        d[k] = (a[k] + b[k] + c[k] + e[k]) * 0.25f;
                }
            }
            levels.push_back(std::move(l));
        }
    }
    int lastLevel() const { return int(levels.size()) - 1; }
};

// Веса четырёх соседей для плавной (бикубической) выборки; t — доля пути от второго соседа к третьему
#ifndef CUBIC_A
#define CUBIC_A -0.75f
#endif
inline void cubicWeights(float t, float w[4]) {
    const float a = CUBIC_A, t2 = t * t, t3 = t2 * t;
    w[0] = a * t3 - 2.0f * a * t2 + a * t;
    w[1] = (a + 2.0f) * t3 - (a + 3.0f) * t2 + 1.0f;
    w[2] = -(a + 2.0f) * t3 + (2.0f * a + 3.0f) * t2 - a * t;
    w[3] = -a * t3 + a * t2;
}

// Цвет в точке (x, y) копии level: координаты — в точках этой копии, точка с номером i занимает отрезок от i до i + 1.
// За краем картинки повторяются крайние точки (край картинки рисует не выборка, а подсчёт покрытия).
inline void sample(const Level &l, double x, double y, float out[4]) {
    const double fx = x - 0.5, fy = y - 0.5;
    const double bx = std::floor(fx), by = std::floor(fy);
    const int ix = int(bx), iy = int(by);
    const float tx = float(fx - bx), ty = float(fy - by);
    if (tx < 1e-4f && ty < 1e-4f) { // точно в середине точки — берём её как есть
        const float *p = l.at(std::clamp(ix, 0, l.w - 1), std::clamp(iy, 0, l.h - 1));
        out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; out[3] = p[3];
        return;
    }
    float wx[4], wy[4];
    cubicWeights(tx, wx);
    cubicWeights(ty, wy);
    float acc[4] = {0, 0, 0, 0};
    const bool inside = ix >= 1 && iy >= 1 && ix + 2 < l.w && iy + 2 < l.h;
    for (int j = 0; j < 4; ++j) {
        const int yy = inside ? iy - 1 + j : std::clamp(iy - 1 + j, 0, l.h - 1);
        float row[4] = {0, 0, 0, 0};
        if (inside) {
            const float *p = l.at(ix - 1, yy);
            for (int i = 0; i < 4; ++i, p += 4) {
                row[0] += p[0] * wx[i]; row[1] += p[1] * wx[i]; row[2] += p[2] * wx[i]; row[3] += p[3] * wx[i];
            }
        } else {
            for (int i = 0; i < 4; ++i) {
                const float *p = l.at(std::clamp(ix - 1 + i, 0, l.w - 1), yy);
                row[0] += p[0] * wx[i]; row[1] += p[1] * wx[i]; row[2] += p[2] * wx[i]; row[3] += p[3] * wx[i];
            }
        }
        acc[0] += row[0] * wy[j]; acc[1] += row[1] * wy[j]; acc[2] += row[2] * wy[j]; acc[3] += row[3] * wy[j];
    }
    out[0] = acc[0]; out[1] = acc[1]; out[2] = acc[2]; out[3] = acc[3];
}

// То же, но проще и быстрее — по четырём ближайшим точкам. Для уменьшения: там резкость задаёт не выборка, а веса
// (см. shrinkWeight), и выборок на точку много.
inline void sampleLinear(const Level &l, double x, double y, float out[4]) {
    const double fx = x - 0.5, fy = y - 0.5;
    const double bx = std::floor(fx), by = std::floor(fy);
    const float tx = float(fx - bx), ty = float(fy - by);
    const int x0 = std::clamp(int(bx), 0, l.w - 1), x1 = std::clamp(int(bx) + 1, 0, l.w - 1);
    const int y0 = std::clamp(int(by), 0, l.h - 1), y1 = std::clamp(int(by) + 1, 0, l.h - 1);
    const float *a = l.at(x0, y0), *b = l.at(x1, y0), *c = l.at(x0, y1), *d = l.at(x1, y1);
    const float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
    for (int k = 0; k < 4; ++k)
        out[k] = a[k] * w00 + b[k] * w10 + c[k] * w01 + d[k] * w11;
}

// Вес выборки при уменьшении: t — расстояние от середины точки результата в точках результата (от −2 до 2).
// Это та же плавная кривая, что и при обычной выборке, только растянутая на размер точки результата: мелкий рисунок
// (растр, штриховка) сливается в ровный тон без волн, а края при этом остаются чёткими, не мыльными.
inline float shrinkWeight(double t) {
    const double x = std::abs(t);
    if (x < 1.0)
        return float((1.5 * x - 2.5) * x * x + 1.0);
    if (x < 2.0)
        return float(((-0.5 * x + 2.5) * x - 4.0) * x + 2.0);
    return 0.0f;
}

// Готовую точку (цвет умножен на прозрачность, 0…1) — в байты RGBA
inline void store(const float acc[4], uchar *d) {
    const float a = std::clamp(acc[3], 0.0f, 1.0f);
    const int alpha = int(a * 255.0f + 0.5f);
    if (alpha == 0) {
        d[0] = d[1] = d[2] = d[3] = 0;
        return;
    }
    for (int c = 0; c < 3; ++c)
        d[c] = uchar(std::clamp(acc[c] / a, 0.0f, 1.0f) * 255.0f + 0.5f);
    d[3] = uchar(alpha);
}

// Точка результата → точка исходной картинки
struct Inverse {
    double m11, m12, m13, m21, m22, m23, m31, m32, m33;
    bool projective;
    explicit Inverse(const QTransform &inv)
        : m11(inv.m11()), m12(inv.m12()), m13(inv.m13()), m21(inv.m21()), m22(inv.m22()), m23(inv.m23()),
          m31(inv.m31()), m32(inv.m32()), m33(inv.m33()), projective(!inv.isAffine()) {}
    inline void map(double x, double y, double &sx, double &sy) const {
        sx = m11 * x + m21 * y + m31;
        sy = m12 * x + m22 * y + m32;
        if (projective) {
            const double w = m13 * x + m23 * y + m33;
            sx /= w;
            sy /= w;
        }
    }
};

// Номер уменьшенной копии для уменьшения в minify раз: остаток уменьшения (меньше двух раз) добирается несколькими
// выборками на точку
inline int levelFor(double minify, int last) {
    if (minify < 2.0)
        return 0;
    return std::clamp(int(std::floor(std::log2(minify))), 0, last);
}

// Как точка результата ложится на исходную картинку: du и dv — на сколько точек исходной картинки сдвигает шаг
// по результату вправо и вниз. Отсюда — два взаимно перпендикулярных направления на результате (v1 и v2) и во сколько
// раз картинка сжимается вдоль каждого (s1 ≥ s2). Больше единицы — картинка в этом направлении уменьшается.
const int kEdgeProbes = 8;  // у края картинки доля накрытия точки считается по 8 × 8 пробам
const int kMaxSamples = 8; // по одному направлению при уменьшении: до 16 выборок
const int kMargin = 2;     // запас листа: при уменьшении край картинки может выйти на две точки наружу
const double kShrink = 1.02; // сжатие сильнее этого считается уменьшением
struct Footprint {
    double s1, s2;
    double v1x, v1y; // v2 = (−v1y, v1x)
};
inline Footprint footprint(double dux, double duy, double dvx, double dvy) {
    const double a = dux * dux + duy * duy, b = dux * dvx + duy * dvy, c = dvx * dvx + dvy * dvy;
    const double half = 0.5 * (a + c), diff2 = 0.25 * (a - c) * (a - c) + b * b;
    Footprint f{1, 1, 1, 0};
    // быстрый выход: наибольшее сжатие не больше порога — направление не понадобится (так у поворота и увеличения)
    if (half + std::sqrt(diff2) <= kShrink * kShrink) {
        f.s1 = f.s2 = 1.0;
        return f;
    }
    const double diff = std::sqrt(diff2);
    f.s1 = std::sqrt(std::max(0.0, half + diff));
    f.s2 = std::sqrt(std::max(0.0, half - diff));
    const double angle = 0.5 * std::atan2(2.0 * b, a - c);
    f.v1x = std::cos(angle);
    f.v1y = std::sin(angle);
    return f;
}

// Убрать пустую кайму, оставленную про запас
void trimOnce(QImage &image, QPoint &offset) {
    auto emptyRow = [&](int y) {
        const uchar *p = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x)
            if (p[x * 4 + 3])
                return false;
        return true;
    };
    auto emptyCol = [&](int x) {
        for (int y = 0; y < image.height(); ++y)
            if (image.constScanLine(y)[x * 4 + 3])
                return false;
        return true;
    };
    if (image.width() < 3 || image.height() < 3)
        return;
    const int top = emptyRow(0), bottom = emptyRow(image.height() - 1), left = emptyCol(0), right = emptyCol(image.width() - 1);
    if (!(top || bottom || left || right))
        return;
    image = image.copy(left, top, image.width() - left - right, image.height() - top - bottom);
    offset += QPoint(left, top);
}
void trimMargin(QImage &image, QPoint &offset) {
    for (int i = 0; i < kMargin; ++i)
        trimOnce(image, offset);
}


Result applyMatrix(const QImage &image, const QTransform &matrix) {
    Result r;
    const QSize size = image.size();
    if (!isValid(size, matrix))
        return r;
    const std::array<QPointF, 4> c = corners(size, matrix);
    double minX = c[0].x(), maxX = c[0].x(), minY = c[0].y(), maxY = c[0].y();
    for (const QPointF &p : c) {
        minX = std::min(minX, p.x()); maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y()); maxY = std::max(maxY, p.y());
    }
    // запас с каждой стороны: при уменьшении край картинки может выйти наружу; пустое потом срезается
    const int x0 = int(std::floor(minX + 1e-6)) - kMargin, y0 = int(std::floor(minY + 1e-6)) - kMargin;
    const int x1 = int(std::ceil(maxX - 1e-6)) + kMargin, y1 = int(std::ceil(maxY - 1e-6)) + kMargin;
    const int W = std::max(1, x1 - x0), H = std::max(1, y1 - y0);
    if (qint64(W) * H > 400000000LL) // больше 20000 × 20000 — явно ошибка в числах
        return r;
    Source src(image);
    const Inverse inv(matrix.inverted());
    // насколько сильно уменьшается картинка в самом «сжатом» месте — столько уменьшенных копий и понадобится
    {
        double worst = 1;
        for (const QPointF &p : c) {
            double ax, ay, bx, by, cx, cy;
            inv.map(p.x(), p.y(), ax, ay);
            inv.map(p.x() + 1, p.y(), bx, by);
            inv.map(p.x(), p.y() + 1, cx, cy);
            const double s2 = footprint(bx - ax, by - ay, cx - ax, cy - ay).s2;
            if (std::isfinite(s2))
                worst = std::max(worst, s2);
        }
        src.ensure(levelFor(std::min(worst, 4096.0), 30));
    }
    QImage out(W, H, QImage::Format_RGBA8888);
    out.fill(Qt::transparent);
    uchar *bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    const double sw = src.w, sh = src.h;
    // без перспективы картинка ложится везде одинаково — считаем это один раз
    const bool same = !inv.projective;
    const Footprint common = footprint(inv.m11, inv.m12, inv.m21, inv.m22);
    parallelRows(H, qint64(W) * H, [&](int r0, int r1) {
        std::vector<double> top(size_t(W + 1) * 2), bottom(size_t(W + 1) * 2);
        auto cornersOf = [&](int y, std::vector<double> &row) {
            for (int x = 0; x <= W; ++x)
                inv.map(x0 + x, y0 + y, row[size_t(x) * 2], row[size_t(x) * 2 + 1]);
        };
        cornersOf(r0, bottom);
        for (int y = r0; y < r1; ++y) {
            top.swap(bottom);
            cornersOf(y + 1, bottom);
            uchar *d = bits + stride * y;
            for (int x = 0; x < W; ++x, d += 4) {
                const double *a = &top[size_t(x) * 2], *b = a + 2, *e = &bottom[size_t(x) * 2], *f = e + 2;
                const double lox = std::min(std::min(a[0], b[0]), std::min(e[0], f[0])), hix = std::max(std::max(a[0], b[0]), std::max(e[0], f[0]));
                const double loy = std::min(std::min(a[1], b[1]), std::min(e[1], f[1])), hiy = std::max(std::max(a[1], b[1]), std::max(e[1], f[1]));
                const Footprint fp = same ? common
                                          : footprint(0.5 * ((b[0] - a[0]) + (f[0] - e[0])), 0.5 * ((b[1] - a[1]) + (f[1] - e[1])),
                                                      0.5 * ((e[0] - a[0]) + (f[0] - b[0])), 0.5 * ((e[1] - a[1]) + (f[1] - b[1])));
                const bool shrink1 = fp.s1 > kShrink, shrink2 = fp.s2 > kShrink;
                if (!(hix > 0 && lox < sw && hiy > 0 && loy < sh))
                    continue; // точка целиком мимо картинки
                // Цвет и край считаются раздельно. Край: какая доля точки накрыта картинкой (у края — 8 × 8 проб) —
                // он всегда чёткий и гладкий, при любом масштабе. Цвет: за краем картинки повторяются её крайние точки,
                // поэтому у края он не блёкнет и не размывается в прозрачное.
                const bool interior = lox >= -1e-7 && hix <= sw + 1e-7 && loy >= -1e-7 && hiy <= sh + 1e-7;
                float cover = 1.0f;
                if (!interior) {
                    int in = 0;
                    for (int j = 0; j < kEdgeProbes; ++j)
                        for (int i = 0; i < kEdgeProbes; ++i) {
                            double sx, sy;
                            inv.map(x0 + x + (i + 0.5) / kEdgeProbes, y0 + y + (j + 0.5) / kEdgeProbes, sx, sy);
                            in += sx >= 0 && sx <= sw && sy >= 0 && sy <= sh;
                        }
                    if (!in)
                        continue;
                    cover = float(in) / float(kEdgeProbes * kEdgeProbes);
                }
                const int level = levelFor(fp.s2, src.lastLevel());
                const double scale = 1.0 / double(1 << level);
                const Level &l = src.levels[size_t(level)];
                float acc[4] = {0, 0, 0, 0};
                const double cx = x0 + x + 0.5, cy = y0 + y + 0.5;
                if (!shrink1) {
                    double sx, sy;
                    inv.map(cx, cy, sx, sy);
                    sample(l, std::clamp(sx, 0.0, sw) * scale, std::clamp(sy, 0.0, sh) * scale, acc);
                } else {
                    // Вдоль направления, где картинка уменьшается, выборки берутся на две точки результата в каждую сторону
                    // с весами shrinkWeight; поперёк, если там уменьшения нет, — одна выборка.
                    double off1[2 * kMaxSamples], off2[2 * kMaxSamples];
                    float wgt1[2 * kMaxSamples], wgt2[2 * kMaxSamples];
                    auto plan = [&](bool shrink, double squeeze, double *off, float *wgt) {
                        if (!shrink) {
                            off[0] = 0.0;
                            wgt[0] = 1.0f;
                            return 1;
                        }
                        // шаг выборок — чуть меньше одной точки той копии картинки, из которой берём
                        const int n = std::clamp(int(std::ceil(5.0 * squeeze * scale)), 4, 2 * kMaxSamples);
                        for (int i = 0; i < n; ++i) {
                            off[i] = -2.0 + (i + 0.5) * 4.0 / n;
                            wgt[i] = shrinkWeight(off[i]);
                        }
                        return n;
                    };
                    const int n1 = plan(true, fp.s1, off1, wgt1), n2 = plan(shrink2, fp.s2, off2, wgt2);
                    const bool plain = shrink2; // уменьшение во все стороны: хватает простой выборки
                    float total = 0;
                    for (int j = 0; j < n2; ++j)
                        for (int i = 0; i < n1; ++i) {
                            const float wgt = wgt1[i] * wgt2[j];
                            total += wgt;
                            double sx, sy;
                            inv.map(cx + off1[i] * fp.v1x - off2[j] * fp.v1y, cy + off1[i] * fp.v1y + off2[j] * fp.v1x, sx, sy);
                            sx = std::clamp(sx, 0.0, sw);
                            sy = std::clamp(sy, 0.0, sh);
                            float px[4];
                            if (plain)
                                sampleLinear(l, sx * scale, sy * scale, px);
                            else
                                sample(l, sx * scale, sy * scale, px);
                            acc[0] += px[0] * wgt; acc[1] += px[1] * wgt; acc[2] += px[2] * wgt; acc[3] += px[3] * wgt;
                        }
                    const float norm = 1.0f / total;
                    acc[0] *= norm; acc[1] *= norm; acc[2] *= norm; acc[3] *= norm;
                }
                if (cover < 1.0f) {
                    acc[0] *= cover; acc[1] *= cover; acc[2] *= cover; acc[3] *= cover;
                }
                store(acc, d);
            }
        }
    });
    r.image = out;
    r.offset = QPoint(x0, y0);
    trimMargin(r.image, r.offset);
    return r;
}

// Плавная кривая через четыре точки подряд (проходит через вторую и третью); t — доля пути между ними
inline QPointF curve(const QPointF &a, const QPointF &b, const QPointF &c, const QPointF &d, double t) {
    const double t2 = t * t, t3 = t2 * t;
    return a * (-0.5 * t3 + t2 - 0.5 * t) + b * (1.5 * t3 - 2.5 * t2 + 1.0) + c * (-1.5 * t3 + 2.0 * t2 + 0.5 * t) + d * (0.5 * t3 - 0.5 * t2);
}

// Узел сетки; за краем сетки — продолжение по прямой (так нетронутая сетка даёт картинку без изменений)
inline QPointF nodeAt(const Mesh &m, int col, int row) {
    auto pick = [&](int c, int r) { return m.at(std::clamp(c, 0, m.cols), std::clamp(r, 0, m.rows)); };
    if (col >= 0 && col <= m.cols && row >= 0 && row <= m.rows)
        return m.at(col, row);
    if (col < 0)
        return nodeAt(m, 0, row) * 2.0 - nodeAt(m, 1, row);
    if (col > m.cols)
        return nodeAt(m, m.cols, row) * 2.0 - nodeAt(m, m.cols - 1, row);
    if (row < 0)
        return pick(col, 0) * 2.0 - pick(col, 1);
    return pick(col, m.rows) * 2.0 - pick(col, m.rows - 1);
}

const int kSub = 4;       // деформация сеткой: 4 × 4 выборки на точку
const int kBandRows = 32; // считается полосами по 32 строки: память не растёт с размером страницы

struct Vertex {
    float sx, sy; // место в исходной картинке
    float dx, dy; // место в результате
};

Result applyMesh(const QImage &image, const Params &params) {
    Result r;
    const QSize size = image.size();
    const Mesh &mesh = params.mesh;
    const QTransform &matrix = params.matrix;
    const bool projective = !matrix.isAffine();
    // куда попадает точка сетки на странице; false — ушла «за горизонт»
    auto place = [&](double u, double v, double &dx, double &dy) {
        const QPointF p = meshPoint(mesh, u, v);
        if (projective) {
            const double w = matrix.m13() * p.x() + matrix.m23() * p.y() + matrix.m33();
            if (!(w > 1e-9))
                return false;
        }
        const QPointF q = matrix.map(p);
        dx = q.x();
        dy = q.y();
        return std::isfinite(dx) && std::isfinite(dy);
    };
    if (!matrix.isInvertible())
        return r;
    // грубая прикидка размера результата — чтобы выбрать, на сколько мелких клеток резать поверхность
    double minX = 1e300, maxX = -1e300, minY = 1e300, maxY = -1e300;
    {
        const int nu = mesh.cols * 8, nv = mesh.rows * 8;
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i) {
                double dx, dy;
                if (!place(double(i) / nu, double(j) / nv, dx, dy))
                    return r;
                minX = std::min(minX, dx); maxX = std::max(maxX, dx);
                minY = std::min(minY, dy); maxY = std::max(maxY, dy);
            }
    }
    if (!(maxX - minX < 20000 && maxY - minY < 20000))
        return r;
    // клетки около двух точек результата: внутри такой клетки поверхность уже неотличима от плоской
    const int nu = std::clamp(int(std::ceil((maxX - minX) / 2.0)), mesh.cols * 8, 4096);
    const int nv = std::clamp(int(std::ceil((maxY - minY) / 2.0)), mesh.rows * 8, 4096);
    std::vector<Vertex> verts(size_t(nu + 1) * size_t(nv + 1));
    std::atomic<bool> ok{true};
    parallelRows(nv + 1, qint64(nu + 1) * (nv + 1) * 8, [&](int j0, int j1) {
        for (int j = j0; j < j1; ++j)
            for (int i = 0; i <= nu; ++i) {
                const double u = double(i) / nu, v = double(j) / nv;
                double dx, dy;
                if (!place(u, v, dx, dy)) {
                    ok = false;
                    return;
                }
                verts[size_t(j) * size_t(nu + 1) + size_t(i)] = {float(u * size.width()), float(v * size.height()), float(dx), float(dy)};
            }
    });
    if (!ok)
        return r;
    minX = minY = 1e300;
    maxX = maxY = -1e300;
    const size_t cellRows = size_t(nv);
    std::vector<float> rowLo(cellRows, 0.0f), rowHi(cellRows, 0.0f); // от какой до какой строки результата тянется ряд клеток
    for (int j = 0; j <= nv; ++j) {
        float lo = 1e30f, hi = -1e30f;
        for (int i = 0; i <= nu; ++i) {
            const Vertex &vx = verts[size_t(j) * size_t(nu + 1) + size_t(i)];
            minX = std::min(minX, double(vx.dx)); maxX = std::max(maxX, double(vx.dx));
            lo = std::min(lo, vx.dy); hi = std::max(hi, vx.dy);
        }
        minY = std::min(minY, double(lo)); maxY = std::max(maxY, double(hi));
        if (j < nv) { rowLo[size_t(j)] = lo; rowHi[size_t(j)] = hi; }
        if (j > 0) {
            rowLo[size_t(j - 1)] = std::min(rowLo[size_t(j - 1)], lo);
            rowHi[size_t(j - 1)] = std::max(rowHi[size_t(j - 1)], hi);
        }
    }
    // запас с каждой стороны (как в applyMatrix); пустое потом срезается
    const int x0 = int(std::floor(minX + 1e-4)) - kMargin, y0 = int(std::floor(minY + 1e-4)) - kMargin;
    const int W = std::max(1, int(std::ceil(maxX - 1e-4)) + kMargin - x0), H = std::max(1, int(std::ceil(maxY - 1e-4)) + kMargin - y0);
    Source src(image);
    // самое сильное уменьшение: по клеткам
    {
        double worst = 1;
        for (int j = 0; j < nv; j += std::max(1, nv / 64))
            for (int i = 0; i < nu; i += std::max(1, nu / 64)) {
                const Vertex &a = verts[size_t(j) * size_t(nu + 1) + size_t(i)], &b = verts[size_t(j) * size_t(nu + 1) + size_t(i + 1)];
                const Vertex &c = verts[size_t(j + 1) * size_t(nu + 1) + size_t(i)];
                const double srcArea = double(b.sx - a.sx) * double(c.sy - a.sy);
                const double dstArea = std::abs(double(b.dx - a.dx) * double(c.dy - a.dy) - double(b.dy - a.dy) * double(c.dx - a.dx));
                if (dstArea > 1e-6)
                    worst = std::max(worst, std::sqrt(srcArea / dstArea));
            }
        src.ensure(levelFor(std::min(worst * 1.5, 4096.0), 30));
    }
    QImage out(W, H, QImage::Format_RGBA8888);
    out.fill(Qt::transparent);
    uchar *bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    const int bands = (H + kBandRows - 1) / kBandRows;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    auto band = [&](int index) {
        const int by0 = index * kBandRows, by1 = std::min(H, by0 + kBandRows);
        // лист выборок полосы — с запасом в две точки результата со всех сторон: при уменьшении точка собирает соседей
        const int bw = (W + 2 * kMargin) * kSub, bh = (by1 - by0 + 2 * kMargin) * kSub;
        const double originX = x0 - kMargin, originY = y0 + by0 - kMargin;
        std::vector<float> uv(size_t(bw) * size_t(bh) * 2, nan); // для каждой выборки — место в исходной картинке
        const float bandTop = float(originY), bandBottom = float(y0 + by1 + kMargin);
        auto triangle = [&](const Vertex &a, const Vertex &b, const Vertex &c) {
            // в координатах выборок листа: выборка (i, j) стоит в точке (i + 0,5, j + 0,5)
            const double ax = (double(a.dx) - originX) * kSub, ay = (double(a.dy) - originY) * kSub;
            const double bx = (double(b.dx) - originX) * kSub, bY = (double(b.dy) - originY) * kSub;
            const double cx = (double(c.dx) - originX) * kSub, cy = (double(c.dy) - originY) * kSub;
            const double area = (bx - ax) * (cy - ay) - (bY - ay) * (cx - ax);
            if (std::abs(area) < 1e-12)
                return;
            const int ix0 = std::max(0, int(std::floor(std::min({ax, bx, cx}) - 0.5))), ix1 = std::min(bw - 1, int(std::ceil(std::max({ax, bx, cx}) - 0.5)));
            const int iy0 = std::max(0, int(std::floor(std::min({ay, bY, cy}) - 0.5))), iy1 = std::min(bh - 1, int(std::ceil(std::max({ay, bY, cy}) - 0.5)));
            const double inv = 1.0 / area;
            for (int j = iy0; j <= iy1; ++j) {
                const double py = j + 0.5;
                float *row = uv.data() + (size_t(j) * size_t(bw) + size_t(ix0)) * 2;
                for (int i = ix0; i <= ix1; ++i, row += 2) {
                    const double px = i + 0.5;
                    const double w0 = ((bx - px) * (cy - py) - (bY - py) * (cx - px)) * inv;
                    const double w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) * inv;
                    const double w2 = 1.0 - w0 - w1;
                    if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9)
                        continue;
                    row[0] = float(w0 * a.sx + w1 * b.sx + w2 * c.sx);
                    row[1] = float(w0 * a.sy + w1 * b.sy + w2 * c.sy);
                }
            }
        };
        for (int j = 0; j < nv; ++j) {
            if (rowHi[size_t(j)] < bandTop || rowLo[size_t(j)] > bandBottom)
                continue;
            const Vertex *up = verts.data() + size_t(j) * size_t(nu + 1), *down = up + (nu + 1);
            for (int i = 0; i < nu; ++i) {
                const Vertex &a = up[i], &b = up[i + 1], &c = down[i], &d = down[i + 1];
                const float lo = std::min(std::min(a.dy, b.dy), std::min(c.dy, d.dy)), hi = std::max(std::max(a.dy, b.dy), std::max(c.dy, d.dy));
                if (hi < bandTop || lo > bandBottom)
                    continue;
                triangle(a, b, c);
                triangle(b, d, c);
            }
        }
        const float sw = float(src.w), sh = float(src.h);
        // выборка листа с номером (i, j) относительно левого верхнего угла точки (x, y) результата
        auto subAt = [&](int x, int y, int i, int j) {
            return uv.data() + (size_t((y - by0 + kMargin) * kSub + j) * size_t(bw) + size_t((x + kMargin) * kSub + i)) * 2;
        };
        for (int y = by0; y < by1; ++y) {
            uchar *d = bits + stride * y;
            for (int x = 0; x < W; ++x, d += 4) {
                int valid = 0;
                float su = 0, sv = 0, loU = 1e30f, hiU = -1e30f, loV = 1e30f, hiV = -1e30f;
                for (int j = 0; j < kSub; ++j) {
                    const float *p = subAt(x, y, 0, j);
                    for (int i = 0; i < kSub; ++i, p += 2) {
                        if (p[0] != p[0])
                            continue;
                        ++valid;
                        su += p[0]; sv += p[1];
                        loU = std::min(loU, p[0]); hiU = std::max(hiU, p[0]);
                        loV = std::min(loV, p[1]); hiV = std::max(hiV, p[1]);
                    }
                }
                if (!valid)
                    continue; // точка целиком мимо картинки
                // край — доля накрытых выборок своей точки; цвет у края берётся только из накрытых (не блёкнет)
                const float cover = float(valid) / float(kSub * kSub);
                float acc[4] = {0, 0, 0, 0};
                auto finish = [&]() {
                    if (cover < 1.0f) {
                        acc[0] *= cover; acc[1] *= cover; acc[2] *= cover; acc[3] *= cover;
                    }
                    store(acc, d);
                };
                if (hiU - loU <= 1.25f && hiV - loV <= 1.25f) {
                    // картинка здесь не уменьшается — хватает одной выборки по середине накрытой части
                    sample(src.levels[0], std::clamp(double(su) / valid, 0.0, double(sw)), std::clamp(double(sv) / valid, 0.0, double(sh)), acc);
                    finish();
                    continue;
                }
                // Как точка ложится на исходную картинку: по всем выборкам вокруг неё (своим и соседним, на точку в каждую
                // сторону) подбирается плоскость «место на результате → место в картинке». Годится и у края картинки,
                // где части выборок нет.
                Footprint fp{1, 1, 1, 0};
                bool known = false;
                {
                    double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0, sU = 0, sV = 0, sxU = 0, syU = 0, sxV = 0, syV = 0;
                    for (int j = -kSub / 2; j < kSub + kSub / 2; ++j) {
                        const double oy = (j + 0.5) / kSub - 0.5;
                        const float *p = subAt(x, y, -kSub / 2, j);
                        for (int i = -kSub / 2; i < kSub + kSub / 2; ++i, p += 2) {
                            if (p[0] != p[0])
                                continue;
                            const double ox = (i + 0.5) / kSub - 0.5;
                            n += 1; sx += ox; sy += oy; sxx += ox * ox; sxy += ox * oy; syy += oy * oy;
                            sU += p[0]; sV += p[1]; sxU += ox * p[0]; syU += oy * p[0]; sxV += ox * p[1]; syV += oy * p[1];
                        }
                    }
                    if (n >= 6) {
                        const double cxx = sxx - sx * sx / n, cxy = sxy - sx * sy / n, cyy = syy - sy * sy / n;
                        const double det = cxx * cyy - cxy * cxy;
                        if (det > 1e-6) {
                            const double cxU = sxU - sx * sU / n, cyU = syU - sy * sU / n, cxV = sxV - sx * sV / n, cyV = syV - sy * sV / n;
                            fp = footprint((cxU * cyy - cyU * cxy) / det, (cxV * cyy - cyV * cxy) / det,
                                           (cyU * cxx - cxU * cxy) / det, (cyV * cxx - cxV * cxy) / det);
                            known = true;
                        }
                    }
                }
                const bool shrink1 = known && fp.s1 > kShrink, shrink2 = known && fp.s2 > kShrink;
                if (!shrink1) {
                    // без уменьшения, но выборки разошлись (складка сетки): среднее по своим накрытым выборкам
                    for (int j = 0; j < kSub; ++j) {
                        const float *p = subAt(x, y, 0, j);
                        for (int i = 0; i < kSub; ++i, p += 2) {
                            if (p[0] != p[0])
                                continue;
                            float px[4];
                            sample(src.levels[0], std::clamp(p[0], 0.0f, sw), std::clamp(p[1], 0.0f, sh), px);
                            acc[0] += px[0]; acc[1] += px[1]; acc[2] += px[2]; acc[3] += px[3];
                        }
                    }
                    const float norm = 1.0f / float(valid);
                    acc[0] *= norm; acc[1] *= norm; acc[2] *= norm; acc[3] *= norm;
                    finish();
                    continue;
                }
                // уменьшение: выборки своей точки и соседей (на две точки в каждую сторону) с весами shrinkWeight
                // вдоль направления сжатия
                const int level = levelFor(fp.s2, src.lastLevel());
                const double scale = 1.0 / double(1 << level);
                const Level &l = src.levels[size_t(level)];
                float total = 0;
                for (int j = kSub / 2 - 2 * kSub; j < kSub / 2 + 2 * kSub; ++j) {
                    const double oy = (j + 0.5) / kSub - 0.5;
                    for (int i = kSub / 2 - 2 * kSub; i < kSub / 2 + 2 * kSub; ++i) {
                        const double ox = (i + 0.5) / kSub - 0.5;
                        const double along = ox * fp.v1x + oy * fp.v1y, across = -ox * fp.v1y + oy * fp.v1x;
                        if (std::abs(along) >= 2.0)
                            continue;
                        float wgt;
                        if (shrink2) {
                            if (std::abs(across) >= 2.0)
                                continue;
                            wgt = shrinkWeight(along) * shrinkWeight(across);
                        } else {
                            // поперёк — в пределах своей точки, со сглаженной границей (выборки стоят решёткой не вдоль направления)
                            const double side = std::clamp((0.5 + 0.5 / kSub - std::abs(across)) * kSub, 0.0, 1.0);
                            if (side <= 0)
                                continue;
                            wgt = shrinkWeight(along) * float(side);
                        }
                        const float *p = subAt(x, y, i, j);
                        if (p[0] != p[0])
                            continue;
                        total += wgt;
                        float px[4];
                        sampleLinear(l, std::clamp(p[0], 0.0f, sw) * scale, std::clamp(p[1], 0.0f, sh) * scale, px);
                        acc[0] += px[0] * wgt; acc[1] += px[1] * wgt; acc[2] += px[2] * wgt; acc[3] += px[3] * wgt;
                    }
                }
                if (!(total > 1e-4f)) {
                    // веса почти сократились (у самого края так бывает) — берём середину накрытой части
                    sampleLinear(l, std::clamp(double(su) / valid, 0.0, double(sw)) * scale, std::clamp(double(sv) / valid, 0.0, double(sh)) * scale, acc);
                } else {
                    const float norm = 1.0f / total;
                    acc[0] *= norm; acc[1] *= norm; acc[2] *= norm; acc[3] *= norm;
                }
                finish();
            }
        }
    };
    if (QThread::idealThreadCount() > 1 && bands > 1) {
        QList<int> list;
        for (int i = 0; i < bands; ++i)
            list << i;
        QtConcurrent::blockingMap(list, band);
    } else {
        for (int i = 0; i < bands; ++i)
            band(i);
    }
    r.image = out;
    r.offset = QPoint(x0, y0);
    trimMargin(r.image, r.offset);
    return r;
}

}

Mesh identityMesh(QSize size, int cols, int rows) {
    Mesh m;
    m.cols = std::max(1, cols);
    m.rows = std::max(1, rows);
    m.nodes.resize(size_t(m.cols + 1) * size_t(m.rows + 1));
    for (int r = 0; r <= m.rows; ++r)
        for (int c = 0; c <= m.cols; ++c)
            m.at(c, r) = QPointF(double(size.width()) * c / m.cols, double(size.height()) * r / m.rows);
    return m;
}

QPointF meshPoint(const Mesh &mesh, double u, double v) {
    if (mesh.isNull())
        return {};
    const double s = std::clamp(u, 0.0, 1.0) * mesh.cols, t = std::clamp(v, 0.0, 1.0) * mesh.rows;
    const int c = std::min(mesh.cols - 1, int(std::floor(s))), r = std::min(mesh.rows - 1, int(std::floor(t)));
    const double fs = s - c, ft = t - r;
    QPointF line[4];
    for (int k = 0; k < 4; ++k)
        line[k] = curve(nodeAt(mesh, c - 1, r - 1 + k), nodeAt(mesh, c, r - 1 + k), nodeAt(mesh, c + 1, r - 1 + k), nodeAt(mesh, c + 2, r - 1 + k), fs);
    return curve(line[0], line[1], line[2], line[3], ft);
}

Mesh resampled(const Mesh &mesh, int cols, int rows) {
    Mesh m;
    if (mesh.isNull())
        return m;
    m.cols = std::max(1, cols);
    m.rows = std::max(1, rows);
    m.nodes.resize(size_t(m.cols + 1) * size_t(m.rows + 1));
    for (int r = 0; r <= m.rows; ++r)
        for (int c = 0; c <= m.cols; ++c)
            m.at(c, r) = meshPoint(mesh, double(c) / m.cols, double(r) / m.rows);
    return m;
}

QTransform affine(double scaleX, double scaleY, double angle, double skewX, double skewY, QPointF pivot, QPointF move) {
    const double a = angle * kPi / 180.0, co = std::cos(a), si = std::sin(a);
    const QTransform toPivot = QTransform::fromTranslate(-pivot.x(), -pivot.y());
    // Наклон — в ту же сторону, что в Photoshop (сверено по его образцам 17 декабря 2026): по горизонтали при
    // положительном угле низ уходит вправо, а верх влево; по вертикали — правый край вниз, левый вверх.
    const QTransform skew(1, std::tan(skewY * kPi / 180.0), std::tan(skewX * kPi / 180.0), 1, 0, 0);
    const QTransform scale = QTransform::fromScale(scaleX, scaleY);
    const QTransform turn(co, -si, si, co, 0, 0); // против часовой стрелки на экране (ось y смотрит вниз)
    const QTransform back = QTransform::fromTranslate(pivot.x() + move.x(), pivot.y() + move.y());
    return toPivot * scale * skew * turn * back; // порядок Photoshop: масштаб, наклон, поворот (сверено по образцам)
}

std::array<QPointF, 4> corners(QSize size, const QTransform &matrix) {
    const double w = size.width(), h = size.height();
    return {matrix.map(QPointF(0, 0)), matrix.map(QPointF(w, 0)), matrix.map(QPointF(w, h)), matrix.map(QPointF(0, h))};
}

bool fromCorners(QSize size, const std::array<QPointF, 4> &to, QTransform &matrix) {
    if (size.isEmpty())
        return false;
    // четырёхугольник должен быть выпуклым и не вывернутым: все повороты при обходе — в одну сторону
    double sign = 0;
    for (int i = 0; i < 4; ++i) {
        const QPointF a = to[size_t(i)], b = to[size_t((i + 1) % 4)], c = to[size_t((i + 2) % 4)];
        const double cross = (b.x() - a.x()) * (c.y() - b.y()) - (b.y() - a.y()) * (c.x() - b.x());
        if (std::abs(cross) < 1e-6)
            return false;
        if (sign != 0 && (cross > 0) != (sign > 0))
            return false;
        sign = cross;
    }
    const double w = size.width(), h = size.height();
    QPolygonF from, dest;
    from << QPointF(0, 0) << QPointF(w, 0) << QPointF(w, h) << QPointF(0, h);
    dest << to[0] << to[1] << to[2] << to[3];
    QTransform m;
    if (!QTransform::quadToQuad(from, dest, m) || !isValid(size, m))
        return false;
    matrix = m;
    return true;
}

bool isValid(QSize size, const QTransform &matrix) {
    if (size.isEmpty() || !matrix.isInvertible())
        return false;
    const double w = size.width(), h = size.height();
    const double xs[4] = {0, w, w, 0}, ys[4] = {0, 0, h, h};
    QPointF p[4];
    for (int i = 0; i < 4; ++i) {
        // делитель перспективы должен быть положительным во всех углах: иначе часть картинки уходит «за горизонт»
        const double div = matrix.m13() * xs[i] + matrix.m23() * ys[i] + matrix.m33();
        if (!(div > 1e-9))
            return false;
        p[i] = matrix.map(QPointF(xs[i], ys[i]));
        if (!std::isfinite(p[i].x()) || !std::isfinite(p[i].y()))
            return false;
    }
    double area = 0;
    for (int i = 0; i < 4; ++i)
        area += p[i].x() * p[(i + 1) % 4].y() - p[(i + 1) % 4].x() * p[i].y();
    return std::abs(area) * 0.5 > 1e-3; // не схлопнута в линию
}

Result apply(const QImage &image, const Params &params) {
    Result r;
    if (image.isNull())
        return r;
    if (params.isIdentity()) {
        r.image = image.convertToFormat(QImage::Format_RGBA8888);
        return r;
    }
    return params.mesh.isNull() ? applyMatrix(image, params.matrix) : applyMesh(image, params);
}

}
