#include "QwenPlan.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace QwenPlan {

namespace {
// round() Питона — к ближнему чётному
inline double pyRound(double v) { return std::nearbyint(v); }

double cost(int w, int h, int full) {
    const int r = res(w, h, full);
    return kRunSec + kSecPerMp * double(r) * r / 1e6;
}

struct Px { int k, w, h; };
struct Pos { int k, x, y; };
struct Laid { int W, H; QList<Pos> pos; };

// Полки слева направо при ширине листа width (clean._shelf_at)
Laid shelfAt(const QList<Px> &items, int width) {
    QList<Px> byH = items;
    std::stable_sort(byH.begin(), byH.end(), [](const Px &a, const Px &b) { return -a.h < -b.h; });
    Laid out{0, 0, {}};
    int x = 0, y = 0, rowH = 0;
    for (const Px &it : byH) {
        if (x && x + it.w > width) {
            x = 0;
            y = y + rowH + kSheetGap;
            rowH = 0;
        }
        out.pos << Pos{it.k, x, y};
        x += it.w + kSheetGap;
        rowH = std::max(rowH, it.h);
    }
    int W = 0;
    for (const Pos &p : out.pos)
        for (const Px &it : items)
            if (it.k == p.k) {
                W = std::max(W, p.x + it.w);
                break;
            }
    out.W = W;
    out.H = y + rowH;
    return out;
}

// Лист наименьший и ближе к квадрату (clean._shelf)
Laid shelf(const QList<Px> &items) {
    QList<int> ws;
    for (const Px &it : items)
        ws << it.w;
    std::stable_sort(ws.begin(), ws.end(), std::greater<int>());
    std::set<int> cands{ws[0]};
    int acc = 0;
    for (int w : ws) {
        acc += w + (acc ? kSheetGap : 0);
        cands.insert(acc);
    }
    long long area = 0;
    for (const Px &it : items)
        area += (long long)(it.w + kSheetGap) * (it.h + kSheetGap);
    cands.insert(std::max(ws[0], int(std::pow(double(area), 0.5))));
    bool have = false;
    bool bTall = false;
    long long bArea = 0;
    double bAsp = 0;
    Laid best;
    for (int width : cands) {
        const Laid l = shelfAt(items, width);
        const double asp = double(std::max(l.W, l.H)) / std::max(1, std::min(l.W, l.H));
        const bool tall = asp > 2.2;          // слишком вытянутые листы Qwen обрабатывает хуже
        const long long a = (long long)l.W * l.H;
        if (!have || std::make_tuple(tall, a, asp) < std::make_tuple(bTall, bArea, bAsp)) {
            have = true;
            bTall = tall;
            bArea = a;
            bAsp = asp;
            best = l;
        }
    }
    return best;
}

double costPx(int W, int H) { return kRunSec + kSecPerMp * double(W) * H / 1e6; }
}

int res(int w, int h, int full) {
    const int r = int(pyRound(std::pow(double(w) * h, 0.5) / 32.0)) * 32;
    return std::max(512, std::min(full, r));
}

std::optional<QList<QRect>> crops(const QList<QRect> &boxes, int W, int H, int full) {
    struct R { int x0, y0, x1, y1; };
    QList<R> rects;
    for (const QRect &b : boxes) {
        const int m = int(std::max(96.0, 0.6 * std::max(b.width(), b.height())));
        rects << R{std::max(0, b.x() - m), std::max(0, b.y() - m), std::min(W, b.x() + b.width() + m), std::min(H, b.y() + b.height() + m)};
    }
    auto c = [&](const R &r) { return cost(r.x1 - r.x0, r.y1 - r.y0, full); };
    for (;;) {
        bool found = false;
        double bestG = 0;
        int ba = 0, bc = 0;
        R bu{};
        for (int a = 0; a < rects.size(); ++a)
            for (int k = a + 1; k < rects.size(); ++k) {
                const R &p = rects[a], &q = rects[k];
                const R u{std::min(p.x0, q.x0), std::min(p.y0, q.y0), std::max(p.x1, q.x1), std::max(p.y1, q.y1)};
                const bool overlap = p.x0 < q.x1 && q.x0 < p.x1 && p.y0 < q.y1 && q.y0 < p.y1;
                const double gain = c(p) + c(q) - c(u);
                if (overlap || gain > 0) {
                    const double g = overlap ? std::numeric_limits<double>::infinity() : gain;
                    if (!found || g > bestG) {
                        found = true;
                        bestG = g;
                        ba = a;
                        bc = k;
                        bu = u;
                    }
                }
            }
        if (!found)
            break;
        rects[ba] = bu;
        rects.removeAt(bc);
    }
    double total = 0;
    for (const R &r : rects)
        total += c(r);
    if (rects.isEmpty() || total >= cost(W, H, full) * 0.9)
        return std::nullopt;
    std::stable_sort(rects.begin(), rects.end(), [](const R &a, const R &b) { return std::make_pair(a.y0, a.x0) < std::make_pair(b.y0, b.x0); });
    QList<QRect> out;
    for (const R &r : rects)
        out << QRect(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
    return out;
}

QList<Sheet> packSheets(const QList<Size> &sizes, int full) {
    QList<Px> scaled;
    for (int k = 0; k < sizes.size(); ++k) {
        const Size &s = sizes[k];
        const double f = s.r / std::max(1.0, std::pow(double(s.w) * s.h, 0.5));
        scaled << Px{k, std::max(1, int(pyRound(s.w * f))), std::max(1, int(pyRound(s.h * f)))};
    }
    QList<Px> bySize = scaled;
    std::stable_sort(bySize.begin(), bySize.end(), [](const Px &a, const Px &b) { return -(a.w * a.h) < -(b.w * b.h); });
    // сначала набиваем листы до размера целой страницы…
    QList<QList<Px>> sheets;
    for (const Px &it : bySize) {
        bool put = false;
        for (QList<Px> &sh : sheets) {
            QList<Px> tryIt = sh;
            tryIt << it;
            const Laid l = shelf(tryIt);
            if ((long long)l.W * l.H <= (long long)full * full) {
                sh << it;
                put = true;
                break;
            }
        }
        if (!put)
            sheets << QList<Px>{it};
    }
    // …потом из невыгодных листов вынимаем самые большие куски — они пойдут отдельно
    QList<QList<Px>> fin;
    for (QList<Px> sh : sheets) {
        std::stable_sort(sh.begin(), sh.end(), [](const Px &a, const Px &b) { return -(a.w * a.h) < -(b.w * b.h); });
        while (sh.size() > 1) {
            const Laid l = shelf(sh);
            double alone = 0;
            for (const Px &t : sh)
                alone += costPx(t.w, t.h);
            if (costPx(l.W, l.H) < alone - 5)
                break;
            fin << QList<Px>{sh.takeFirst()};
        }
        fin << sh;
    }
    QList<Sheet> out;
    for (const QList<Px> &sh : fin) {
        const Laid l = shelf(sh);
        Sheet s{l.W, l.H, std::max(512, std::min(full, int(pyRound(std::pow(double(l.W) * l.H, 0.5) / 32.0)) * 32)), {}};
        for (const Pos &p : l.pos)
            for (const Px &t : sh)
                if (t.k == p.k) {
                    s.items << Item{p.k, p.x, p.y, t.w, t.h};
                    break;
                }
        out << s;
    }
    return out;
}

// ---------------------------------------------------------------- Lanczos как в Pillow (Resample.c)

namespace {
constexpr int kPrec = 32 - 8 - 2;     // PRECISION_BITS

double sincF(double x) {
    if (x == 0.0)
        return 1.0;
    x = x * M_PI;
    return std::sin(x) / x;
}
double lanczos(double x) {
    if (-3.0 <= x && x < 3.0)
        return sincF(x) * sincF(x / 3);
    return 0.0;
}

struct Coeffs {
    int ksize;
    std::vector<int> bounds;     // xmin, xmax на каждую точку выхода
    std::vector<int> k;          // целые коэффициенты (× 2^22)
};

Coeffs precompute(int inSize, int outSize) {
    const double scale = double(inSize) / outSize;
    const double filterscale = std::max(scale, 1.0);
    const double support = 3.0 * filterscale;
    const int ksize = int(std::ceil(support)) * 2 + 1;
    Coeffs c{ksize, std::vector<int>(size_t(outSize) * 2), std::vector<int>(size_t(outSize) * ksize, 0)};
    std::vector<double> pre(size_t(outSize) * ksize, 0.0);
    const double ss = 1.0 / filterscale;
    for (int xx = 0; xx < outSize; ++xx) {
        const double center = 0 + (xx + 0.5) * scale;
        double ww = 0.0;
        int xmin = int(center - support + 0.5);
        if (xmin < 0)
            xmin = 0;
        int xmax = int(center + support + 0.5);
        if (xmax > inSize)
            xmax = inSize;
        xmax -= xmin;
        double *k = &pre[size_t(xx) * ksize];
        for (int x = 0; x < xmax; ++x) {
            const double w = lanczos((x + xmin - center + 0.5) * ss);
            k[x] = w;
            ww += w;
        }
        for (int x = 0; x < xmax; ++x)
            if (ww != 0.0)
                k[x] /= ww;
        for (int x = xmax; x < ksize; ++x)
            k[x] = 0;
        c.bounds[size_t(xx) * 2] = xmin;
        c.bounds[size_t(xx) * 2 + 1] = xmax;
    }
    for (size_t i = 0; i < pre.size(); ++i)
        c.k[i] = pre[i] < 0 ? int(-0.5 + pre[i] * (1 << kPrec)) : int(0.5 + pre[i] * (1 << kPrec));
    return c;
}

inline uint8_t clip8(int64_t v) {
    const int64_t s = v >> kPrec;
    return uint8_t(s < 0 ? 0 : s > 255 ? 255 : s);
}
}

Rgb resizeLanczos(const Rgb &src, int w, int h) {
    if (w == src.w && h == src.h)
        return src;
    Rgb cur = src;
    if (w != src.w) {        // сначала по строкам
        const Coeffs c = precompute(src.w, w);
        Rgb tmp{w, cur.h, std::vector<uint8_t>(size_t(w) * cur.h * 3)};
        for (int y = 0; y < cur.h; ++y)
            for (int xx = 0; xx < w; ++xx) {
                const int xmin = c.bounds[size_t(xx) * 2], xmax = c.bounds[size_t(xx) * 2 + 1];
                const int *k = &c.k[size_t(xx) * c.ksize];
                for (int ch = 0; ch < 3; ++ch) {
                    int64_t ss = 1 << (kPrec - 1);
                    for (int x = 0; x < xmax; ++x)
                        ss += int64_t(cur.at(x + xmin, y)[ch]) * k[x];
                    tmp.at(xx, y)[ch] = clip8(ss);
                }
            }
        cur = std::move(tmp);
    }
    if (h != src.h) {        // потом по столбцам
        const Coeffs c = precompute(src.h, h);
        Rgb tmp{cur.w, h, std::vector<uint8_t>(size_t(cur.w) * h * 3)};
        for (int yy = 0; yy < h; ++yy) {
            const int ymin = c.bounds[size_t(yy) * 2], ymax = c.bounds[size_t(yy) * 2 + 1];
            const int *k = &c.k[size_t(yy) * c.ksize];
            for (int x = 0; x < cur.w; ++x)
                for (int ch = 0; ch < 3; ++ch) {
                    int64_t ss = 1 << (kPrec - 1);
                    for (int y = 0; y < ymax; ++y)
                        ss += int64_t(cur.at(x, y + ymin)[ch]) * k[y];
                    tmp.at(x, yy)[ch] = clip8(ss);
                }
        }
        cur = std::move(tmp);
    }
    return cur;
}

}
