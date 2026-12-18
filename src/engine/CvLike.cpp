#include "CvLike.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <numeric>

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
        std::vector<int> x0(size_t(next), INT_MAX), y0(size_t(next), INT_MAX), x1(size_t(next), -1), y1(size_t(next), -1);
        std::vector<int> area(size_t(next), 0);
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
    std::vector<float> t(size_t(TW) * (H + 2 * B), FLT_MAX);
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
    std::vector<int> pre(size_t(W + 1) * H);
    for (int y = 0; y < H; ++y) {
        int *p = &pre[size_t(y) * (W + 1)];
        p[0] = 0;
        for (int x = 0; x < W; ++x)
            p[x + 1] = p[x] + (m.at(x, y) ? 1 : 0);
    }
    Gray out(W, H, dilating ? 0 : 1);
    std::vector<uint8_t> row(size_t(W));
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

// dst(x, y) = max (или min) по точкам окна src(x + j − ax, y + i − ay); за краем — не считается (как в OpenCV)
Gray morph(const Gray &m, const Kernel &k, bool dilating) {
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
    std::vector<uint8_t> free(size_t(W) * H, 1), seen(size_t(W) * H, 0);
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
