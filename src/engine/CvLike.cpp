#include "CvLike.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <numeric>
#include <queue>

using namespace CvLike;

bool Gray::any() const { return std::any_of(px.cbegin(), px.cend(), [](uint8_t v) { return v != 0; }); }
size_t Gray::count() const { return size_t(std::count_if(px.cbegin(), px.cend(), [](uint8_t v) { return v != 0; })); }

Gray Gray::crop(int x, int y, int cw, int ch) const {
    Gray out(cw, ch);
    for (int j = 0; j < ch; ++j)
        for (int i = 0; i < cw; ++i) {
            const int sx = x + i, sy = y + j;
            out.at(i, j) = sx >= 0 && sy >= 0 && sx < w && sy < h ? at(sx, sy) : 0;
        }
    return out;
}

// ---------------------------------------------------------------- связные области

int CvLike::connectedComponents(const Gray &m, int connectivity, std::vector<int> &labels, std::vector<Stat> *stats) {
    const int W = m.w, H = m.h;
    labels.assign(size_t(W) * H, 0);
    std::vector<int> parent{0};
    auto find = [&](int a) {
        while (parent[size_t(a)] != a) {
            parent[size_t(a)] = parent[size_t(parent[size_t(a)])];
            a = parent[size_t(a)];
        }
        return a;
    };
    auto unite = [&](int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b)
            parent[size_t(std::max(a, b))] = std::min(a, b);   // корень — меньший номер (раньше встреченный)
    };
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (!m.at(x, y))
                continue;
            int lab = 0;
            auto take = [&](int nx, int ny) {
                if (nx < 0 || ny < 0 || nx >= W)
                    return;
                const int l = labels[size_t(ny) * W + nx];
                if (!l)
                    return;
                if (!lab)
                    lab = l;
                else
                    unite(lab, l);
            };
            take(x - 1, y);
            take(x, y - 1);
            if (connectivity == 8) {
                take(x - 1, y - 1);
                take(x + 1, y - 1);
            }
            if (!lab) {
                lab = int(parent.size());
                parent.push_back(lab);
            }
            labels[size_t(y) * W + x] = lab;
        }
    // окончательные номера. 4 соседа — по порядку первой точки области при обходе строк; 8 соседей — по первому
    // квадрату 2 × 2 (ряды квадратов сверху вниз, в ряду слева направо): так нумерует OpenCV (обход блоками)
    std::vector<int> final(parent.size(), 0);
    int next = 1;
    auto assign = [&](size_t i) {
        const int r = find(labels[i]);
        if (!final[size_t(r)])
            final[size_t(r)] = next++;
    };
    if (connectivity == 8) {
        for (int by = 0; by < H; by += 2)
            for (int bx = 0; bx < W; bx += 2)
                for (int y = by; y < std::min(H, by + 2); ++y)
                    for (int x = bx; x < std::min(W, bx + 2); ++x)
                        if (labels[size_t(y) * W + x])
                            assign(size_t(y) * W + x);
    } else {
        for (size_t i = 0; i < labels.size(); ++i)
            if (labels[i])
                assign(i);
    }
    for (int &l : labels)
        if (l)
            l = final[size_t(find(l))];
    if (stats) {
        stats->assign(size_t(next), Stat{});
        std::vector<int> x0(static_cast<size_t>(next), INT_MAX), y0(static_cast<size_t>(next), INT_MAX), x1(static_cast<size_t>(next), -1), y1(static_cast<size_t>(next), -1);
        std::vector<int> area(static_cast<size_t>(next), 0);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const int l = labels[size_t(y) * W + x];
                ++area[size_t(l)];
                x0[size_t(l)] = std::min(x0[size_t(l)], x);
                y0[size_t(l)] = std::min(y0[size_t(l)], y);
                x1[size_t(l)] = std::max(x1[size_t(l)], x);
                y1[size_t(l)] = std::max(y1[size_t(l)], y);
            }
        for (int l = 0; l < next; ++l)
            if (area[size_t(l)])
                (*stats)[size_t(l)] = {x0[size_t(l)], y0[size_t(l)], x1[size_t(l)] - x0[size_t(l)] + 1, y1[size_t(l)] - y0[size_t(l)] + 1, area[size_t(l)]};
    }
    return next;
}

// ---------------------------------------------------------------- расстояние до края (как в OpenCV 4, distance.cpp)
// Считается в float (так в OpenCV 4: значения вроде 3,6936002 и «бесконечность» FLT_MAX у маски без нулей).

#include <cfloat>

Floats CvLike::distanceL2(const Gray &m, int maskSize) {
    const int W = m.w, H = m.h;
    const int B = maskSize == 5 ? 2 : 1;            // рамка вокруг (BORDER)
    const int TW = W + 2 * B;
    std::vector<float> t(static_cast<size_t>(TW) * (H + 2 * B), FLT_MAX);
    auto T = [&](int x, int y) -> float & { return t[size_t(y + B) * TW + x + B]; };
    Floats out{W, H, std::vector<float>(size_t(W) * H)};
    if (maskSize != 5) {
        const float hv = 0.955f, dg = 1.3693f;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                if (!m.at(x, y)) {
                    T(x, y) = 0;
                    continue;
                }
                float t0 = T(x - 1, y - 1) + dg, v;
                v = T(x, y - 1) + hv; if (t0 > v) t0 = v;
                v = T(x + 1, y - 1) + dg; if (t0 > v) t0 = v;
                v = T(x - 1, y) + hv; if (t0 > v) t0 = v;
                T(x, y) = t0;
            }
        for (int y = H - 1; y >= 0; --y)
            for (int x = W - 1; x >= 0; --x) {
                float t0 = T(x, y);
                if (t0 > hv) {
                    float v = T(x + 1, y + 1) + dg; if (t0 > v) t0 = v;
                    v = T(x, y + 1) + hv; if (t0 > v) t0 = v;
                    v = T(x - 1, y + 1) + dg; if (t0 > v) t0 = v;
                    v = T(x + 1, y) + hv; if (t0 > v) t0 = v;
                    T(x, y) = t0;
                }
                out.v[size_t(y) * W + x] = t0;
            }
    } else {
        const float hv = 1.f, dg = 1.4f, lg = 2.1969f;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                if (!m.at(x, y)) {
                    T(x, y) = 0;
                    continue;
                }
                float t0 = T(x - 1, y - 2) + lg, v;
                v = T(x + 1, y - 2) + lg; if (t0 > v) t0 = v;
                v = T(x - 2, y - 1) + lg; if (t0 > v) t0 = v;
                v = T(x - 1, y - 1) + dg; if (t0 > v) t0 = v;
                v = T(x, y - 1) + hv; if (t0 > v) t0 = v;
                v = T(x + 1, y - 1) + dg; if (t0 > v) t0 = v;
                v = T(x + 2, y - 1) + lg; if (t0 > v) t0 = v;
                v = T(x - 1, y) + hv; if (t0 > v) t0 = v;
                T(x, y) = t0;
            }
        for (int y = H - 1; y >= 0; --y)
            for (int x = W - 1; x >= 0; --x) {
                float t0 = T(x, y);
                if (t0 > hv) {
                    float v = T(x + 1, y + 2) + lg; if (t0 > v) t0 = v;
                    v = T(x - 1, y + 2) + lg; if (t0 > v) t0 = v;
                    v = T(x + 2, y + 1) + lg; if (t0 > v) t0 = v;
                    v = T(x + 1, y + 1) + dg; if (t0 > v) t0 = v;
                    v = T(x, y + 1) + hv; if (t0 > v) t0 = v;
                    v = T(x - 1, y + 1) + dg; if (t0 > v) t0 = v;
                    v = T(x - 2, y + 1) + lg; if (t0 > v) t0 = v;
                    v = T(x + 1, y) + hv; if (t0 > v) t0 = v;
                    T(x, y) = t0;
                }
                out.v[size_t(y) * W + x] = t0;
            }
    }
    return out;
}

// ---------------------------------------------------------------- расширение и сжатие

Kernel CvLike::rect(int w, int h) { return {w, h, std::vector<uint8_t>(size_t(w) * h, 1), w / 2, h / 2}; }

Kernel CvLike::ellipse(int w, int h) {
    Kernel k{w, h, std::vector<uint8_t>(size_t(w) * h, 0), w / 2, h / 2};
    const int r = h / 2, c = w / 2;
    const double inv = r ? 1.0 / (double(r) * r) : 0.0;
    for (int i = 0; i < h; ++i) {
        const int dy = i - r;
        int j1 = 0, j2 = 0;
        if (std::abs(dy) <= r) {
            const int dx = int(std::lrint(c * std::sqrt((r * r - dy * dy) * inv)));
            j1 = std::max(c - dx, 0);
            j2 = std::min(c + dx + 1, w);
        }
        for (int j = j1; j < j2; ++j)
            k.on[size_t(i) * w + j] = 1;
    }
    return k;
}

namespace {
// Быстрый путь для масок из 0 и 1: окно — набор строк-отрезков; для каждого отрезка один раз считаем по строкам
// «есть ли в отрезке единица» (расширение) или «все ли единицы» (сжатие) через накопленные суммы,
// потом объединяем строки окна. Точки за краем картинки не считаются, как в OpenCV.
Gray morphBinary(const Gray &m, const Kernel &k, bool dilating) {
    const int W = m.w, H = m.h;
    struct Span { int dy, l, r; };            // смещение строки и отрезок по x (включительно)
    std::vector<Span> spans;
    for (int i = 0; i < k.h; ++i) {
        int l = INT_MAX, r = INT_MIN;
        for (int j = 0; j < k.w; ++j)
            if (k.on[size_t(i) * k.w + j]) {
                l = std::min(l, j - k.ax);
                r = std::max(r, j - k.ax);
            }
        if (r >= l) {
            // в строке окна единицы идут сплошным отрезком (прямоугольник, эллипс) — иначе медленный путь
            for (int j = l; j <= r; ++j)
                if (!k.on[size_t(i) * k.w + j + k.ax])
                    return Gray();
            spans.push_back({i - k.ay, l, r});
        }
    }
    // накопленные суммы единиц по строкам
    std::vector<int> pre(static_cast<size_t>(W + 1) * H);
    for (int y = 0; y < H; ++y) {
        int *p = &pre[size_t(y) * (W + 1)];
        p[0] = 0;
        for (int x = 0; x < W; ++x)
            p[x + 1] = p[x] + (m.at(x, y) ? 1 : 0);
    }
    Gray out(W, H, dilating ? 0 : 1);
    std::vector<uint8_t> row(static_cast<size_t>(W));
    for (const Span &sp : spans) {
        for (int y = 0; y < H; ++y) {
            const int sy = y + sp.dy;
            uint8_t *o = &out.px[size_t(y) * W];
            if (sy < 0 || sy >= H)
                continue;                      // строка окна за краем — не считается
            const int *p = &pre[size_t(sy) * (W + 1)];
            for (int x = 0; x < W; ++x) {
                const int a = std::max(0, x + sp.l), b = std::min(W - 1, x + sp.r);
                if (a > b)
                    continue;
                const int ones = p[b + 1] - p[a];
                if (dilating) {
                    if (ones > 0)
                        o[x] = 1;
                } else if (ones < b - a + 1) {
                    o[x] = 0;
                }
            }
        }
    }
    return out;
}
bool binary(const Gray &m) { return std::all_of(m.px.cbegin(), m.px.cend(), [](uint8_t v) { return v <= 1; }); }

// Окно-прямоугольник: наибольшее (наименьшее) по прямоугольнику = по строкам окна от наибольшего по отрезку строки.
// Сначала по строкам, потом по столбцам — тот же результат, что и по всему окну, но 2·(w + h) сравнений вместо w·h.
// Точки за краем картинки не считаются (как в OpenCV); якорь внутри окна, так что сама точка всегда в окне.
template <bool Dilating>
Gray morphRect(const Gray &m, const Kernel &k) {
    const int W = m.w, H = m.h;
    const int l = -k.ax, r = k.w - 1 - k.ax, t = -k.ay, b = k.h - 1 - k.ay;
    auto pick = [](uint8_t a, uint8_t c) { return Dilating ? std::max(a, c) : std::min(a, c); };
    Gray row(W, H), out(W, H);
    // по строке: сама точка (якорь в окне) и сдвиги на k для каждого k окна — каждый сдвиг одним проходом по строке
    // (такой цикл компилятор считает сразу по многим точкам); за краем точек нет — сдвиг там просто не участвует
    for (int y = 0; y < H; ++y) {
        const uint8_t *s = &m.px[size_t(y) * W];
        uint8_t *d = &row.px[size_t(y) * W];
        std::copy_n(s, W, d);
        for (int k = l; k <= r; ++k) {
            if (k == 0)
                continue;
            const int x0 = std::max(0, -k), x1 = std::min(W, W - k);
            const uint8_t *sk = s + k;
            for (int x = x0; x < x1; ++x)
                d[x] = pick(d[x], sk[x]);
        }
    }
    for (int y = 0; y < H; ++y) {
        const int a = std::max(0, y + t), e = std::min(H - 1, y + b);
        uint8_t *d = &out.px[size_t(y) * W];
        std::copy_n(&row.px[size_t(a) * W], W, d);
        for (int i = a + 1; i <= e; ++i) {
            const uint8_t *s = &row.px[size_t(i) * W];
            for (int x = 0; x < W; ++x)
                d[x] = pick(d[x], s[x]);
        }
    }
    return out;
}

// dst(x, y) = max (или min) по точкам окна src(x + j − ax, y + i − ay); за краем — не считается (как в OpenCV)
Gray morph(const Gray &m, const Kernel &k, bool dilating) {
    if (m.empty())
        return Gray(m.w, m.h);
    if (std::all_of(k.on.cbegin(), k.on.cend(), [](uint8_t v) { return v != 0; }))
        return dilating ? morphRect<true>(m, k) : morphRect<false>(m, k);
    if (binary(m)) {
        Gray fast = morphBinary(m, k, dilating);
        if (!fast.empty() || m.empty())
            return fast;
    }
    Gray out(m.w, m.h);
    std::vector<std::pair<int, int>> offs;
    for (int i = 0; i < k.h; ++i)
        for (int j = 0; j < k.w; ++j)
            if (k.on[size_t(i) * k.w + j])
                offs.emplace_back(j - k.ax, i - k.ay);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            int v = dilating ? 0 : 255;
            bool seen = false;
            for (const auto &[dx, dy] : offs) {
                const int sx = x + dx, sy = y + dy;
                if (sx < 0 || sy < 0 || sx >= m.w || sy >= m.h)
                    continue;
                const int s = m.at(sx, sy);
                v = dilating ? std::max(v, s) : std::min(v, s);
                seen = true;
                if (dilating ? v == 255 : v == 0)
                    break;
            }
            out.at(x, y) = uint8_t(seen ? v : (dilating ? 0 : 255));
        }
    return out;
}
}

Gray CvLike::dilate(const Gray &m, const Kernel &k) { return morph(m, k, true); }
Gray CvLike::erode(const Gray &m, const Kernel &k) { return morph(m, k, false); }
Gray CvLike::open(const Gray &m, const Kernel &k) { return dilate(erode(m, k), k); }
Gray CvLike::close(const Gray &m, const Kernel &k) { return erode(dilate(m, k), k); }

// ---------------------------------------------------------------- окружённое

Gray CvLike::enclosed(const Gray &m) {
    // как clean._enclosed: рамка в одну точку вокруг, заливка снаружи по свободным точкам (4 соседа)
    const int W = m.w + 2, H = m.h + 2;
    std::vector<uint8_t> free(static_cast<size_t>(W) * H, 1), seen(static_cast<size_t>(W) * H, 0);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            free[size_t(y + 1) * W + x + 1] = m.at(x, y) == 0;
    std::vector<int> stack{0};
    seen[0] = 1;
    while (!stack.empty()) {
        const int p = stack.back();
        stack.pop_back();
        const int x = p % W, y = p / W;
        const int nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
        for (const auto &n : nb) {
            if (n[0] < 0 || n[1] < 0 || n[0] >= W || n[1] >= H)
                continue;
            const int q = n[1] * W + n[0];
            if (!seen[size_t(q)] && free[size_t(q)]) {
                seen[size_t(q)] = 1;
                stack.push_back(q);
            }
        }
    }
    Gray out(m.w, m.h);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            const size_t q = size_t(y + 1) * W + x + 1;
            out.at(x, y) = free[q] && !seen[q];
        }
    return out;
}

// ---------------------------------------------------------------- картинка

Rgb Rgb::from(const QImage &img) {
    const QImage c = img.convertToFormat(QImage::Format_RGB888);
    Rgb r{c.width(), c.height(), std::vector<uint8_t>(size_t(c.width()) * c.height() * 3)};
    for (int y = 0; y < c.height(); ++y)
        std::copy_n(c.constScanLine(y), size_t(c.width()) * 3, &r.px[size_t(y) * c.width() * 3]);
    return r;
}

QImage Rgb::toImage() const {
    QImage img(w, h, QImage::Format_RGB888);
    for (int y = 0; y < h; ++y)
        std::copy_n(&px[size_t(y) * w * 3], size_t(w) * 3, img.scanLine(y));
    return img;
}

// ---------------------------------------------------------------- порог Оцу (thresh.cpp, getThreshVal_Otsu_8u)

int CvLike::otsu(const Gray &g) {
    int hist[256] = {0};
    for (uint8_t v : g.px)
        ++hist[v];
    const double scale = 1.0 / (double(g.w) * g.h);
    double mu = 0;
    for (int i = 0; i < 256; ++i)
        mu += i * double(hist[i]);
    mu *= scale;
    double mu1 = 0, q1 = 0, maxSigma = 0, maxVal = 0;
    for (int i = 0; i < 256; ++i) {
        const double p = hist[i] * scale;
        mu1 *= q1;
        q1 += p;
        const double q2 = 1. - q1;
        if (std::min(q1, q2) < FLT_EPSILON || std::max(q1, q2) > 1. - FLT_EPSILON)
            continue;
        mu1 = (mu1 + i * p) / q1;
        const double mu2 = (mu - q1 * mu1) / q2;
        const double sigma = q1 * q2 * (mu1 - mu2) * (mu1 - mu2);
        if (sigma > maxSigma) {
            maxSigma = sigma;
            maxVal = i;
        }
    }
    return int(maxVal);
}

// ---------------------------------------------------------------- уменьшение (resize.cpp)

namespace {
struct Alpha { int di, si; float alpha; };
std::vector<Alpha> areaTab(int ssize, int dsize, double scale) {
    std::vector<Alpha> tab;
    for (int dx = 0; dx < dsize; ++dx) {
        const double fsx1 = dx * scale, fsx2 = fsx1 + scale;
        const double cellWidth = std::min(scale, ssize - fsx1);
        int sx1 = int(std::ceil(fsx1)), sx2 = int(std::floor(fsx2));
        sx2 = std::min(sx2, ssize - 1);
        sx1 = std::min(sx1, sx2);
        if (sx1 - fsx1 > 1e-3)
            tab.push_back({dx, sx1 - 1, float((sx1 - fsx1) / cellWidth)});
        for (int sx = sx1; sx < sx2; ++sx)
            tab.push_back({dx, sx, float(1.0 / cellWidth)});
        if (fsx2 - sx2 > 1e-3)
            tab.push_back({dx, sx2, float(std::min(std::min(fsx2 - sx2, 1.), cellWidth) / cellWidth)});
    }
    return tab;
}
inline uint8_t satU8(float v) { return uint8_t(std::clamp<long>(std::lrintf(v), 0, 255)); }
}

Gray CvLike::resizeArea(const Gray &m, int dw, int dh) {
    const double sx = double(m.w) / dw, sy = double(m.h) / dh;
    const int isx = int(std::lrint(sx)), isy = int(std::lrint(sy));
    Gray out(dw, dh);
    if (std::abs(sx - isx) < DBL_EPSILON && std::abs(sy - isy) < DBL_EPSILON) {
        // целый шаг: среднее по квадрату (resizeAreaFast)
        const float scale = 1.f / float(isx * isy);
        for (int y = 0; y < dh; ++y)
            for (int x = 0; x < dw; ++x) {
                int sum = 0;
                for (int j = 0; j < isy; ++j)
                    for (int i = 0; i < isx; ++i)
                        sum += m.at(x * isx + i, y * isy + j);
                out.at(x, y) = satU8(float(sum) * scale);
            }
        return out;
    }
    const std::vector<Alpha> xt = areaTab(m.w, dw, sx), yt = areaTab(m.h, dh, sy);
    std::vector<float> buf(static_cast<size_t>(dw)), sum(static_cast<size_t>(dw), 0.f);
    int prev = yt.empty() ? 0 : yt.front().di;
    for (const Alpha &ya : yt) {
        std::fill(buf.begin(), buf.end(), 0.f);
        for (const Alpha &xa : xt)
            buf[size_t(xa.di)] += float(m.at(xa.si, ya.si)) * xa.alpha;
        if (ya.di != prev) {
            for (int x = 0; x < dw; ++x) {
                out.at(x, prev) = satU8(sum[size_t(x)]);
                sum[size_t(x)] = ya.alpha * buf[size_t(x)];
            }
            prev = ya.di;
        } else {
            for (int x = 0; x < dw; ++x)
                sum[size_t(x)] += ya.alpha * buf[size_t(x)];
        }
    }
    for (int x = 0; x < dw; ++x)
        out.at(x, prev) = satU8(sum[size_t(x)]);
    return out;
}

Gray CvLike::resizeNearest(const Gray &m, int dw, int dh) {
    const double fx = double(m.w) / dw, fy = double(m.h) / dh;
    Gray out(dw, dh);
    for (int y = 0; y < dh; ++y) {
        const int syy = std::min(int(std::floor(y * fy)), m.h - 1);
        for (int x = 0; x < dw; ++x)
            out.at(x, y) = m.at(std::min(int(std::floor(x * fx)), m.w - 1), syy);
    }
    return out;
}

// ---------------------------------------------------------------- поворот (imgwarp.cpp)

void CvLike::rotationMatrix(double cx, double cy, double angleDeg, double scale, double m[6]) {
    // центр в OpenCV — Point2f
    const double fx = double(float(cx)), fy = double(float(cy));
    const double a = angleDeg * M_PI / 180;
    const double alpha = std::cos(a) * scale, beta = std::sin(a) * scale;
    m[0] = alpha;
    m[1] = beta;
    m[2] = (1 - alpha) * fx - beta * fy;
    m[3] = -beta;
    m[4] = alpha;
    m[5] = beta * fx + (1 - alpha) * fy;
}

Gray CvLike::warpAffineNearest(const Gray &src, const double Min[6], int dw, int dh) {
    // обратное преобразование (warpAffine без WARP_INVERSE_MAP)
    double M[6] = {Min[0], Min[1], Min[2], Min[3], Min[4], Min[5]};
    double D = M[0] * M[4] - M[1] * M[3];
    D = D != 0 ? 1. / D : 0;
    const double A11 = M[4] * D, A22 = M[0] * D;
    M[0] = A11;
    M[1] *= -D;
    M[3] *= -D;
    M[4] = A22;
    const double b1 = -M[0] * M[2] - M[1] * M[5], b2 = -M[3] * M[2] - M[4] * M[5];
    M[2] = b1;
    M[5] = b2;
    constexpr int AB_BITS = 10, AB_SCALE = 1 << AB_BITS, round_delta = AB_SCALE / 2;
    auto sat = [](double v) { return int(std::lrint(v)); };
    std::vector<int> adelta(static_cast<size_t>(dw)), bdelta(static_cast<size_t>(dw));
    for (int x = 0; x < dw; ++x) {
        adelta[size_t(x)] = sat(M[0] * x * AB_SCALE);
        bdelta[size_t(x)] = sat(M[3] * x * AB_SCALE);
    }
    Gray out(dw, dh);
    for (int y = 0; y < dh; ++y) {
        const int X0 = sat((M[1] * y + M[2]) * AB_SCALE) + round_delta;
        const int Y0 = sat((M[4] * y + M[5]) * AB_SCALE) + round_delta;
        for (int x = 0; x < dw; ++x) {
            const int X = (X0 + adelta[size_t(x)]) >> AB_BITS, Y = (Y0 + bdelta[size_t(x)]) >> AB_BITS;
            out.at(x, y) = X >= 0 && Y >= 0 && X < src.w && Y < src.h ? src.at(X, Y) : 0;
        }
    }
    return out;
}

// ---------------------------------------------------------------- k-средних (kmeans.cpp)

namespace {
inline float normL2Sqr(const float *a, const float *b, int n) {
    float d = 0.f;
    for (int j = 0; j < n; ++j) {
        const float t = a[j] - b[j];
        d += t * t;
    }
    return d;
}
void centersPP(const std::vector<float> &data, int dims, int N, int K, Rng &rng, int trials, std::vector<float> &out) {
    std::vector<int> centers(static_cast<size_t>(K));
    std::vector<float> buf(static_cast<size_t>(N) * 3);
    float *dist = buf.data(), *tdist = dist + N, *tdist2 = tdist + N;
    double sum0 = 0;
    centers[0] = int(rng.next() % unsigned(N));
    for (int i = 0; i < N; ++i) {
        dist[i] = normL2Sqr(&data[size_t(i) * dims], &data[size_t(centers[0]) * dims], dims);
        sum0 += dist[i];
    }
    for (int k = 1; k < K; ++k) {
        double bestSum = DBL_MAX;
        int bestCenter = -1;
        for (int j = 0; j < trials; ++j) {
            double p = rng.uniform01() * sum0;
            int ci = 0;
            for (; ci < N - 1; ++ci) {
                p -= dist[ci];
                if (p <= 0)
                    break;
            }
            for (int i = 0; i < N; ++i)
                tdist2[i] = std::min(normL2Sqr(&data[size_t(i) * dims], &data[size_t(ci) * dims], dims), dist[i]);
            double s = 0;
            for (int i = 0; i < N; ++i)
                s += tdist2[i];
            if (s < bestSum) {
                bestSum = s;
                bestCenter = ci;
                std::swap(tdist, tdist2);
            }
        }
        centers[size_t(k)] = bestCenter < 0 ? 0 : bestCenter;
        sum0 = bestSum;
        std::swap(dist, tdist);
    }
    out.assign(size_t(K) * dims, 0.f);
    for (int k = 0; k < K; ++k)
        for (int j = 0; j < dims; ++j)
            out[size_t(k) * dims + j] = data[size_t(centers[size_t(k)]) * dims + j];
}
}

double CvLike::kmeans(const std::vector<float> &data, int dims, int K, int maxCount, double eps, int attempts, Rng &rng,
                      std::vector<int> &bestLabels, std::vector<float> &bestCenters) {
    const int N = int(data.size()) / dims;
    attempts = std::max(attempts, 1);
    eps = std::max(eps, 0.) * std::max(eps, 0.);
    maxCount = std::min(std::max(maxCount, 2), 100);
    std::vector<int> labels(static_cast<size_t>(N), 0), counters(static_cast<size_t>(K));
    std::vector<double> dists(static_cast<size_t>(N));
    std::vector<float> centers(static_cast<size_t>(K) * dims), old(static_cast<size_t>(K) * dims), temp(static_cast<size_t>(dims));
    double best = DBL_MAX;
    bestLabels.assign(size_t(N), 0);
    bestCenters.assign(size_t(K) * dims, 0.f);
    for (int a = 0; a < attempts; ++a) {
        double compactness = 0;
        for (int iter = 0;;) {
            double maxShift = iter == 0 ? DBL_MAX : 0.0;
            std::swap(centers, old);
            if (iter == 0) {
                centersPP(data, dims, N, K, rng, 3, centers);
            } else {
                std::fill(centers.begin(), centers.end(), 0.f);
                std::fill(counters.begin(), counters.end(), 0);
                for (int i = 0; i < N; ++i) {
                    const int k = labels[size_t(i)];
                    for (int j = 0; j < dims; ++j)
                        centers[size_t(k) * dims + j] += data[size_t(i) * dims + j];
                    ++counters[size_t(k)];
                }
                for (int k = 0; k < K; ++k) {
                    if (counters[size_t(k)] != 0)
                        continue;
                    // пустая группа: самая дальняя точка самой большой группы — в неё
                    int maxK = 0;
                    for (int k1 = 1; k1 < K; ++k1)
                        if (counters[size_t(maxK)] < counters[size_t(k1)])
                            maxK = k1;
                    double maxDist = 0;
                    int far = -1;
                    const float scale = 1.f / counters[size_t(maxK)];
                    for (int j = 0; j < dims; ++j)
                        temp[size_t(j)] = centers[size_t(maxK) * dims + j] * scale;
                    for (int i = 0; i < N; ++i) {
                        if (labels[size_t(i)] != maxK)
                            continue;
                        const double d = normL2Sqr(&data[size_t(i) * dims], temp.data(), dims);
                        if (maxDist <= d) {
                            maxDist = d;
                            far = i;
                        }
                    }
                    --counters[size_t(maxK)];
                    ++counters[size_t(k)];
                    labels[size_t(far)] = k;
                    for (int j = 0; j < dims; ++j) {
                        centers[size_t(maxK) * dims + j] -= data[size_t(far) * dims + j];
                        centers[size_t(k) * dims + j] += data[size_t(far) * dims + j];
                    }
                }
                for (int k = 0; k < K; ++k) {
                    const float scale = 1.f / counters[size_t(k)];
                    for (int j = 0; j < dims; ++j)
                        centers[size_t(k) * dims + j] *= scale;
                    if (iter > 0) {
                        double d = 0;
                        for (int j = 0; j < dims; ++j) {
                            const double t = double(centers[size_t(k) * dims + j]) - double(old[size_t(k) * dims + j]);
                            d += t * t;
                        }
                        maxShift = std::max(maxShift, d);
                    }
                }
            }
            const bool last = ++iter == std::max(maxCount, 2) || maxShift <= eps;
            if (last) {
                // метки не меняем (чтобы не было пустых групп), только расстояния
                compactness = 0;
                for (int i = 0; i < N; ++i) {
                    dists[size_t(i)] = normL2Sqr(&data[size_t(i) * dims], &centers[size_t(labels[size_t(i)]) * dims], dims);
                    compactness += dists[size_t(i)];
                }
                break;
            }
            for (int i = 0; i < N; ++i) {
                int kb = 0;
                double md = DBL_MAX;
                for (int k = 0; k < K; ++k) {
                    const double d = normL2Sqr(&data[size_t(i) * dims], &centers[size_t(k) * dims], dims);
                    if (md > d) {
                        md = d;
                        kb = k;
                    }
                }
                dists[size_t(i)] = md;
                labels[size_t(i)] = kb;
            }
        }
        if (compactness < best) {
            best = compactness;
            bestCenters = centers;
            bestLabels = labels;
        }
    }
    return best;
}

// ---------------------------------------------------------------- cv2.inpaint, метод Telea
namespace {
enum : uint8_t { kKnown = 0, kBand = 1, kInside = 2, kChange = 3 };

// Матрица с рамкой в одну точку, как у OpenCV (строки и столбцы — с 0, рамка — первая и последняя)
template <typename T> struct Mat2 {
    int rows = 0, cols = 0;
    std::vector<T> v;
    Mat2(int r, int c, T init) : rows(r), cols(c), v(size_t(r) * c, init) {}
    T &operator()(int i, int j) { return v[size_t(i) * cols + j]; }
    T operator()(int i, int j) const { return v[size_t(i) * cols + j]; }
};

// Очередь как CvPriorityQueueFloat в OpenCV 4: наименьшее время, при равенстве — что положили раньше
struct TQueue {
    struct Item {
        float t;
        int order, i, j;
        bool operator>(const Item &o) const { return t > o.t || (!(t < o.t) && order > o.order); }
    };
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> q;
    int next = 0;
    void add(const Mat2<uint8_t> &f) {
        for (int i = 0; i < f.rows; ++i)
            for (int j = 0; j < f.cols; ++j)
                if (f(i, j) != 0)
                    push(i, j, 0);
    }
    void push(int i, int j, float t) { q.push({t == 0.0f ? 0.0f : t, next++, i, j}); }
    bool pop(int &i, int &j) {
        if (q.empty())
            return false;
        i = q.top().i;
        j = q.top().j;
        q.pop();
        return true;
    }
};

float fmSolve(int i1, int j1, int i2, int j2, const Mat2<uint8_t> &f, const Mat2<float> &t) {
    double sol;
    const double a11 = t(i1, j1), a22 = t(i2, j2), m12 = std::min(a11, a22);
    if (f(i1, j1) != kInside) {
        if (f(i2, j2) != kInside) {
            if (std::fabs(a11 - a22) >= 1.0)
                sol = 1 + m12;
            else
                sol = (a11 + a22 + std::sqrt(2 - (a11 - a22) * (a11 - a22))) * 0.5;
        } else {
            sol = 1 + a11;
        }
    } else if (f(i2, j2) != kInside) {
        sol = 1 + a22;
    } else {
        sol = 1 + m12;
    }
    return float(sol);
}

float fmDist(int i, int j, const Mat2<uint8_t> &f, const Mat2<float> &t) {
    return std::min(std::min(fmSolve(i - 1, j, i, j - 1, f, t), fmSolve(i + 1, j, i, j - 1, f, t)),
                    std::min(fmSolve(i - 1, j, i, j + 1, f, t), fmSolve(i + 1, j, i, j + 1, f, t)));
}

const int kDi[4] = {-1, 0, 1, 0}, kDj[4] = {0, -1, 0, 1};

// icvCalcFMM: расстояние до края маски снаружи (negate — со знаком минус)
void calcFmm(Mat2<uint8_t> &f, Mat2<float> &t, TQueue &heap, bool negate) {
    int ii = 0, jj = 0;
    while (heap.pop(ii, jj)) {
        f(ii, jj) = negate ? kChange : kKnown;
        for (int q = 0; q < 4; ++q) {
            const int i = ii + kDi[q], j = jj + kDj[q];
            if (i <= 0 || j <= 0 || i > f.rows || j > f.cols)
                continue;
            if (f(i, j) == kInside) {
                const float dist = fmDist(i, j, f, t);
                t(i, j) = dist;
                f(i, j) = kBand;
                heap.push(i, j, dist);
            }
        }
    }
    if (negate)
        for (int i = 0; i < f.rows; ++i)
            for (int j = 0; j < f.cols; ++j)
                if (f(i, j) == kChange) {
                    f(i, j) = kKnown;
                    t(i, j) = -t(i, j);
                }
}

// Расширить на крест 3×3 (или квадрат size×size) — как cvDilate с рамкой нулей
Mat2<uint8_t> dilateM(const Mat2<uint8_t> &m, int r, bool cross) {
    Mat2<uint8_t> o(m.rows, m.cols, 0);
    for (int i = 0; i < m.rows; ++i)
        for (int j = 0; j < m.cols; ++j) {
            uint8_t v = 0;
            for (int di = -r; di <= r; ++di)
                for (int dj = -r; dj <= r; ++dj) {
                    if (cross && di != 0 && dj != 0)
                        continue;
                    const int y = i + di, x = j + dj;
                    if (y >= 0 && x >= 0 && y < m.rows && x < m.cols)
                        v = std::max(v, m(y, x));
                }
            o(i, j) = v;
        }
    return o;
}
}

Rgb CvLike::inpaintTelea(const Rgb &src, const Gray &inMask, double radius) {
    Rgb out = src;
    const int H = src.h, W = src.w;
    int range = int(std::lround(radius));
    range = std::max(range, 1);
    range = std::min(range, 100);
    const int R = H + 2, C = W + 2;
    Mat2<uint8_t> mask(R, C, 0), f(R, C, kKnown);
    Mat2<float> t(R, C, 1.0e6f);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (inMask.at(x, y))
                mask(y + 1, x + 1) = kInside;
    Mat2<uint8_t> band = dilateM(mask, 1, true);
    for (size_t k = 0; k < band.v.size(); ++k)
        band.v[k] = uint8_t(std::max(0, int(band.v[k]) - int(mask.v[k])));
    for (int i = 0; i < R; ++i)
        band(i, 0) = band(i, C - 1) = 0;
    for (int j = 0; j < C; ++j)
        band(0, j) = band(R - 1, j) = 0;
    TQueue heap;
    heap.add(band);
    for (size_t k = 0; k < f.v.size(); ++k) {
        if (band.v[k])
            f.v[k] = kBand, t.v[k] = 0;
        if (mask.v[k])
            f.v[k] = kInside;
    }
    // снаружи маски, в пределах range, — расстояние со знаком минус (по нему «уровень» соседей)
    Mat2<uint8_t> outer = dilateM(mask, range, false);
    for (size_t k = 0; k < outer.v.size(); ++k)
        outer.v[k] = uint8_t(std::max(0, int(outer.v[k]) - int(mask.v[k])));
    TQueue outQ;
    outQ.add(band);
    for (size_t k = 0; k < outer.v.size(); ++k)
        outer.v[k] = uint8_t(std::max(0, int(outer.v[k]) - int(band.v[k])));
    for (int i = 0; i < R; ++i)
        outer(i, 0) = outer(i, C - 1) = 0;
    for (int j = 0; j < C; ++j)
        outer(0, j) = outer(R - 1, j) = 0;
    calcFmm(outer, t, outQ, true);

    auto px = [&](int y, int x, int c) -> float { return float(out.px[(size_t(y) * W + x) * 3 + c]); };
    int ii = 0, jj = 0;
    while (heap.pop(ii, jj)) {
        f(ii, jj) = kKnown;
        for (int q = 0; q < 4; ++q) {
            const int i = ii + kDi[q], j = jj + kDj[q];
            if (i <= 0 || j <= 0 || i > R - 1 || j > C - 1)
                continue;
            if (f(i, j) != kInside)
                continue;
            const float dist = fmDist(i, j, f, t);
            t(i, j) = dist;
            for (int color = 0; color <= 2; ++color) {
                float gTx, gTy;
                float Ia = 0, Jx = 0, Jy = 0, s = 1.0e-20f;
                if (f(i, j + 1) != kInside)
                    gTx = f(i, j - 1) != kInside ? float(t(i, j + 1) - t(i, j - 1)) * 0.5f : float(t(i, j + 1) - t(i, j));
                else
                    gTx = f(i, j - 1) != kInside ? float(t(i, j) - t(i, j - 1)) : 0.0f;
                if (f(i + 1, j) != kInside)
                    gTy = f(i - 1, j) != kInside ? float(t(i + 1, j) - t(i - 1, j)) * 0.5f : float(t(i + 1, j) - t(i, j));
                else
                    gTy = f(i - 1, j) != kInside ? float(t(i, j) - t(i - 1, j)) : 0.0f;
                for (int k = i - range; k <= i + range; ++k) {
                    const int km = k - 1 + (k == 1), kp = k - 1 - (k == R - 2);
                    for (int l = j - range; l <= j + range; ++l) {
                        const int lm = l - 1 + (l == 1), lp = l - 1 - (l == C - 2);
                        if (!(k > 0 && l > 0 && k < R - 1 && l < C - 1))
                            continue;
                        if (f(k, l) == kInside || (l - j) * (l - j) + (k - i) * (k - i) > range * range)
                            continue;
                        const float ry = float(i - k), rx = float(j - l);
                        const float len = rx * rx + ry * ry;
                        const float dst = float(1. / (len * std::sqrt(double(len))));
                        const float lev = float(1. / (1 + std::fabs(t(k, l) - t(i, j))));
                        float dir = rx * gTx + ry * gTy;
                        if (std::fabs(dir) <= 0.01)
                            dir = 0.000001f;
                        const float w = std::fabs(dst * lev * dir);
                        float gIx, gIy;
                        if (f(k, l + 1) != kInside)
                            gIx = f(k, l - 1) != kInside ? float(px(km, lp + 1, color) - px(km, lm - 1, color)) * 2.0f
                                                         : float(px(km, lp + 1, color) - px(km, lm, color));
                        else
                            gIx = f(k, l - 1) != kInside ? float(px(km, lp, color) - px(km, lm - 1, color)) : 0.0f;
                        if (f(k + 1, l) != kInside)
                            gIy = f(k - 1, l) != kInside ? float(px(kp + 1, lm, color) - px(km - 1, lm, color)) * 2.0f
                                                         : float(px(kp + 1, lm, color) - px(km, lm, color));
                        else
                            gIy = f(k - 1, l) != kInside ? float(px(kp, lm, color) - px(km - 1, lm, color)) : 0.0f;
                        Ia += w * px(k - 1, l - 1, color);
                        Jx -= w * (gIx * rx);
                        Jy -= w * (gIy * ry);
                        s += w;
                    }
                }
                const float sat = float(Ia / s + (Jx + Jy) / (std::sqrt(Jx * Jx + Jy * Jy) + 1.0e-20f));
                // round_cast<uchar>: saturate_cast<uchar>(sat + 0.5) — в double, к ближнему чётному, потом в 0…255
                const int v = int(std::nearbyint(double(sat) + 0.5));
                out.px[(size_t(i - 1) * W + (j - 1)) * 3 + color] = uint8_t(std::clamp(v, 0, 255));
            }
            f(i, j) = kBand;
            heap.push(i, j, dist);
        }
    }
    return out;
}
