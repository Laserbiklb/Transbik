#include "Filters.h"
#include <QThread>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <vector>

namespace Filters {
namespace {

// Картинка в дробных числах, цвет умножен на прозрачность: так размытие не тянет в цвет «чёрное» из прозрачных точек
struct Planes {
    int w = 0, h = 0;
    std::vector<float> v; // w × h × 4: r·a, g·a, b·a, a — всё 0…1
    float *at(int x, int y) { return v.data() + (size_t(y) * w + x) * 4; }
    const float *at(int x, int y) const { return v.data() + (size_t(y) * w + x) * 4; }
};

template <typename F> void parallelRows(int rows, qint64 cells, F &&work) {
    const int threads = std::max(1, QThread::idealThreadCount());
    if (threads == 1 || rows < 64 || cells < 200000) {
        work(0, rows);
        return;
    }
    const int chunk = std::max(16, (rows + threads * 2 - 1) / (threads * 2));
    QList<int> starts;
    for (int y = 0; y < rows; y += chunk)
        starts << y;
    QtConcurrent::blockingMap(starts, [&](int y0) { work(y0, std::min(rows, y0 + chunk)); });
}

// pad — запас пустоты вокруг (для размытия наружу)
Planes toPlanes(const QImage &src, int pad) {
    const QImage img = src.format() == QImage::Format_RGBA8888 ? src : src.convertToFormat(QImage::Format_RGBA8888);
    Planes p;
    p.w = img.width() + 2 * pad;
    p.h = img.height() + 2 * pad;
    p.v.assign(size_t(p.w) * p.h * 4, 0.0f);
    for (int y = 0; y < img.height(); ++y) {
        const uchar *s = img.constScanLine(y);
        float *d = p.at(pad, y + pad);
        for (int x = 0; x < img.width(); ++x, s += 4, d += 4) {
            const float a = s[3] / 255.0f;
            d[0] = s[0] / 255.0f * a;
            d[1] = s[1] / 255.0f * a;
            d[2] = s[2] / 255.0f * a;
            d[3] = a;
        }
    }
    return p;
}

QImage toImage(const Planes &p) {
    QImage out(p.w, p.h, QImage::Format_RGBA8888);
    uchar *bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    parallelRows(p.h, qint64(p.w) * p.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float *s = p.at(0, y);
            uchar *d = bits + stride * y;
            for (int x = 0; x < p.w; ++x, s += 4, d += 4) {
                const float a = std::clamp(s[3], 0.0f, 1.0f);
                const int alpha = int(a * 255.0f + 0.5f);
                if (alpha == 0) {
                    d[0] = d[1] = d[2] = d[3] = 0;
                    continue;
                }
                for (int c = 0; c < 3; ++c)
                    d[c] = uchar(std::clamp(s[c] / a, 0.0f, 1.0f) * 255.0f + 0.5f);
                d[3] = uchar(alpha);
            }
        }
    });
    return out;
}

// «Радиус» Photoshop → ширина колокола. Photoshop: радиус и есть эта ширина (сигма).
double sigmaOf(double radius) { return std::clamp(radius, 0.0, 1000.0); }

// Один проход по строкам или столбцам: каждая точка — сумма соседей с весами kernel (kernel[0] — сама точка,
// kernel[i] — соседи на расстоянии i с обеих сторон). repeat — за краем повторяется крайняя точка, иначе там ноль.
void convolve(Planes &p, const std::vector<float> &kernel, bool horizontal, bool repeat) {
    const int len = horizontal ? p.w : p.h, lines = horizontal ? p.h : p.w, r = int(kernel.size()) - 1;
    const size_t step = horizontal ? 4 : size_t(p.w) * 4;
    parallelRows(lines, qint64(p.w) * p.h * std::max(1, r), [&](int l0, int l1) {
        std::vector<float> line(size_t(len + 2 * r) * 4);
        for (int l = l0; l < l1; ++l) {
            float *base = horizontal ? p.at(0, l) : p.at(l, 0);
            for (int i = -r; i < len + r; ++i) {
                float *d = line.data() + size_t(i + r) * 4;
                if (i >= 0 && i < len) {
                    const float *s = base + size_t(i) * step;
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                } else if (repeat) {
                    const float *s = base + size_t(i < 0 ? 0 : len - 1) * step;
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                } else {
                    d[0] = d[1] = d[2] = d[3] = 0;
                }
            }
            for (int i = 0; i < len; ++i) {
                const float *c = line.data() + size_t(i + r) * 4;
                float acc[4] = {c[0] * kernel[0], c[1] * kernel[0], c[2] * kernel[0], c[3] * kernel[0]};
                for (int k = 1; k <= r; ++k) {
                    const float wgt = kernel[size_t(k)];
                    const float *a = c - size_t(k) * 4, *b = c + size_t(k) * 4;
                    acc[0] += (a[0] + b[0]) * wgt;
                    acc[1] += (a[1] + b[1]) * wgt;
                    acc[2] += (a[2] + b[2]) * wgt;
                    acc[3] += (a[3] + b[3]) * wgt;
                }
                float *d = base + size_t(i) * step;
                d[0] = acc[0]; d[1] = acc[1]; d[2] = acc[2]; d[3] = acc[3];
            }
        }
    });
}

std::vector<float> gaussKernel(double sigma) {
    const int r = std::max(1, int(std::ceil(sigma * 4.0)));
    std::vector<double> k(size_t(r) + 1);
    double sum = 0;
    for (int i = 0; i <= r; ++i) {
        // среднее колокола по ширине точки, а не значение в её центре: на малых радиусах так точнее
        const double a = (i - 0.5) / (sigma * std::sqrt(2.0)), b = (i + 0.5) / (sigma * std::sqrt(2.0));
        k[size_t(i)] = 0.5 * (std::erf(b) - std::erf(a));
        sum += i == 0 ? k[size_t(i)] : 2 * k[size_t(i)];
    }
    std::vector<float> out(k.size());
    for (size_t i = 0; i < k.size(); ++i)
        out[i] = float(k[i] / sum);
    return out;
}

// Один проход «усреднения по окну» с дробной шириной: соседи до n включительно — с весом 1, следующий — с весом frac.
// Считается бегущей суммой: время не зависит от ширины окна.
void boxPass(Planes &p, int n, float frac, bool horizontal, bool repeat) {
    const int len = horizontal ? p.w : p.h, lines = horizontal ? p.h : p.w, r = n + 1;
    const size_t step = horizontal ? 4 : size_t(p.w) * 4;
    const float norm = 1.0f / (float(2 * n + 1) + 2.0f * frac);
    parallelRows(lines, qint64(p.w) * p.h, [&](int l0, int l1) {
        std::vector<float> line(size_t(len + 2 * r) * 4);
        for (int l = l0; l < l1; ++l) {
            float *base = horizontal ? p.at(0, l) : p.at(l, 0);
            for (int i = -r; i < len + r; ++i) {
                float *d = line.data() + size_t(i + r) * 4;
                const int src = repeat ? std::clamp(i, 0, len - 1) : i;
                if (src >= 0 && src < len) {
                    const float *s = base + size_t(src) * step;
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                } else {
                    d[0] = d[1] = d[2] = d[3] = 0;
                }
            }
            double acc[4] = {0, 0, 0, 0}; // сумма соседей от −n до n вокруг текущей точки
            for (int i = -n; i <= n; ++i) {
                const float *s = line.data() + size_t(i + r) * 4;
                for (int c = 0; c < 4; ++c)
                    acc[c] += s[c];
            }
            for (int i = 0; i < len; ++i) {
                const float *lo = line.data() + size_t(i - n - 1 + r) * 4, *hi = line.data() + size_t(i + n + 1 + r) * 4;
                float *d = base + size_t(i) * step;
                for (int c = 0; c < 4; ++c)
                    d[c] = (float(acc[c]) + (lo[c] + hi[c]) * frac) * norm;
                const float *out = line.data() + size_t(i - n + r) * 4;
                for (int c = 0; c < 4; ++c)
                    acc[c] += double(hi[c]) - double(out[c]);
            }
        }
    });
}

// Быстрое размытие: несколько проходов усреднения по окну дают колокол Гаусса тем точнее, чем больше проходов.
const int kBoxPasses = 8;
const double kExactBelow = 30.0; // уже этого колокол считается честно: быстрый способ там ошибается на 2–3 уровня из 255
void boxSize(double sigma, int &n, float &frac) {
    // у одного прохода разброс должен быть sigma² / число проходов; разброс окна с дробным краем:
    // (n(n+1)(2n+1)/3 + 2·frac·(n+1)²) / (2n + 1 + 2·frac)
    const double want = sigma * sigma / kBoxPasses;
    n = 0;
    auto varOf = [](int m, double f) { return (m * (m + 1.0) * (2.0 * m + 1.0) / 3.0 + 2.0 * f * (m + 1.0) * (m + 1.0)) / (2.0 * m + 1.0 + 2.0 * f); };
    while (varOf(n, 1.0) < want)
        ++n;
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; ++i) {
        const double mid = (lo + hi) / 2;
        (varOf(n, mid) < want ? lo : hi) = mid;
    }
    frac = float((lo + hi) / 2);
}

// Вырезать середину: убрать по cut точек с каждой стороны
Planes cropped(const Planes &p, int cut) {
    if (cut <= 0)
        return p;
    Planes out;
    out.w = p.w - 2 * cut;
    out.h = p.h - 2 * cut;
    out.v.resize(size_t(out.w) * out.h * 4);
    for (int y = 0; y < out.h; ++y)
        std::copy(p.at(cut, y + cut), p.at(cut, y + cut) + size_t(out.w) * 4, out.at(0, y));
    return out;
}

// Размытая копия. src — картинка без запаса; результат больше её на outPad с каждой стороны.
// Считается на листе с запасом пошире: то, что при размытии уходит за край и возвращается обратно, не теряется.
Planes blurred(const Planes &src, double sigma, bool repeat, int outPad, bool exact) {
    const bool fir = exact || sigma < kExactBelow;
    int n = 0;
    float frac = 0;
    if (!fir)
        boxSize(sigma, n, frac);
    const int workPad = std::max(outPad, fir ? 0 : kBoxPasses * (n + 1) + 1);
    Planes p;
    p.w = src.w + 2 * workPad;
    p.h = src.h + 2 * workPad;
    p.v.assign(size_t(p.w) * p.h * 4, 0.0f);
    for (int y = 0; y < p.h; ++y) {
        const int sy = y - workPad;
        if (!repeat && (sy < 0 || sy >= src.h))
            continue;
        const float *row = src.at(0, std::clamp(sy, 0, src.h - 1));
        float *d = p.at(0, y);
        if (repeat) {
            for (int x = 0; x < p.w; ++x) {
                const float *s = row + size_t(std::clamp(x - workPad, 0, src.w - 1)) * 4;
                d[x * 4] = s[0]; d[x * 4 + 1] = s[1]; d[x * 4 + 2] = s[2]; d[x * 4 + 3] = s[3];
            }
        } else {
            std::copy(row, row + size_t(src.w) * 4, d + size_t(workPad) * 4);
        }
    }
    if (fir) {
        const std::vector<float> k = gaussKernel(sigma);
        convolve(p, k, true, repeat);
        convolve(p, k, false, repeat);
    } else {
        for (int i = 0; i < kBoxPasses; ++i)
            boxPass(p, n, frac, true, repeat);
        for (int i = 0; i < kBoxPasses; ++i)
            boxPass(p, n, frac, false, repeat);
    }
    return cropped(p, workPad - outPad);
}

Result blur(const QImage &image, double radius, Edge edge, bool exact) {
    Result r;
    if (image.isNull())
        return r;
    const double sigma = sigmaOf(radius);
    if (sigma < 0.05) {
        r.image = image.convertToFormat(QImage::Format_RGBA8888);
        return r;
    }
    const bool repeat = edge == Edge::Repeat;
    const int pad = repeat ? 0 : int(std::ceil(sigma * 3.0)) + 1;
    r.image = toImage(blurred(toPlanes(image, 0), sigma, repeat, pad, exact));
    r.offset = QPoint(-pad, -pad);
    return r;
}

// Случайное число 0…1 для точки, канала и «номера рисунка»: одно и то же на любом компьютере
inline float hash01(int x, int y, quint32 salt) {
    quint32 h = quint32(x) * 0x9E3779B1u ^ quint32(y) * 0x85EBCA77u ^ salt * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return (float(h >> 8) + 0.5f) * (1.0f / 16777216.0f);
}
}

Result gaussianBlur(const QImage &image, double radius, Edge edge) { return blur(image, radius, edge, false); }
Result gaussianBlurExact(const QImage &image, double radius, Edge edge) { return blur(image, radius, edge, true); }

QImage addNoise(const QImage &image, const Noise &noise) {
    QImage out = image.convertToFormat(QImage::Format_RGBA8888);
    const double amount = std::clamp(noise.amount, 0.0, 400.0);
    if (out.isNull() || amount <= 0)
        return out;
    // Равномерный шум: сдвиг каждого канала — случайное число от −k до +k, k = количество% от 255.
    // По Гауссу: тот же разброс, что у равномерного с таким же «количеством», только колоколом.
    const float span = float(amount / 100.0 * 255.0);
    const float sigma = span / std::sqrt(3.0f);
    uchar *bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    const int w = out.width();
    parallelRows(out.height(), qint64(w) * out.height(), [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uchar *d = bits + stride * y;
            for (int x = 0; x < w; ++x, d += 4) {
                if (d[3] == 0)
                    continue;
                float shift[3];
                for (quint32 c = 0; c < 3; ++c) {
                    if (noise.monochrome && c > 0) {
                        shift[c] = shift[0];
                        continue;
                    }
                    const float u = hash01(x, y, noise.seed * 4u + c);
                    if (noise.gaussian) {
                        const float u2 = hash01(x, y, noise.seed * 4u + c + 0x5bd1e995u);
                        shift[c] = sigma * std::sqrt(-2.0f * std::log(u)) * std::cos(6.2831853f * u2);
                    } else {
                        shift[c] = (u * 2.0f - 1.0f) * span;
                    }
                }
                for (int c = 0; c < 3; ++c)
                    d[c] = uchar(std::clamp(int(std::lround(float(d[c]) + shift[c])), 0, 255));
            }
        }
    });
    return out;
}

QImage smartSharpen(const QImage &image, const Sharpen &sharpen) {
    if (image.isNull())
        return image;
    const double amount = std::clamp(sharpen.amount, 0.0, 500.0) / 100.0, radius = std::clamp(sharpen.radius, 0.1, 64.0);
    const QImage src = image.convertToFormat(QImage::Format_RGBA8888);
    if (amount <= 0)
        return src;
    // Резкость = картинка + (картинка − её размытая копия) × эффект. Края картинки при размытии повторяются,
    // чтобы у края не появлялась тёмная или светлая кайма.
    const Planes sharp = toPlanes(src, 0);
    const Planes soft = blurred(sharp, sigmaOf(radius), true, 0, false);
    // «Уменьшить шум»: отличия от размытой копии меньше порога — это рябь, а не край: их не усиливаем (плавно)
    const float limit = float(std::clamp(sharpen.reduceNoise, 0.0, 100.0) / 100.0 * 0.08);
    Planes out = sharp;
    parallelRows(out.h, qint64(out.w) * out.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float *a = sharp.at(0, y), *b = soft.at(0, y);
            float *d = out.at(0, y);
            for (int i = 0; i < out.w * 4; ++i) {
                float diff = a[i] - b[i];
                if (limit > 0) {
                    const float m = std::abs(diff);
                    diff *= m >= limit * 2 ? 1.0f : (m * m) / (4 * limit * limit) * (3.0f - m / limit); // плавный порог
                }
                d[i] = a[i] + diff * float(amount);
            }
            // прозрачность остаётся в пределах, цвет не выходит за неё
            for (int x = 0; x < out.w; ++x) {
                float *px = d + x * 4;
                px[3] = std::clamp(px[3], 0.0f, 1.0f);
                for (int c = 0; c < 3; ++c)
                    px[c] = std::clamp(px[c], 0.0f, px[3]);
            }
        }
    });
    return toImage(out);
}

QImage inSelection(const QImage &original, const QImage &filtered, const QImage &selection, QPoint selectionPos) {
    QImage out = original.convertToFormat(QImage::Format_RGBA8888);
    const QImage f = filtered.convertToFormat(QImage::Format_RGBA8888), sel = selection.convertToFormat(QImage::Format_Grayscale8);
    if (out.isNull() || f.size() != out.size())
        return out;
    for (int y = 0; y < out.height(); ++y) {
        const int sy = y - selectionPos.y();
        if (sy < 0 || sy >= sel.height())
            continue;
        uchar *d = out.scanLine(y);
        const uchar *s = f.constScanLine(y), *m = sel.constScanLine(sy);
        for (int x = 0; x < out.width(); ++x) {
            const int sx = x - selectionPos.x();
            if (sx < 0 || sx >= sel.width() || m[sx] == 0)
                continue;
            const float k = m[sx] / 255.0f;
            // смешиваем с учётом прозрачности обеих точек
            const float a0 = d[x * 4 + 3] / 255.0f, a1 = s[x * 4 + 3] / 255.0f, a = a0 + (a1 - a0) * k;
            if (a <= 0) {
                d[x * 4] = d[x * 4 + 1] = d[x * 4 + 2] = d[x * 4 + 3] = 0;
                continue;
            }
            for (int c = 0; c < 3; ++c)
                d[x * 4 + c] = uchar(std::clamp((d[x * 4 + c] * a0 * (1 - k) + s[x * 4 + c] * a1 * k) / a, 0.0f, 255.0f) + 0.5f);
            d[x * 4 + 3] = uchar(a * 255.0f + 0.5f);
        }
    }
    return out;
}

}
