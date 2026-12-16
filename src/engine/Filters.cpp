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

// «Радиус» Photoshop → ширина колокола. У Photoshop от радиуса 3 радиус и есть эта ширина (сигма);
// малые радиусы — см. blurKernel.
double sigmaOf(double radius) { return std::clamp(radius, 0.0, 1000.0); }

// Один проход по строкам или столбцам: каждая точка — сумма соседей с весами kernel (kernel[0] — сама точка,
// kernel[i] — соседи на расстоянии i с обеих сторон). repeatLo / repeatHi — за началом / концом строки повторяется
// крайняя точка, иначе там ноль.
void convolve(Planes &p, const std::vector<float> &kernel, bool horizontal, bool repeatLo, bool repeatHi) {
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
                } else if (i < 0 ? repeatLo : repeatHi) {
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

// Малые радиусы (до 2) Photoshop считает не колоколом Гаусса, а своими готовыми наборами весов: целые числа
// с суммой 256, свой набор на каждую десятую радиуса. Наборы сняты с Photoshop 2020 16 декабря 2026
// (tools/photoshop_filt_check2.jsx: по картинке из случайных столбцов веса восстанавливаются точно).
// Строка — радиус 0,1 · (номер + 1); числа — вес самой точки, потом соседей на расстоянии 1, 2, …
const int kSmallKernels[20][6] = {
    {256, 0, 0, 0, 0, 0},   {238, 9, 0, 0, 0, 0},   {184, 36, 0, 0, 0, 0},  {158, 49, 0, 0, 0, 0},  {146, 55, 0, 0, 0, 0},
    {134, 58, 3, 0, 0, 0},  {122, 60, 7, 0, 0, 0},  {114, 60, 11, 0, 0, 0}, {106, 60, 14, 1, 0, 0}, {96, 60, 18, 2, 0, 0},
    {90, 59, 21, 3, 0, 0},  {84, 57, 24, 5, 0, 0},  {76, 56, 26, 7, 1, 0},  {76, 54, 27, 8, 1, 0},  {72, 52, 28, 10, 2, 0},
    {68, 50, 29, 12, 3, 0}, {64, 48, 30, 13, 4, 1}, {60, 47, 30, 15, 5, 1}, {58, 45, 30, 16, 6, 2}, {58, 43, 30, 17, 7, 2},
};
const double kSmallRadius = 2.0; // до этого радиуса включительно — наборы Photoshop

// Веса размытия для «Радиуса» Photoshop. До 2 — наборы Photoshop (между десятыми — плавный переход от набора
// к набору), от 2,1 — честный колокол Гаусса с шириной (сигмой), равной радиусу; между 2 и 2,1 — плавный переход.
// Photoshop после 2 считает приближённо и ступенями (2,1, 2,2 и 2,3 у него дают одно и то же) — это не повторяется.
std::vector<float> blurKernel(double radius) {
    auto small = [](int index) {
        std::vector<float> k(6);
        for (size_t i = 0; i < 6; ++i)
            k[i] = float(kSmallKernels[index][i] / 256.0);
        return k;
    };
    auto mixed = [](std::vector<float> a, const std::vector<float> &b, double t) {
        a.resize(std::max(a.size(), b.size()), 0.0f);
        for (size_t i = 0; i < a.size(); ++i)
            a[i] = float(a[i] * (1.0 - t) + (i < b.size() ? b[i] : 0.0f) * t);
        while (a.size() > 1 && a.back() == 0.0f)
            a.pop_back();
        return a;
    };
    if (radius >= kSmallRadius + 0.1)
        return gaussKernel(radius);
    if (radius > kSmallRadius)
        return mixed(small(19), gaussKernel(kSmallRadius + 0.1), (radius - kSmallRadius) / 0.1);
    const double pos = std::clamp(radius * 10.0 - 1.0, 0.0, 19.0); // 0 — радиус 0,1; 19 — радиус 2
    const int lo = int(std::floor(pos + 1e-9));
    const double t = pos - lo;
    return t < 1e-6 || lo >= 19 ? mixed(small(lo), small(lo), 0) : mixed(small(lo), small(lo + 1), t);
}

// Один проход «усреднения по окну» с дробной шириной: соседи до n включительно — с весом 1, следующий — с весом frac.
// Считается бегущей суммой: время не зависит от ширины окна.
void boxPass(Planes &p, int n, float frac, bool horizontal, bool repeatLo, bool repeatHi) {
    const int len = horizontal ? p.w : p.h, lines = horizontal ? p.h : p.w, r = n + 1;
    const size_t step = horizontal ? 4 : size_t(p.w) * 4;
    const float norm = 1.0f / (float(2 * n + 1) + 2.0f * frac);
    parallelRows(lines, qint64(p.w) * p.h, [&](int l0, int l1) {
        std::vector<float> line(size_t(len + 2 * r) * 4);
        for (int l = l0; l < l1; ++l) {
            float *base = horizontal ? p.at(0, l) : p.at(l, 0);
            for (int i = -r; i < len + r; ++i) {
                float *d = line.data() + size_t(i + r) * 4;
                const int src = i < 0 ? (repeatLo ? 0 : i) : i >= len ? (repeatHi ? len - 1 : i) : i;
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

// Вырезать середину: убрать слева, сверху, справа и снизу столько точек, сколько сказано
Planes cropped(const Planes &p, int left, int top, int right, int bottom) {
    if (left <= 0 && top <= 0 && right <= 0 && bottom <= 0)
        return p;
    Planes out;
    out.w = p.w - left - right;
    out.h = p.h - top - bottom;
    out.v.resize(size_t(out.w) * out.h * 4);
    for (int y = 0; y < out.h; ++y)
        std::copy(p.at(left, y + top), p.at(left, y + top) + size_t(out.w) * 4, out.at(0, y));
    return out;
}

// Размытая копия. src — картинка без запаса. С той стороны, где края повторяются, результат не растёт;
// с остальных — больше на outPad. Считается на листе с запасом пошире: то, что при размытии уходит за край
// и возвращается обратно, не теряется.
Planes blurred(const Planes &src, double sigma, Sides repeat, int outPad, bool exact, bool plainBell = false) {
    const bool fir = exact || sigma < kExactBelow;
    int n = 0;
    float frac = 0;
    if (!fir)
        boxSize(sigma, n, frac);
    const int reach = fir ? 0 : kBoxPasses * (n + 1) + 1;
    const int workPad = std::max(outPad, reach);
    // запас листа с каждой стороны: у «повторяющейся» стороны он нужен только быстрому способу (и заполнен крайними точками)
    const int padL = repeat.left ? reach : workPad, padT = repeat.top ? reach : workPad;
    const int padR = repeat.right ? reach : workPad, padB = repeat.bottom ? reach : workPad;
    Planes p;
    p.w = src.w + padL + padR;
    p.h = src.h + padT + padB;
    p.v.assign(size_t(p.w) * p.h * 4, 0.0f);
    for (int y = 0; y < p.h; ++y) {
        int sy = y - padT;
        if (sy < 0) {
            if (!repeat.top)
                continue;
            sy = 0;
        } else if (sy >= src.h) {
            if (!repeat.bottom)
                continue;
            sy = src.h - 1;
        }
        const float *row = src.at(0, sy);
        float *d = p.at(0, y);
        std::copy(row, row + size_t(src.w) * 4, d + size_t(padL) * 4);
        if (repeat.left)
            for (int x = 0; x < padL; ++x)
                std::copy(row, row + 4, d + size_t(x) * 4);
        if (repeat.right)
            for (int x = padL + src.w; x < p.w; ++x)
                std::copy(row + size_t(src.w - 1) * 4, row + size_t(src.w) * 4, d + size_t(x) * 4);
    }
    if (fir) {
        // plainBell — честный колокол на любом радиусе, без наборов весов Photoshop для малых радиусов
        const std::vector<float> k = plainBell ? gaussKernel(sigma) : blurKernel(sigma);
        convolve(p, k, true, repeat.left, repeat.right);
        convolve(p, k, false, repeat.top, repeat.bottom);
    } else {
        for (int i = 0; i < kBoxPasses; ++i)
            boxPass(p, n, frac, true, repeat.left, repeat.right);
        for (int i = 0; i < kBoxPasses; ++i)
            boxPass(p, n, frac, false, repeat.top, repeat.bottom);
    }
    return cropped(p, padL - (repeat.left ? 0 : outPad), padT - (repeat.top ? 0 : outPad),
                   padR - (repeat.right ? 0 : outPad), padB - (repeat.bottom ? 0 : outPad));
}

Result blur(const QImage &image, double radius, Sides repeat, bool exact) {
    Result r;
    if (image.isNull())
        return r;
    const double sigma = sigmaOf(radius);
    if (sigma <= 0.1) { // радиус 0,1 и меньше в Photoshop ничего не меняет
        r.image = image.convertToFormat(QImage::Format_RGBA8888);
        return r;
    }
    const int pad = int(std::ceil(sigma * 3.0)) + 1;
    r.image = toImage(blurred(toPlanes(image, 0), sigma, repeat, pad, exact));
    r.offset = QPoint(repeat.left ? 0 : -pad, repeat.top ? 0 : -pad);
    return r;
}

Sides sidesOf(Edge edge) {
    const bool all = edge == Edge::Repeat;
    return {all, all, all, all};
}

// Случайное число 0…1 для точки, канала и «номера рисунка»: одно и то же на любом компьютере
inline float hash01(int x, int y, quint32 salt) {
    quint32 h = quint32(x) * 0x9E3779B1u ^ quint32(y) * 0x85EBCA77u ^ salt * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return (float(h >> 8) + 0.5f) * (1.0f / 16777216.0f);
}
}

Result gaussianBlur(const QImage &image, double radius, Edge edge) { return blur(image, radius, sidesOf(edge), false); }
Result gaussianBlur(const QImage &image, double radius, Sides repeat) { return blur(image, radius, repeat, false); }
Result gaussianBlurExact(const QImage &image, double radius, Edge edge) { return blur(image, radius, sidesOf(edge), true); }

Sides sidesTouching(const QRect &layer, const QSize &page) {
    return {layer.left() <= 0, layer.top() <= 0, layer.right() >= page.width() - 1, layer.bottom() >= page.height() - 1};
}

QImage addNoise(const QImage &image, const Noise &noise) {
    QImage out = image.convertToFormat(QImage::Format_RGBA8888);
    const double amount = std::clamp(noise.amount, 0.0, 400.0);
    if (out.isNull() || amount <= 0)
        return out;
    // Числа — по замерам в Photoshop 2020 на сером поле (16 декабря 2026, tools/photoshop_filt_check.jsx).
    // Равномерный шум: сдвиг каждого канала — случайное число от −k до +k, k = количество% от 256
    // (12,5% — от −32 до +32, 25% — ±64, при 100% четверть точек уходит в чёрное и четверть в белое).
    // По Гауссу: колокол с разбросом (сигмой) «количество% от 254,5» — в 1,7 раза шире равномерного
    // с тем же числом; хвосты колокола обрезаны на 3,4 сигмы, как в Photoshop.
    const float span = float(amount / 100.0 * 256.0 + 0.5); // +0,5: Photoshop берёт целые сдвиги от −k до k включительно
    const float sigma = float(amount / 100.0 * 254.5);
    const float tail = sigma * 3.4f;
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
                        shift[c] = std::clamp(sigma * std::sqrt(-2.0f * std::log(u)) * std::cos(6.2831853f * u2), -tail, tail);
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
    const bool classic = sharpen.mode == Sharpen::Mode::Classic;
    // Узкий ореол: размытая копия уже (0,75 радиуса), эффект чуть слабее (0,9) — так на тех же числах получается
    // ближе всего к новой «Умной резкости» Photoshop (подобрано по 18 образцам 16 декабря 2026: среднее отличие
    // 0,8 из 255 против 1,6 у классической). Сама она подстраивается под картинку, точно её не повторить.
    const double amount = std::clamp(sharpen.amount, 0.0, 500.0) / 100.0 * (classic ? 1.0 : 0.9);
    const double radius = std::clamp(sharpen.radius, 0.1, 64.0) * (classic ? 1.0 : 0.75);
    const QImage src = image.convertToFormat(QImage::Format_RGBA8888);
    if (amount <= 0)
        return src;
    // Резкость = картинка + (картинка − её размытая копия) × эффект. Края картинки при размытии повторяются,
    // чтобы у края не появлялась тёмная или светлая кайма. Классическая — в точности «Контурная резкость» Photoshop
    // и его же «Умная резкость» в старом режиме (замер 16 декабря 2026: они совпадают точка в точку, наш счёт —
    // до 1–2 из 255); для неё размытие берётся с весами Photoshop, для узкого ореола — честный колокол.
    const Planes sharp = toPlanes(src, 0);
    const Planes soft = blurred(sharp, sigmaOf(radius), Sides{true, true, true, true}, 0, false, !classic);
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
