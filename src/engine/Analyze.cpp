#include "Analyze.h"
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <map>
#include <numeric>
#include <set>

using namespace CvLike;

namespace Analyze {

// ---------------------------------------------------------------- numpy

namespace {
// np.add.reduce для float32: попарное сложение numpy (pairwise_sum, блоки по 8, до 128 — без деления)
float pairwiseSum(const float *a, size_t n) {
    if (n < 8) {
        float r = -0.0f;
        for (size_t i = 0; i < n; ++i)
            r += a[i];
        return r;
    }
    if (n <= 128) {
        float r[8];
        for (int j = 0; j < 8; ++j)
            r[j] = a[j];
        size_t i = 8;
        for (; i < n - n % 8; i += 8)
            for (int j = 0; j < 8; ++j)
                r[j] += a[i + size_t(j)];
        float res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i)
            res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwiseSum(a, n2) + pairwiseSum(a + n2, n - n2);
}

// Индекс как в numpy (_compute_virtual_index для linear: n·q + (1 − q) − 1) и соседи (_get_indexes)
template <typename T>
T quantile(std::vector<T> v, double q) {
    if (v.empty())
        return T(std::nan(""));
    std::sort(v.begin(), v.end());
    const double qq = q / 100.0, n = double(v.size());
    const double vi = n * qq + (1.0 + qq * (1.0 - 1.0 - 1.0)) - 1.0;
    if (vi >= n - 1)
        return v.back();
    if (vi < 0)
        return v.front();
    const size_t lo = size_t(std::floor(vi));
    const double g = vi - double(lo);
    const T a = v[lo], b = v[lo + 1], d = b - a;
    // numpy._lerp: число Python (g) приводится к типу массива
    return g >= 0.5 ? T(b - T(d * T(1.0 - g))) : T(a + T(d * T(g)));
}
}

double percentile(std::vector<double> v, double q) { return quantile(std::move(v), q); }
float percentileF(std::vector<float> v, double q) { return quantile(std::move(v), q); }

float medianF(std::vector<float> v) {
    if (v.empty())
        return std::nanf("");
    const size_t n = v.size(), m = n / 2;
    std::nth_element(v.begin(), v.begin() + m, v.end());
    const float hi = v[m];
    if (n % 2)
        return hi;
    const float lo = *std::max_element(v.begin(), v.begin() + m);
    return (lo + hi) / 2.0f;
}

double medianD(std::vector<double> v) {
    if (v.empty())
        return std::nan("");
    const size_t n = v.size(), m = n / 2;
    std::nth_element(v.begin(), v.begin() + m, v.end());
    const double hi = v[m];
    if (n % 2)
        return hi;
    const double lo = *std::max_element(v.begin(), v.begin() + m);
    return (lo + hi) / 2.0;
}

double pyRound(double x, int digits) {
    if (digits == 0)
        return std::nearbyint(x);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", digits, x);   // точное округление двоичного числа, половины — к чётному
    return std::strtod(buf, nullptr);
}

namespace {
// np.linalg.norm(..., axis=1) и ((a − b) ** 2).sum(axis=1): сумма квадратов по порядку, во float32
inline float normRow(const Color &a) {
    float s = a[0] * a[0];
    s = s + a[1] * a[1];
    s = s + a[2] * a[2];
    return std::sqrt(s);
}
// np.dot и np.linalg.norm одного вектора float32 (numpy → cblas_sdot OpenBLAS): произведения во float32,
// сумма в double, итог — float32 (сверено с numpy на 20 000 случайных векторов)
inline float dot1(const Color &a, const Color &b) {
    double s = 0;
    for (int k = 0; k < 3; ++k)
        s += double(float(a[size_t(k)] * b[size_t(k)]));
    return float(s);
}
inline float norm1(const Color &a) { return std::sqrt(dot1(a, a)); }
inline Color sub(const Color &a, const Color &b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline Color axpy(const Color &p, float t, const Color &d) { return {p[0] + t * d[0], p[1] + t * d[1], p[2] + t * d[2]}; }
// Расстояние от цвета c до отрезка p … p + d: c − (p + clip(dot(c − p, d) / dd, 0, 1) · d), всё во float32
inline float offSeg(const Color &c, const Color &p, const Color &d, float dd) {
    const float t = std::clamp(dot1(sub(c, p), d) / dd, 0.0f, 1.0f);
    return norm1(sub(c, axpy(p, t, d)));
}
inline float dist3(const uint8_t *p, const Color &c) {
    const float d0 = float(p[0]) - c[0], d1 = float(p[1]) - c[1], d2 = float(p[2]) - c[2];
    float s = d0 * d0;
    s = s + d1 * d1;
    s = s + d2 * d2;
    return std::sqrt(s);
}
// медиана по каналам точек p (np.median(px, axis=0) для float32)
Color medianColor(const std::vector<const uint8_t *> &p) {
    Color c{};
    for (int k = 0; k < 3; ++k) {
        std::vector<float> v;
        v.reserve(p.size());
        for (const uint8_t *q : p)
            v.push_back(float(q[k]));
        c[size_t(k)] = medianF(std::move(v));
    }
    return c;
}
Color medianColorF(const std::vector<Color> &p) {
    Color c{};
    for (int k = 0; k < 3; ++k) {
        std::vector<float> v;
        v.reserve(p.size());
        for (const Color &q : p)
            v.push_back(q[size_t(k)]);
        c[size_t(k)] = medianF(std::move(v));
    }
    return c;
}
double meanD(const std::vector<double> &v) { return v.empty() ? std::nan("") : std::accumulate(v.cbegin(), v.cend(), 0.0) / double(v.size()); }
double stdD(const std::vector<double> &v) {
    const double m = meanD(v);
    double s = 0;
    for (double x : v)
        s += (x - m) * (x - m);
    return std::sqrt(s / double(v.size()));
}
// cv2.connectedComponentsWithStats с центрами
struct Comps { int n = 0; std::vector<int> lab; std::vector<Stat> st; std::vector<double> cx, cy; };
Comps comps(const Gray &m, int conn, bool centroids = false) {
    Comps c;
    c.n = connectedComponents(m, conn, c.lab, &c.st);
    if (centroids) {
        c.cx.assign(size_t(c.n), 0);
        c.cy.assign(size_t(c.n), 0);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                if (const int l = c.lab[size_t(y) * m.w + x]) {
                    c.cx[size_t(l)] += x;
                    c.cy[size_t(l)] += y;
                }
        for (int l = 1; l < c.n; ++l) {
            c.cx[size_t(l)] /= c.st[size_t(l)].area;
            c.cy[size_t(l)] /= c.st[size_t(l)].area;
        }
    }
    return c;
}
Gray binarize(const Gray &m) {
    Gray o(m.w, m.h);
    for (size_t i = 0; i < m.px.size(); ++i)
        o.px[i] = m.px[i] > 0;
    return o;
}
long sumOf(const Gray &m) {
    long s = 0;
    for (uint8_t v : m.px)
        s += v;
    return s;
}
}

Rgb crop(const Rgb &img, int x0, int y0, int x1, int y1) {
    x0 = std::clamp(x0, 0, img.w);
    x1 = std::clamp(x1, x0, img.w);
    y0 = std::clamp(y0, 0, img.h);
    y1 = std::clamp(y1, y0, img.h);
    Rgb out{x1 - x0, y1 - y0, std::vector<uint8_t>(size_t(x1 - x0) * size_t(y1 - y0) * 3)};
    for (int y = y0; y < y1; ++y)
        std::copy_n(img.at(x0, y), size_t(x1 - x0) * 3, out.at(0, y - y0));
    return out;
}

QString hex(const Color &c) {
    auto v = [](float f) { return int(std::max(0.0, std::min(255.0, std::nearbyint(double(f))))); };
    return QString::asprintf("#%02x%02x%02x", v(c[0]), v(c[1]), v(c[2]));
}

// ---------------------------------------------------------------- фон и грубая маска

Color bgInfo(const Rgb &crop, double *uniform) {
    // border_pixels: две строки сверху, снизу, два столбца слева, справа (в этом порядке)
    std::vector<const uint8_t *> b;
    const int t = 2, h = crop.h, w = crop.w;
    for (int y = 0; y < std::min(t, h); ++y)
        for (int x = 0; x < w; ++x)
            b.push_back(crop.at(x, y));
    for (int y = std::max(0, h - t); y < h; ++y)
        for (int x = 0; x < w; ++x)
            b.push_back(crop.at(x, y));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < std::min(t, w); ++x)
            b.push_back(crop.at(x, y));
    for (int y = 0; y < h; ++y)
        for (int x = std::max(0, w - t); x < w; ++x)
            b.push_back(crop.at(x, y));
    const Color bg = medianColor(b);
    if (uniform) {
        long same = 0;
        for (const uint8_t *p : b)
            same += dist3(p, bg) < 26;
        *uniform = b.empty() ? 0.0 : double(same) / double(b.size());
    }
    return bg;
}

Gray roughTextMask(const Rgb &crop) {
    const int h = crop.h, w = crop.w;
    Gray m(w, h);
    if (h < 6 || w < 6)
        return m;
    double uni = 0;
    const Color bg = bgInfo(crop, &uni);
    if (uni > 0.8) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                m.at(x, y) = dist3(crop.at(x, y), bg) > 60;
    } else {
        Gray g(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                g.at(x, y) = gray(crop.at(x, y));
        const int th = otsu(g);
        long ones = 0;
        for (size_t i = 0; i < g.px.size(); ++i)
            ones += (m.px[i] = g.px[i] > th);
        if (double(ones) / double(m.px.size()) > 0.5)
            for (uint8_t &v : m.px)
                v = 1 - v;
    }
    return m;
}

// ---------------------------------------------------------------- строки

namespace {
QList<std::pair<int, int>> runs(const std::vector<bool> &flags) {
    QList<std::pair<int, int>> out;
    int start = -1;
    for (int i = 0; i < int(flags.size()); ++i) {
        if (flags[size_t(i)] && start < 0)
            start = i;
        else if (!flags[size_t(i)] && start >= 0) {
            out.append({start, i});
            start = -1;
        }
    }
    if (start >= 0)
        out.append({start, int(flags.size())});
    return out;
}
}

QList<Line> splitLines(const Gray &mask) {
    const int h = mask.h, w = mask.w;
    QList<Line> lines;
    if (sumOf(mask) < 8)
        return lines;
    std::vector<long> rows(size_t(h), 0);
    long rmax = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            rows[size_t(y)] += mask.at(x, y);
        rmax = std::max(rmax, rows[size_t(y)]);
    }
    std::vector<bool> flags(static_cast<size_t>(h));
    const double lim = std::max(1.0, 0.02 * double(rmax));
    for (int y = 0; y < h; ++y)
        flags[size_t(y)] = double(rows[size_t(y)]) > lim;
    const QList<std::pair<int, int>> rs = runs(flags);
    if (rs.isEmpty())
        return lines;
    std::vector<int> heights;
    for (const auto &r : rs)
        heights.push_back(r.second - r.first);
    std::sort(heights.begin(), heights.end());
    double med = heights[heights.size() / 2];
    std::vector<double> big;
    for (const auto &r : rs)
        if (r.second - r.first >= 0.5 * med)
            big.push_back(r.second - r.first);
    if (big.empty())
        for (const auto &r : rs)
            big.push_back(r.second - r.first);
    med = medianD(big);
    // слить точки над i, запятые, хвостики с ближайшей строкой
    QList<std::pair<int, int>> merged;
    for (const auto &[a, b] : rs) {
        if (!merged.isEmpty() && (b - a) < 0.45 * med && (a - merged.last().second) < 0.35 * med)
            merged.last().second = b;
        else if (!merged.isEmpty() && (merged.last().second - merged.last().first) < 0.45 * med && (a - merged.last().second) < 0.35 * med)
            merged.last().second = b;
        else
            merged.append({a, b});
    }
    for (const auto &[a, b] : merged) {
        if ((b - a) < std::max(3.0, 0.3 * med))
            continue;
        int c0 = -1, c1 = -1;
        for (int x = 0; x < w; ++x) {
            bool any = false;
            for (int y = a; y < b && !any; ++y)
                any = mask.at(x, y) != 0;
            if (any) {
                if (c0 < 0)
                    c0 = x;
                c1 = x;
            }
        }
        if (c0 < 0)
            continue;
        lines.append({a, b, c0, c1 + 1});
    }
    if (lines.size() > 1) {   // строки-«мусор» (несколько случайных точек) не считаем
        std::vector<double> mass;
        for (const Line &l : lines) {
            long s = 0;
            for (int y = l.y0; y < l.y1; ++y)
                for (int x = 0; x < w; ++x)
                    s += mask.at(x, y);
            mass.push_back(double(s));
        }
        const double top = *std::max_element(mass.cbegin(), mass.cend());
        QList<Line> kept;
        for (int i = 0; i < lines.size(); ++i)
            if (mass[size_t(i)] >= 0.12 * top)
                kept.append(lines[i]);
        lines = kept;
    }
    return lines;
}

Gray rotateMask(const Gray &mask, double angle) {
    const int h = mask.h, w = mask.w;
    const int d = int(std::ceil(std::hypot(double(h), double(w)))) + 4;
    Gray canvas(d, d);
    const int oy = (d - h) / 2, ox = (d - w) / 2;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            canvas.at(ox + x, oy + y) = mask.at(x, y);
    double M[6];
    rotationMatrix(d / 2.0, d / 2.0, angle, 1.0, M);
    return warpAffineNearest(canvas, M, d, d);
}

double estimateAngle(const Gray &mask, double base, int span) {
    if (sumOf(mask) < 30)
        return base;
    const int h = mask.h, w = mask.w;
    const double s = 220.0 / std::max(h, w);
    Gray small = s < 1 ? resizeArea(mask, std::max(8, int(w * s)), std::max(8, int(h * s))) : mask;
    small = binarize(small);
    auto score = [&](double a) {
        const Gray r = rotateMask(small, -a);
        double tot = 0;
        for (int y = 0; y < r.h; ++y) {
            double p = 0;
            for (int x = 0; x < r.w; ++x)
                p += r.at(x, y);
            tot += p * p;
        }
        return tot;
    };
    double bestA = base, bestS = score(base);
    const double s0 = bestS;
    for (int a = int(base) - span; a < int(base) + span + 1; a += 4) {
        const double sc = score(a);
        if (sc > bestS) {
            bestA = a;
            bestS = sc;
        }
    }
    // np.arange(best_a - 3, best_a + 3.01, 1.0)
    const double start = bestA - 3;
    const int n = int(std::ceil((bestA + 3.01 - start) / 1.0));
    for (int i = 0; i < n; ++i) {
        const double a = start + i * 1.0;
        const double sc = score(a);
        if (sc > bestS) {
            bestA = a;
            bestS = sc;
        }
    }
    if (bestS < s0 * 1.12 || std::abs(bestA - base) < 3)
        return base;
    return bestA;
}

// ---------------------------------------------------------------- маска букв по чистке

std::vector<int> tolerantDiff(const Rgb &orig, const Rgb &clean) {
    const int w = orig.w, h = orig.h;
    // по каждому каналу — диапазон чистой картинки в окне 7 × 7 (сжатие и расширение OpenCV)
    std::vector<int> d(size_t(w) * h, 0);
    const Kernel k = rect(7, 7);
    for (int c = 0; c < 3; ++c) {
        Gray ch(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                ch.at(x, y) = clean.at(x, y)[c];
        // окно для расширения/сжатия по значениям 0–255 — обычный (медленный) путь CvLike
        const Gray lo = erode(ch, k), hi = dilate(ch, k);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int o = orig.at(x, y)[c];
                const int v = std::max(std::max(o - int(hi.at(x, y)), int(lo.at(x, y)) - o), 0);
                d[size_t(y) * w + x] = std::max(d[size_t(y) * w + x], v);
            }
    }
    return d;
}

Gray textMaskFromClean(const Rgb &orig, const Rgb &clean, int thr) {
    Gray m(orig.w, orig.h);
    const std::vector<int> d = tolerantDiff(orig, clean);
    for (size_t i = 0; i < m.px.size(); ++i)
        m.px[i] = d[i] > thr;
    m = open(m, rect(2, 2));
    // убрать мелкий мусор
    const Comps c = comps(m, 8);
    if (c.n > 1) {
        std::vector<double> areas;
        for (int i = 1; i < c.n; ++i)
            areas.push_back(c.st[size_t(i)].area);
        const double big = percentile(areas, 90);
        std::vector<bool> small(size_t(c.n), false);
        bool any = false;
        for (int i = 1; i < c.n; ++i)
            if (c.st[size_t(i)].area < std::max(4.0, big * 0.02)) {
                small[size_t(i)] = true;
                any = true;
            }
        if (any)
            for (size_t i = 0; i < m.px.size(); ++i)
                if (small[size_t(c.lab[i])])
                    m.px[i] = 0;
    }
    return m;
}

Gray fillHoles(const Gray &mask) {
    Gray m = binarize(mask);
    const long s = sumOf(m);
    if (s == 0 || double(s) / double(m.px.size()) > 0.45)
        return m;
    const Gray holes = enclosed(m);
    for (size_t i = 0; i < m.px.size(); ++i)
        if (holes.px[i])
            m.px[i] = 1;
    return m;
}

double wordAngle(const Gray &mask, double fallback) {
    const Comps c = comps(binarize(mask), 8, true);
    struct C { int h, area; double cx, cy; };
    std::vector<C> cs;
    for (int k = 1; k < c.n; ++k)
        if (c.st[size_t(k)].area >= 12)
            cs.push_back({c.st[size_t(k)].height, c.st[size_t(k)].area, c.cx[size_t(k)], c.cy[size_t(k)]});
    if (cs.empty())
        return 0.0;
    int hmax = 0;
    for (const C &x : cs)
        hmax = std::max(hmax, x.h);
    std::vector<C> big;
    for (const C &x : cs)
        if (x.h >= 0.62 * hmax)
            big.push_back(x);
    std::stable_sort(big.begin(), big.end(), [](const C &a, const C &b) { return a.cx < b.cx; });
    if (big.size() < 2)
        return 0.0;    // одна буква — наклон не определить, ставим ровно
    double xmin = DBL_MAX, xmax = -DBL_MAX;
    for (const C &x : big) {
        xmin = std::min(xmin, x.cx);
        xmax = std::max(xmax, x.cx);
    }
    if (xmax - xmin < 0.6 * hmax)
        return std::abs(fallback) > 25 ? 0.0 : fallback;
    // np.polyfit(xs, ys, 1): прямая по наименьшим квадратам
    const double n = double(big.size());
    double sx = 0, sy = 0;
    for (const C &x : big) {
        sx += x.cx;
        sy += x.cy;
    }
    const double mx = sx / n, my = sy / n;
    double sxx = 0, sxy = 0;
    for (const C &x : big) {
        sxx += (x.cx - mx) * (x.cx - mx);
        sxy += (x.cx - mx) * (x.cy - my);
    }
    const double k = sxy / sxx, c0 = my - k * mx;
    const double ang = -std::atan(k) * 180.0 / M_PI;   // в картинке y растёт вниз, а наклон — против часовой
    double off = 0;
    for (const C &x : big)
        off = std::max(off, std::abs(x.cy - (k * x.cx + c0)));
    if (off > 0.3 * hmax || std::abs(ang) > 45)
        return std::abs(fallback) <= 30 ? fallback : 0.0;
    return pyRound(ang);
}

// ---------------------------------------------------------------- расположение

std::optional<Geom> geometry(const Gray &mask, const QString &orient, int nChars) {
    if (mask.empty() || sumOf(mask) < 25)
        return std::nullopt;
    const double base = orient == QLatin1String("ccw") ? 90.0 : orient == QLatin1String("cw") ? -90.0 : 0.0;
    // буквы столбиком стоят ровно: наклон для них не ищем
    double angle = orient == QLatin1String("stack") ? 0.0 : estimateAngle(mask, base, base == 0 ? 40 : 20);
    if (orient == QLatin1String("h") && nChars > 0 && nChars <= 6)
        angle = wordAngle(mask, angle);
    const Gray rot = rotateMask(binarize(mask), -angle);
    const QList<Line> lines = splitLines(rot);
    if (lines.isEmpty())
        return std::nullopt;
    std::vector<double> heights;
    for (const Line &l : lines)
        heights.push_back(l.y1 - l.y0);
    double cap = medianD(heights);
    bool flat = false;
    double wText = 0;
    if (lines.size() == 1 && orient == QLatin1String("h")) {
        // Одна строка (обычно звук): настоящая высота буквы — самое высокое отдельное пятно
        const Comps c = comps(binarize(rot), 8);
        std::vector<int> hs;
        for (int k = 1; k < c.n; ++k)
            if (c.st[size_t(k)].area >= 20)
                hs.push_back(c.st[size_t(k)].height);
        const int hmax = hs.empty() ? 0 : *std::max_element(hs.cbegin(), hs.cend());
        if (!hs.empty() && 0.35 * cap <= hmax && hmax <= cap * 1.02) {
            std::vector<double> tall;
            for (int v : hs)
                if (v >= 0.5 * hmax)
                    tall.push_back(v);
            cap = std::min(cap, meanD(tall));
        }
        for (int k = 1; k < c.n && !flat; ++k)
            flat = c.st[size_t(k)].area >= 20 && c.st[size_t(k)].height < 0.45 * cap && c.st[size_t(k)].width > 0.7 * cap;
        int lx0 = INT_MAX, lx1 = INT_MIN;
        bool any = false;
        if (!hs.empty())
            for (int k = 1; k < c.n; ++k)
                if (c.st[size_t(k)].area >= 20 && c.st[size_t(k)].height >= 0.5 * hmax) {
                    lx0 = std::min(lx0, c.st[size_t(k)].left);
                    lx1 = std::max(lx1, c.st[size_t(k)].left + c.st[size_t(k)].width);
                    any = true;
                }
        wText = any ? double(lx1 - lx0) : 0.0;
    }
    double spacing = 1.25;
    if (lines.size() > 1) {
        std::vector<double> diffs;
        for (int i = 1; i < lines.size(); ++i)
            diffs.push_back(lines[i].y0 - lines[i - 1].y0);
        const double pitch = medianD(diffs);
        spacing = cap > 0 ? pitch / cap : 1.25;
    }
    spacing = std::min(2.2, std::max(1.15, spacing));
    int x0 = INT_MAX, x1 = INT_MIN;
    for (const Line &l : lines) {
        x0 = std::min(x0, l.x0);
        x1 = std::max(x1, l.x1);
    }
    const int y0 = lines.first().y0, y1 = lines.last().y1;
    std::vector<double> widths;
    for (const Line &l : lines)
        widths.push_back(l.x1 - l.x0);
    QString align = QStringLiteral("center");
    if (lines.size() == 2) {
        const int dl = std::abs(lines[0].x0 - lines[1].x0), dr = std::abs(lines[0].x1 - lines[1].x1);
        if (dl < cap * 0.2 && dr > cap * 0.7)
            align = QStringLiteral("left");
        else if (dr < cap * 0.2 && dl > cap * 0.7)
            align = QStringLiteral("right");
    }
    if (lines.size() >= 3) {
        std::vector<double> ls, rs, cs;
        for (const Line &l : lines) {
            ls.push_back(l.x0);
            rs.push_back(l.x1);
            cs.push_back((l.x0 + l.x1) / 2.0);
        }
        const double lefts = stdD(ls), rights = stdD(rs), cents = stdD(cs);
        const double best = std::min({lefts, rights, cents});
        if (best == lefts && lefts < cents * 0.5 && lefts < cap * 0.35)
            align = QStringLiteral("left");
        else if (best == rights && rights < cents * 0.5 && rights < cap * 0.35)
            align = QStringLiteral("right");
    }
    int nLines = int(lines.size());
    // строки с обводкой часто слипаются в одну «строку» — сверяемся с числом букв
    if (nChars >= 6 && orient == QLatin1String("h") && x1 - x0 > 0 && y1 - y0 > 0) {
        const double est = std::sqrt(double(x1 - x0) * (y1 - y0) / (0.95 * nChars));
        if (cap > 1.6 * est) {
            cap = est;
            nLines = std::max(1, int(pyRound((y1 - y0) / (cap * 1.2))));
            spacing = 1.2;
        }
    }
    const bool vertical = orient == QLatin1String("stack")
                          || (lines.size() >= 3 && medianD(widths) <= cap * 1.45 && std::abs(angle) < 20
                              && (nChars <= 0 || nChars <= lines.size() * 1.4));
    // центр блока обратно в координаты маски
    const int d = rot.h;
    const double cxr = (x0 + x1) / 2.0, cyr = (y0 + y1) / 2.0;
    double M[6];
    rotationMatrix(d / 2.0, d / 2.0, angle, 1.0, M);
    const double px = M[0] * cxr + M[1] * cyr + M[2], py = M[3] * cxr + M[4] * cyr + M[5];
    Geom g;
    g.angle = pyRound(angle, 1);
    g.cx = px - (d - mask.w) / 2;
    g.cy = py - (d - mask.h) / 2;
    g.w = x1 - x0;
    g.h = y1 - y0;
    g.cap = cap;
    g.spacing = pyRound(spacing, 3);
    g.align = align;
    g.nLines = nLines;
    g.vertical = vertical;
    g.flatMarks = flat;
    g.wText = wText;
    return g;
}

// ---------------------------------------------------------------- буквы с толстой обводкой

namespace {
// Тонкая обводка: настоящий цвет и ширина (analyze._thin_stroke)
std::optional<std::pair<QString, double>> thinStroke(const Rgb &orig, const Gray &m, const Color &ci, const Color &co, double sw) {
    std::vector<Color> px, outPx;
    std::vector<float> di;
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            if (m.at(x, y)) {
                const uint8_t *p = orig.at(x, y);
                const Color c{float(p[0]), float(p[1]), float(p[2])};
                px.push_back(c);
                const float dO = normRow(sub(c, co)), dI = normRow(sub(c, ci));
                di.push_back(dI);
                if (dO < dI)
                    outPx.push_back(c);
            }
    if (outPx.size() < 20)
        return std::nullopt;
    std::vector<float> lum;
    for (const Color &c : outPx)
        lum.push_back((c[0] + c[1] + c[2]) / 3.0f);     // mean(axis=1) во float32
    const bool darker = (co[0] + co[1] + co[2]) / 3.0f < (ci[0] + ci[1] + ci[2]) / 3.0f;
    const float lim = darker ? percentileF(lum, 20) : percentileF(lum, 80);
    std::vector<Color> edge;
    for (size_t i = 0; i < outPx.size(); ++i)
        if (darker ? lum[i] <= lim : lum[i] >= lim)
            edge.push_back(outPx[i]);
    const Color trueC = medianColorF(edge);
    if (norm1(sub(trueC, co)) < 15)
        return std::nullopt;   // цвет и так чистый — обводка настоящая, широкая
    long nTrue = 0;
    for (size_t i = 0; i < px.size(); ++i)
        nTrue += normRow(sub(px[i], trueC)) < 0.8f * di[i];
    const Gray er = erode(m, rect(3, 3));
    long per = 0;
    for (size_t i = 0; i < m.px.size(); ++i)
        per += m.px[i] & (1 - er.px[i]);
    if (per <= 0)
        return std::nullopt;
    const double wTrue = double(nTrue) / double(per);
    if (wTrue >= sw)
        return std::nullopt;
    return std::make_pair(hex(trueC), pyRound(std::max(1.0, wTrue), 1));
}

// Площадь выпуклой оболочки точек (contourArea(convexHull(...)) у внешнего контура пятна)
double hullArea(std::vector<std::pair<int, int>> pts) {
    std::sort(pts.begin(), pts.end());
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    if (pts.size() < 3)
        return 0;
    auto cross = [](const std::pair<int, int> &o, const std::pair<int, int> &a, const std::pair<int, int> &b) {
        return double(a.first - o.first) * (b.second - o.second) - double(a.second - o.second) * (b.first - o.first);
    };
    std::vector<std::pair<int, int>> h(pts.size() * 2);
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && cross(h[k - 2], h[k - 1], pts[i]) <= 0)
            --k;
        h[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, t = k + 1; i > 0; --i) {
        while (k >= t && cross(h[k - 2], h[k - 1], pts[i - 1]) <= 0)
            --k;
        h[k++] = pts[i - 1];
    }
    h.resize(k - 1);
    double a = 0;
    for (size_t i = 0; i < h.size(); ++i) {
        const auto &p = h[i], &q = h[(i + 1) % h.size()];
        a += double(p.first) * q.second - double(q.first) * p.second;
    }
    return std::abs(a) / 2;
}
}

std::optional<Letters> letters(const Rgb &orig, const Rgb &clean, const Gray &mask, Rng &rng) {
    const int w = mask.w, h = mask.h;
    const Gray m = binarize(mask);
    const long n = sumOf(m);
    if (n < 200)
        return std::nullopt;
    const Floats dt = distanceL2(m, 3);
    std::vector<float> data;
    std::vector<float> dts;
    std::vector<size_t> where;    // индекс точки в куске
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (m.at(x, y)) {
                const uint8_t *p = orig.at(x, y);
                data.insert(data.end(), {float(p[0]), float(p[1]), float(p[2])});
                dts.push_back(dt.at(x, y));
                where.push_back(size_t(y) * w + x);
            }
    if (percentileF(dts, 95) < 3.0f)
        return std::nullopt;   // тонкий текст без обводки
    std::vector<int> labels;
    std::vector<float> cent;
    rng = Rng(7);              // cv2.setRNGSeed(7)
    kmeans(data, 3, 3, 25, 1.0, 4, rng, labels, cent);
    auto center = [&](int k) { return Color{cent[size_t(k) * 3], cent[size_t(k) * 3 + 1], cent[size_t(k) * 3 + 2]}; };
    // близкие цвета — это один цвет
    std::vector<int> group{0, 1, 2};
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            if (norm1(sub(center(i), center(j))) < 48) {
                const int gi = group[size_t(i)], gj = group[size_t(j)];
                for (int &g : group)
                    if (g == gj)
                        g = gi;
            }
    std::set<int> idsSet(group.cbegin(), group.cend());
    if (idsSet.size() < 2)
        return std::nullopt;
    std::vector<int> lab(labels.size());
    for (size_t i = 0; i < labels.size(); ++i)
        lab[i] = group[size_t(labels[i])];
    struct St { int g; long n; double edge; float deep; Color c; double out = 1.0; };
    std::vector<St> stats;
    for (int g : idsSet) {
        long cnt = 0, edgeN = 0;
        std::vector<float> d;
        std::vector<Color> cs;
        for (size_t i = 0; i < lab.size(); ++i)
            if (lab[i] == g) {
                ++cnt;
                edgeN += dts[i] <= 1.6f;
                d.push_back(dts[i]);
                cs.push_back({data[i * 3], data[i * 3 + 1], data[i * 3 + 2]});
            }
        if (cnt < 0.04 * n)
            continue;
        stats.push_back({g, cnt, double(edgeN) / double(cnt), medianF(d), medianColorF(cs)});
    }
    if (stats.size() < 2)
        return std::nullopt;
    std::vector<const uint8_t *> cpx;
    for (size_t i : where)
        cpx.push_back(clean.at(int(i % w), int(i / w)));
    const Color bg = medianColor(cpx);
    std::vector<int> full(size_t(w) * h, -1);
    for (size_t i = 0; i < where.size(); ++i)
        full[where[i]] = lab[i];
    std::map<int, Gray> rings;
    for (St &a : stats) {
        Gray am(w, h);
        for (size_t i = 0; i < full.size(); ++i)
            am.px[i] = full[i] == a.g;
        const Gray dil = dilate(dilate(am, rect(3, 3)), rect(3, 3));     // iterations=2
        Gray ring(w, h);
        long tot = 0, outside = 0;
        for (size_t i = 0; i < ring.px.size(); ++i)
            if (dil.px[i] && !am.px[i]) {
                ring.px[i] = 1;
                ++tot;
                outside += full[i] == -1;
            }
        a.out = tot ? double(outside) / double(tot) : 1.0;
        rings[a.g] = ring;
    }
    auto surround = [&](const St &a, const St &b) {
        const Gray &ring = rings[a.g];
        long tot = 0, hit = 0;
        for (size_t i = 0; i < ring.px.size(); ++i)
            if (ring.px[i]) {
                ++tot;
                hit += full[i] == b.g;
            }
        return tot ? double(hit) / double(tot) : 0.0;
    };
    const St *inner = nullptr, *outer = nullptr;
    double bestS = -1;
    for (const St &a : stats)
        for (const St &b2 : stats) {
            if (&a == &b2 || norm1(sub(a.c, b2.c)) < 70)
                continue;
            const double sab = surround(a, b2), sba = surround(b2, a);
            if (sab >= 0.45 && sab > sba + 0.08 && a.out < b2.out && (!inner || sab > bestS)) {
                bestS = sab;
                inner = &a;
                outer = &b2;
            }
        }
    if (!inner)
        return std::nullopt;
    Gray blob(w, h);
    for (size_t i = 0; i < full.size(); ++i)
        blob.px[i] = full[i] == inner->g;
    const Comps bc = comps(blob, 8);
    bool panel = false;
    if (bc.n > 1 && double(inner->deep) > 3.0 * std::max(double(outer->deep), 1.5) && inner->n > outer->n) {
        int k = 1;
        for (int i = 2; i < bc.n; ++i)
            if (bc.st[size_t(i)].area > bc.st[size_t(k)].area)
                k = i;
        const bool onePiece = bc.st[size_t(k)].area >= 0.85 * double(sumOf(blob));
        std::vector<std::pair<int, int>> pts;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (bc.lab[size_t(y) * w + x] == k)
                    pts.push_back({x, y});
        const double hull = hullArea(pts);
        const double solid = hull > 1 ? double(bc.st[size_t(k)].area) / hull : 0.0;
        Gray thinM(w, h);
        for (size_t i = 0; i < full.size(); ++i)
            thinM.px[i] = full[i] == outer->g;
        std::vector<int> tl;
        const int nThin = connectedComponents(thinM, 8, tl) - 1;
        panel = onePiece && solid >= 0.75 && nThin >= 3;
    }
    if (panel) {
        // «буквы» — плашка или блик, текст — тонкие линии поверх: буквы — второй цвет, обводки нет
        Gray thin(w, h);
        for (size_t i = 0; i < full.size(); ++i)
            thin.px[i] = full[i] == outer->g;
        thin = open(thin, rect(2, 2));
        if (sumOf(thin) < 40)
            return std::nullopt;
        return Letters{thin, hex(outer->c), QString(), 0.0};
    }
    Color ci = inner->c;
    const Color co = outer->c;
    const Color seg = sub(bg, ci);
    const float L = dot1(seg, seg);
    const double off = L > 1 ? double(offSeg(co, ci, seg, L)) : 99.0;
    if (off < 40 || norm1(sub(co, bg)) < 35 || outer->n < 0.15 * n)
        return std::nullopt;
    auto offLine = [](const Color &c, const Color &p, const Color &q) {
        const Color d = sub(q, p);
        const float dd = dot1(d, d);
        if (dd <= 1)
            return double(norm1(sub(c, p)));
        return double(offSeg(c, p, d, dd));
    };
    std::vector<const St *> inners{inner};
    for (const St &a : stats)
        if (&a != inner && &a != outer && norm1(sub(a.c, co)) >= 70 && norm1(sub(a.c, bg)) >= 70 && offLine(a.c, co, bg) >= 35
            && offLine(a.c, ci, co) >= 35 && surround(a, *outer) >= 0.45 && a.out < outer->out)
            inners.push_back(&a);
    Gray let(w, h);
    for (size_t i = 0; i < full.size(); ++i)
        for (const St *a : inners)
            if (full[i] == a->g)
                let.px[i] = 1;
    let = open(let, rect(2, 2));
    // значки рядом с текстом — не буквы: они другого цвета или сплошные и заметно толще линий букв
    {
        const Comps lc = comps(let, 8);
        const Floats dl = distanceL2(let, 3);
        struct Cm { int k, area; float th; double solid; };
        std::vector<Cm> cs;
        for (int k = 1; k < lc.n; ++k) {
            const int area = lc.st[size_t(k)].area;
            if (area < 12)
                continue;
            float th = 0;
            for (size_t i = 0; i < lc.lab.size(); ++i)
                if (lc.lab[i] == k)
                    th = std::max(th, dl.v[i]);
            cs.push_back({k, area, th, area / double(lc.st[size_t(k)].width * lc.st[size_t(k)].height)});
        }
        if (!cs.empty()) {
            std::map<int, std::pair<int, int>> dims;
            for (const Cm &c : cs)
                dims[c.k] = {lc.st[size_t(c.k)].width, lc.st[size_t(c.k)].height};
            std::map<int, bool> isBlob;
            for (const Cm &c : cs)
                isBlob[c.k] = 2 * c.th >= 0.55 * std::min(dims[c.k].first, dims[c.k].second) && c.solid > 0.5;
            std::vector<double> linesTh, hs;
            for (const Cm &c : cs)
                if (!isBlob[c.k]) {
                    linesTh.push_back(2 * double(c.th));
                    hs.push_back(dims[c.k].second);
                }
            std::sort(linesTh.begin(), linesTh.end());
            std::sort(hs.begin(), hs.end());
            const double strokeTh = linesTh.empty() ? 0.0 : linesTh[linesTh.size() / 2];
            const double medH = hs.empty() ? 0.0 : hs[hs.size() / 2];
            for (const Cm &c : cs) {
                std::vector<const uint8_t *> sel;
                for (size_t i = 0; i < lc.lab.size(); ++i)
                    if (lc.lab[i] == c.k)
                        sel.push_back(orig.at(int(i % w), int(i / w)));
                const Color col = medianColor(sel);
                double nearest = DBL_MAX;
                for (const St *a : inners)
                    nearest = std::min(nearest, double(norm1(sub(col, a->c))));
                const bool far = nearest > 60;
                const int mn = std::min(dims[c.k].first, dims[c.k].second), mx = std::max(dims[c.k].first, dims[c.k].second);
                if (far || (strokeTh > 0 && isBlob[c.k] && (mn > std::max(2.5 * strokeTh, 0.55 * medH) || mx < 0.5 * medH)))
                    for (size_t i = 0; i < lc.lab.size(); ++i)
                        if (lc.lab[i] == c.k)
                            let.px[i] = 0;
            }
        }
    }
    if (sumOf(let) > 0) {   // основной цвет букв — тот, которым написано больше всего
        const St *bestA = nullptr;
        long bestCnt = -1;
        for (const St *a : inners) {
            long cnt = 0;
            for (size_t i = 0; i < where.size(); ++i)
                cnt += let.px[where[i]] > 0 && lab[i] == a->g;
            if (cnt > bestCnt) {
                bestCnt = cnt;
                bestA = a;
            }
        }
        inner = bestA;
        ci = inner->c;
    }
    if (sumOf(let) < std::max(40.0, 0.08 * n))
        return std::nullopt;
    Gray ring(w, h), notLet(w, h);
    for (size_t i = 0; i < full.size(); ++i) {
        ring.px[i] = full[i] == outer->g;
        notLet.px[i] = let.px[i] == 0;
    }
    // ширина обводки — насколько далеко она отходит от края буквы
    const Floats away = distanceL2(notLet, 3);
    std::vector<float> vals, rdt;
    const Floats rd = distanceL2(ring, 3);
    for (size_t i = 0; i < ring.px.size(); ++i) {
        if (ring.px[i] && !let.px[i])
            vals.push_back(away.v[i]);
        if (ring.px[i])
            rdt.push_back(rd.v[i]);
    }
    const double lim = rdt.empty() ? 99.0 : 1.5 * 2.2 * double(percentileF(rdt, 90));
    double sw = vals.empty() ? 1.0 : pyRound(std::max(1.0, std::min(double(2.0f * medianF(vals)), lim)), 1);
    Floats deep = distanceL2(let, 3);
    Gray mainM(w, h);
    for (size_t i = 0; i < full.size(); ++i)
        mainM.px[i] = (full[i] == inner->g) && let.px[i];
    if (sumOf(mainM) > 5)
        deep = distanceL2(mainM, 3);
    std::vector<float> pos;
    for (float v : deep.v)
        if (v > 0)
            pos.push_back(v);
    const double thr = std::max(1.0, pos.empty() ? 0.0 : double(percentileF(pos, 50)));
    std::vector<const uint8_t *> corePx;
    for (size_t i = 0; i < deep.v.size(); ++i)
        if (deep.v[i] > 0 && deep.v[i] >= thr)
            corePx.push_back(orig.at(int(i % w), int(i / w)));
    const Color fill = corePx.size() > 5 ? medianColor(corePx) : ci;
    QString stroke = hex(co);
    if (const auto fix = thinStroke(orig, m, fill, co, sw)) {
        stroke = fix->first;
        sw = fix->second;
    }
    return Letters{let, hex(fill), stroke, sw};
}

bool outlined(const Gray &raw, const Gray &filled) {
    const Gray r = binarize(raw);
    const long rs = sumOf(r);
    if (rs < 25)
        return true;
    Gray holes(r.w, r.h);
    long hs = 0;
    for (size_t i = 0; i < holes.px.size(); ++i)
        hs += (holes.px[i] = filled.px[i] > 0 && r.px[i] == 0);
    const Comps c = comps(r, 8);
    std::vector<int> big;
    for (int k = 1; k < c.n; ++k)
        if (c.st[size_t(k)].area >= 20)
            big.push_back(k);
    if (big.size() < 3)
        return hs >= 0.5 * rs;
    const Gray near = dilate(holes, rect(3, 3));
    std::set<int> touched;
    for (size_t i = 0; i < near.px.size(); ++i)
        if (near.px[i])
            touched.insert(c.lab[i]);
    long with = 0;
    for (int k : big)
        with += touched.count(k);
    return with >= 0.85 * big.size();
}

// ---------------------------------------------------------------- цвет букв и обводки

namespace {
std::optional<Style> edgeOutline(const std::vector<float> &px, const std::vector<float> &dts, const Color &bg, Rng &rng) {
    std::vector<int> labels;
    std::vector<float> cent;
    kmeans(px, 3, 2, 20, 1.0, 3, rng, labels, cent);
    const Color c0{cent[0], cent[1], cent[2]}, c1{cent[3], cent[4], cent[5]};
    if (norm1(sub(c0, c1)) < 80)
        return std::nullopt;
    long edgeN = 0, e1n = 0;
    for (size_t i = 0; i < dts.size(); ++i)
        if (dts[i] <= 1.5f) {
            ++edgeN;
            e1n += labels[i] == 1;
        }
    if (edgeN < 30)
        return std::nullopt;
    const double e1 = double(e1n) / double(edgeN);
    if (0.2 < e1 && e1 < 0.8)
        return std::nullopt;
    const int outer = e1 >= 0.8 ? 1 : 0, inner = 1 - outer;
    long inN = 0;
    for (int l : labels)
        inN += l == inner;
    const double fracIn = double(inN) / double(labels.size());
    if (!(0.12 <= fracIn && fracIn <= 0.75))
        return std::nullopt;
    const Color ci = inner ? c1 : c0, co = outer ? c1 : c0;
    const Color seg = sub(bg, ci);
    const float L = dot1(seg, seg);
    const double off = L > 1 ? double(offSeg(co, ci, seg, L)) : 99.0;
    if (off < 45 || norm1(sub(co, bg)) < 45)
        return std::nullopt;
    std::vector<Color> inPx, outPx;
    std::vector<float> inD;
    for (size_t i = 0; i < labels.size(); ++i) {
        const Color c{px[i * 3], px[i * 3 + 1], px[i * 3 + 2]};
        if (labels[i] == inner) {
            inPx.push_back(c);
            inD.push_back(dts[i]);
        } else {
            outPx.push_back(c);
        }
    }
    return Style{hex(medianColorF(inPx)), hex(medianColorF(outPx)), pyRound(std::max(1.0, double(percentileF(inD, 10))), 1)};
}

Style styleImpl(const Rgb &orig, const Rgb &clean, const Gray &mask, bool dropSame, Rng &rng) {
    Style res;
    const int w = mask.w, h = mask.h;
    Gray m = binarize(mask);
    // точки, которые чистка не изменила, — не буквы (дырки в «О», «Д» и кромка фона)
    Gray same(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t *o = orig.at(x, y), *c = clean.at(x, y);
            const Color cc{float(c[0]), float(c[1]), float(c[2])};
            same.at(x, y) = dist3(o, cc) < 28;
        }
    long changed = 0, kept = 0, total = 0;
    for (size_t i = 0; i < m.px.size(); ++i) {
        total += m.px[i];
        changed += m.px[i] && !same.px[i];
        kept += m.px[i] && same.px[i];
    }
    if (dropSame && changed >= std::max(25.0, 0.3 * total) && kept < 0.5 * changed)
        for (size_t i = 0; i < m.px.size(); ++i)
            m.px[i] = m.px[i] && !same.px[i];
    const long n = sumOf(m);
    if (n < 25)
        return res;
    const Floats dt = distanceL2(m, 3);
    std::vector<float> px, dts;
    std::vector<const uint8_t *> cpx;
    std::vector<size_t> where;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (m.at(x, y)) {
                const uint8_t *p = orig.at(x, y);
                px.insert(px.end(), {float(p[0]), float(p[1]), float(p[2])});
                dts.push_back(dt.at(x, y));
                cpx.push_back(clean.at(x, y));
                where.push_back(size_t(y) * w + x);
            }
    const Color bg = medianColor(cpx);
    // цвет букв = самые «не похожие на фон» точки
    std::vector<float> far;
    for (size_t i = 0; i < dts.size(); ++i) {
        const float d0 = px[i * 3] - bg[0], d1 = px[i * 3 + 1] - bg[1], d2 = px[i * 3 + 2] - bg[2];
        float s = d0 * d0;
        s = s + d1 * d1;
        s = s + d2 * d2;
        far.push_back(std::sqrt(s));
    }
    const float p65 = percentileF(far, 65);
    std::vector<Color> core;
    for (size_t i = 0; i < far.size(); ++i)
        if (far[i] >= p65)
            core.push_back({px[i * 3], px[i * 3 + 1], px[i * 3 + 2]});
    res.fill = hex(medianColorF(core));
    // обводку ищем только у толстых букв
    if (n < 200 || percentileF(dts, 95) < 4.0f)
        return res;
    std::vector<int> labels;
    std::vector<float> cent;
    kmeans(px, 3, 2, 20, 1.0, 3, rng, labels, cent);
    const Color c0{cent[0], cent[1], cent[2]}, c1{cent[3], cent[4], cent[5]};
    if (norm1(sub(c0, c1)) < 70)
        return res;
    const float p75 = percentileF(dts, 75);
    long d0n = 0, d1n = 0;
    for (size_t i = 0; i < dts.size(); ++i)
        if (dts[i] >= p75)
            (labels[i] == 0 ? d0n : d1n)++;
    int inner = d0n >= d1n ? 0 : 1;
    long edgeN = 0, e1n = 0;
    for (size_t i = 0; i < dts.size(); ++i)
        if (dts[i] <= 1.5f) {
            ++edgeN;
            e1n += labels[i] == 1;
        }
    if (edgeN >= 30) {
        const double e1 = double(e1n) / double(edgeN);
        if (e1 >= 0.8)
            inner = 0;
        else if (e1 <= 0.2)
            inner = 1;
    }
    const int outer = 1 - inner;
    long outN = 0;
    for (int l : labels)
        outN += l == outer;
    const double frac = double(outN) / double(labels.size());
    if (!(0.12 <= frac && frac <= 0.72))
        return res;
    const Color co = outer ? c1 : c0, ci = inner ? c1 : c0;
    const Color seg = sub(bg, ci);
    const float L = dot1(seg, seg);
    const double off = L > 1 ? double(offSeg(co, ci, seg, L)) : double(norm1(sub(co, ci)));
    if (off < 45 || norm1(sub(co, bg)) < 45)
        return res;
    std::vector<float> innerD;
    for (size_t i = 0; i < dts.size(); ++i)
        if (labels[i] == inner)
            innerD.push_back(dts[i]);
    if (medianF(innerD) < 2.5f)
        return res;
    const float p40 = percentileF(innerD, 40);
    std::vector<Color> deep, outPx;
    for (size_t i = 0; i < dts.size(); ++i) {
        const Color c{px[i * 3], px[i * 3 + 1], px[i * 3 + 2]};
        if (labels[i] == inner && dts[i] >= p40)
            deep.push_back(c);
        if (labels[i] == outer)
            outPx.push_back(c);
    }
    res.fill = deep.size() > 5 ? hex(medianColorF(deep)) : hex(ci);
    res.stroke = hex(medianColorF(outPx));
    // ширина обводки — по толщине самой обводки
    Gray ring(w, h);
    for (size_t i = 0; i < where.size(); ++i)
        ring.px[where[i]] = labels[i] == outer;
    const Floats dr = distanceL2(ring, 3);
    std::vector<float> vals;
    for (size_t i = 0; i < ring.px.size(); ++i)
        if (ring.px[i])
            vals.push_back(dr.v[i]);
    res.strokeW = vals.empty() ? 1.0 : pyRound(std::max(1.0, double(2.2f * percentileF(vals, 90))), 1);
    if (const auto fix = thinStroke(orig, m, ci, co, res.strokeW)) {
        res.stroke = fix->first;
        res.strokeW = fix->second;
    }
    return res;
}
}

Style style(const Rgb &orig, const Rgb &clean, const Gray &mask, bool dropSame, Rng &rng) {
    Style res = styleImpl(orig, clean, mask, dropSame, rng);
    if (res.stroke.isEmpty()) {
        // обводку не нашли — проверим край надписи: может, это буквы в обводке другого цвета
        const Gray m = binarize(mask);
        if (sumOf(m) >= 80) {
            const Floats dt = distanceL2(m, 3);
            std::vector<float> px, dts;
            std::vector<const uint8_t *> cpx;
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    if (m.at(x, y)) {
                        const uint8_t *p = orig.at(x, y);
                        px.insert(px.end(), {float(p[0]), float(p[1]), float(p[2])});
                        dts.push_back(dt.at(x, y));
                        cpx.push_back(clean.at(x, y));
                    }
            if (const auto fix = edgeOutline(px, dts, medianColor(cpx), rng))
                res = *fix;
        }
    }
    return res;
}

std::optional<Style> thinOutline(const Rgb &orig, const Rgb &clean, const Gray &raw, const Gray &filled) {
    Q_UNUSED(clean)
    const Gray r = binarize(raw), f = binarize(filled);
    if (sumOf(r) < 150)
        return std::nullopt;
    const Floats dt = distanceL2(f, 3);
    std::vector<float> dv;
    for (size_t i = 0; i < f.px.size(); ++i)
        if (f.px[i])
            dv.push_back(dt.v[i]);
    if (percentileF(dv, 95) >= 6.0f)
        return std::nullopt;   // буквы толстые
    Gray holes(r.w, r.h);
    long hs = 0;
    for (size_t i = 0; i < holes.px.size(); ++i)
        hs += (holes.px[i] = f.px[i] && !r.px[i]);
    if (hs < 0.06 * double(sumOf(f)))
        return std::nullopt;
    const Comps c = comps(r, 8);
    std::vector<int> big;
    for (int k = 1; k < c.n; ++k)
        if (c.st[size_t(k)].area >= 20)
            big.push_back(k);
    if (big.size() < 3)
        return std::nullopt;
    const Gray near = dilate(holes, rect(3, 3));
    std::set<int> touched;
    for (size_t i = 0; i < near.px.size(); ++i)
        if (near.px[i])
            touched.insert(c.lab[i]);
    long with = 0;
    for (int k : big)
        with += touched.count(k);
    if (with < 0.7 * big.size())
        return std::nullopt;   // просветы только в части букв — обычный текст
    std::vector<float> lv;
    std::vector<Color> px;
    for (int y = 0; y < f.h; ++y)
        for (int x = 0; x < f.w; ++x)
            if (f.at(x, y)) {
                const uint8_t *p = orig.at(x, y);
                const Color c3{float(p[0]), float(p[1]), float(p[2])};
                px.push_back(c3);
                lv.push_back((c3[0] + c3[1] + c3[2]) / 3.0f);
            }
    const float lo = percentileF(lv, 20), hi = percentileF(lv, 80);
    std::vector<Color> darkP, lightP;
    for (size_t i = 0; i < px.size(); ++i) {
        if (lv[i] <= lo)
            darkP.push_back(px[i]);
        if (lv[i] >= hi)
            lightP.push_back(px[i]);
    }
    const Color dark = medianColorF(darkP), light = medianColorF(lightP);
    if (norm1(sub(light, dark)) < 55)
        return std::nullopt;   // контур и середина почти одного цвета
    return Style{hex(light), hex(dark), 1.0};
}

// ---------------------------------------------------------------- переход цвета

std::optional<Gradient> gradient(const Rgb &orig, const Gray &mask, double angle, double strokeW) {
    const Gray m = binarize(mask);
    if (sumOf(m) < 400)
        return std::nullopt;
    const int w = m.w;
    const Floats dt = distanceL2(m, 3);
    const double lim = std::max(1.5, strokeW + 1.0);
    std::vector<int> xs, ys;
    std::vector<Color> px;
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < w; ++x)
            if (dt.at(x, y) >= lim) {
                xs.push_back(x);
                ys.push_back(y);
                const uint8_t *p = orig.at(x, y);
                px.push_back({float(p[0]), float(p[1]), float(p[2])});
            }
    if (xs.size() < 300)
        return std::nullopt;
    const double a = angle * M_PI / 180.0;
    std::vector<double> u(xs.size()), v(xs.size());
    for (size_t i = 0; i < xs.size(); ++i) {
        u[i] = xs[i] * std::cos(a) - ys[i] * std::sin(a);
        v[i] = xs[i] * std::sin(a) + ys[i] * std::cos(a);
    }
    auto norm = [](const std::vector<double> &t, double *ext) {
        const double lo = percentile(t, 2), hi = percentile(t, 98);
        std::vector<double> o(t.size());
        for (size_t i = 0; i < t.size(); ++i)
            o[i] = (t[i] - lo) / std::max(1e-6, hi - lo);
        *ext = hi - lo;
        return o;
    };
    double uext = 0, vext = 0;
    const std::vector<double> un = norm(u, &uext);
    std::vector<double> vn = norm(v, &vext);
    bool vn32 = false;    // в numpy vn тогда — массив float32: сравнения с числами Python идут во float32
    if (std::abs(angle) < 3) {
        // несколько строк: в оригинале переход идёт в каждой строке заново
        const QList<Line> lines = splitLines(m);
        if (lines.size() >= 2) {
            vn.assign(ys.size(), -1.0);
            vn32 = true;
            std::vector<double> hs;
            for (const Line &l : lines) {
                bool any = false;
                for (size_t i = 0; i < ys.size(); ++i)
                    if (ys[i] >= l.y0 && ys[i] < l.y1)
                        any = true;
                if (any && l.y1 - l.y0 >= 4) {
                    for (size_t i = 0; i < ys.size(); ++i)
                        if (ys[i] >= l.y0 && ys[i] < l.y1)
                            vn[i] = double(float(double(ys[i] - l.y0) / double(l.y1 - l.y0)));   // float64 → записано в float32
                    hs.push_back(l.y1 - l.y0);
                }
            }
            vext = hs.empty() ? 0.0 : medianD(hs);
        }
    }
    struct Band { Color c; double spread; };
    auto bands = [&](const std::vector<double> &t, int k, bool f32) -> std::optional<std::vector<Band>> {
        std::vector<Band> out;
        for (int i = 0; i < k; ++i) {
            double lo = double(i) / k, hi = double(i + 1) / k + (i == k - 1 ? 1e-6 : 0);
            if (f32) {
                lo = double(float(lo));
                hi = double(float(hi));
            }
            std::vector<Color> sel;
            for (size_t j = 0; j < t.size(); ++j)
                if (t[j] >= lo && t[j] < hi)
                    sel.push_back(px[j]);
            if (sel.size() < 25)
                return std::nullopt;
            const Color c = medianColorF(sel);
            std::vector<float> d;
            for (const Color &s : sel)
                d.push_back(normRow(sub(s, c)));
            out.push_back({c, double(medianF(d))});
        }
        return out;
    };
    struct Res { double span; std::array<Color, 3> stops; };
    auto measure = [&](const std::vector<double> &t, double ext, bool f32) -> std::optional<Res> {
        if (ext < 14)
            return std::nullopt;
        long ok = 0;
        std::vector<double> tt(t.size());
        for (size_t i = 0; i < t.size(); ++i) {
            const bool in = t[i] >= 0 && t[i] <= 1;
            ok += in;
            tt[i] = in ? t[i] : -9.0;
        }
        if (ok < 300)
            return std::nullopt;
        const auto b3 = bands(tt, 3, f32), b5 = bands(tt, 5, f32);
        if (!b3 || !b5)
            return std::nullopt;
        double span = 0;
        for (int i = 0; i < 3; ++i)
            for (int j = i + 1; j < 3; ++j)
                span = std::max(span, double(norm1(sub((*b3)[size_t(i)].c, (*b3)[size_t(j)].c))));
        double spread = 0;
        for (const Band &b : *b3)
            spread += b.spread;
        spread /= 3;
        std::array<double, 4> steps;
        double path = 0, maxStep = 0;
        for (int i = 0; i < 4; ++i) {
            steps[size_t(i)] = norm1(sub((*b5)[size_t(i + 1)].c, (*b5)[size_t(i)].c));
            path += steps[size_t(i)];
            maxStep = std::max(maxStep, steps[size_t(i)]);
        }
        if (span < 48 || span < 1.6 * spread || path < 1 || maxStep > 0.78 * path)
            return std::nullopt;
        Color lo{}, hi{};
        for (int k = 0; k < 3; ++k) {
            lo[size_t(k)] = std::clamp((*b5)[0].c[size_t(k)] - 0.5f * ((*b5)[1].c[size_t(k)] - (*b5)[0].c[size_t(k)]), 0.0f, 255.0f);
            hi[size_t(k)] = std::clamp((*b5)[4].c[size_t(k)] + 0.5f * ((*b5)[4].c[size_t(k)] - (*b5)[3].c[size_t(k)]), 0.0f, 255.0f);
        }
        return Res{span, {lo, (*b3)[1].c, hi}};
    };
    QString bestName;
    std::optional<Res> best;
    for (int pass = 0; pass < 2; ++pass) {
        const QString name = pass == 0 ? QStringLiteral("v") : QStringLiteral("h");
        const auto r = pass == 0 ? measure(vn, vext, vn32) : measure(un, uext, false);
        if (r && (!best || r->span > best->span * 1.15)) {
            best = r;
            bestName = name;
        }
    }
    if (!best)
        return std::nullopt;
    Gradient res{bestName, {hex(best->stops[0]), hex(best->stops[1]), hex(best->stops[2])}, std::nullopt};
    // кромка букв: у настоящей обводки она одного цвета сверху и снизу
    std::vector<int> rx, ry;
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < w; ++x)
            if (m.at(x, y) && dt.at(x, y) >= 1.0f && dt.at(x, y) <= 3.0f) {
                rx.push_back(x);
                ry.push_back(y);
            }
    if (ry.size() >= 80) {
        std::vector<double> pos;
        const QList<Line> mlines = bestName == QLatin1String("v") && std::abs(angle) < 3 ? splitLines(m) : QList<Line>{};
        if (mlines.size() >= 2) {
            pos.assign(ry.size(), 0.5);
            for (const Line &l : mlines) {
                bool any = false;
                for (size_t i = 0; i < ry.size(); ++i)
                    any = any || (ry[i] >= l.y0 && ry[i] < l.y1);
                if (any && l.y1 - l.y0 >= 4)
                    for (size_t i = 0; i < ry.size(); ++i)
                        if (ry[i] >= l.y0 && ry[i] < l.y1)
                            pos[i] = double(float(double(ry[i] - l.y0) / double(l.y1 - l.y0)));
            }
        } else {
            const std::vector<double> &src = bestName == QLatin1String("v") ? v : u;
            const double lo = percentile(src, 2), hi = percentile(src, 98);
            pos.resize(ry.size());
            for (size_t i = 0; i < ry.size(); ++i) {
                const double raw = bestName == QLatin1String("v") ? rx[i] * std::sin(a) + ry[i] * std::cos(a) : rx[i] * std::cos(a) - ry[i] * std::sin(a);
                pos[i] = (raw - lo) / std::max(1e-6, hi - lo);
            }
        }
        std::vector<const uint8_t *> a1, a2;
        const bool p32 = mlines.size() >= 2;       // pos во float32 — и сравнение тоже
        const double t1 = p32 ? double(0.33f) : 0.33, t2 = p32 ? double(0.67f) : 0.67;
        for (size_t i = 0; i < ry.size(); ++i) {
            if (pos[i] < t1)
                a1.push_back(orig.at(rx[i], ry[i]));
            if (pos[i] > t2)
                a2.push_back(orig.at(rx[i], ry[i]));
        }
        if (a1.size() >= 25 && a2.size() >= 25)
            res.ringVaries = double(norm1(sub(medianColor(a1), medianColor(a2)))) > 0.5 * best->span;
    }
    return res;
}

std::optional<double> strokeRatio(const Rgb &orig, const Rgb &clean) {
    const Gray m = textMaskFromClean(orig, clean);
    if (sumOf(m) < 150)
        return std::nullopt;
    const Comps c = comps(m, 8);
    std::vector<double> hs;
    for (int i = 1; i < c.n; ++i)
        if (c.st[size_t(i)].area >= 12)
            hs.push_back(c.st[size_t(i)].height);
    if (hs.empty())
        return std::nullopt;
    const double hmax = *std::max_element(hs.cbegin(), hs.cend());
    std::vector<double> tall;
    for (double h : hs)
        if (h >= 0.5 * hmax)
            tall.push_back(h);
    const double cap = medianD(tall);
    if (cap < 8)
        return std::nullopt;
    const Floats dt = distanceL2(m, 5);
    // cv2.dilate по float-картинке 3 × 3 (наибольшее в окне)
    const int w = m.w, h = m.h;
    std::vector<float> ridge;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!m.at(x, y))
                continue;
            float mx = -FLT_MAX;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int sx = x + dx, sy = y + dy;
                    if (sx >= 0 && sy >= 0 && sx < w && sy < h)
                        mx = std::max(mx, dt.at(sx, sy));
                }
            const float v = dt.at(x, y);
            if (v >= mx - 1e-6f && v >= 1.0f)     // dilate(dt) − 1e-6 — во float32
                ridge.push_back(v);
        }
    if (ridge.size() < 20)
        return std::nullopt;
    // np.mean float32 (попарное сложение numpy), затем · 2.0 / cap — тоже во float32
    const float mean = pairwiseSum(ridge.data(), ridge.size()) / float(ridge.size());
    return double(mean * 2.0f / float(cap));
}

}
