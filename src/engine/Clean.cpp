#include "Clean.h"
#include "Typeset.h"
#include "Analyze.h"
#include "Lama.h"
#include <set>
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <map>

using namespace CvLike;

namespace {
struct Rect4 { int x0, y0, x1, y1; };
Rect4 expand(int x, int y, int w, int h, int pad, int W, int H) {
    return {std::max(0, x - pad), std::max(0, y - pad), std::min(W, x + w + pad), std::min(H, y + h + pad)};
}
// np.median: середина, у чётного числа — среднее двух средних
template <typename T> double median(std::vector<T> v) {
    if (v.empty())
        return 0;
    const size_t n = v.size(), m = n / 2;
    std::nth_element(v.begin(), v.begin() + m, v.end());
    const double hi = double(v[m]);
    if (n % 2)
        return hi;
    const double lo = double(*std::max_element(v.begin(), v.begin() + m));
    return (lo + hi) / 2;
}
float median32(std::vector<float> v) {
    if (v.empty())
        return 0;
    const size_t n = v.size(), m = n / 2;
    std::nth_element(v.begin(), v.begin() + m, v.end());
    const float hi = v[m];
    if (n % 2)
        return hi;
    const float lo = *std::max_element(v.begin(), v.begin() + m);
    return (lo + hi) / 2.0f;                       // np.mean двух float32 — в float32
}
// расстояние цвета в float32, как numpy: sqrt(((a - b) ** 2).sum(axis=-1))
inline float dist3(const uint8_t *p, const float *c) {
    const float d0 = float(p[0]) - c[0], d1 = float(p[1]) - c[1], d2 = float(p[2]) - c[2];
    float s = d0 * d0;
    s = s + d1 * d1;
    s = s + d2 * d2;
    return std::sqrt(s);
}
// Расстояние до рамки r внутри куска (x0, y0, w × h) — как dist_to в clean.cell_mask
Floats distTo(int w, int h, int x0, int y0, const QRect &r) {
    const int ax0 = std::max(0, r.x() - x0), ay0 = std::max(0, r.y() - y0);
    const int ax1 = std::min(w, r.x() + r.width() - x0), ay1 = std::min(h, r.y() + r.height() - y0);
    if (ax1 <= ax0 || ay1 <= ay0) {
        // рамка за пределами куска: расстояние до её ближайшего края — по формуле (float32, как numpy)
        Floats f{w, h, std::vector<float>(size_t(w) * h)};
        for (int y = 0; y < h; ++y) {
            const float yy = float(y);
            const float dy = std::max(std::max(float(r.y() - y0) - yy, yy - float(r.y() + r.height() - y0)), 0.0f);
            for (int x = 0; x < w; ++x) {
                const float xx = float(x);
                const float dx = std::max(std::max(float(r.x() - x0) - xx, xx - float(r.x() + r.width() - x0)), 0.0f);
                f.v[size_t(y) * w + x] = std::sqrt(dx * dx + dy * dy);
            }
        }
        return f;
    }
    Gray m(w, h, 1);
    for (int y = ay0; y < ay1; ++y)
        for (int x = ax0; x < ax1; ++x)
            m.at(x, y) = 0;
    return distanceL2(m, 3);
}
}

Gray Clean::cellMask(int w, int h, int x0, int y0, const QRect &own, const QList<QRect> &others) {
    const Floats mine = distTo(w, h, x0, y0, own);
    Gray cell(w, h, 1);
    for (const QRect &o : others) {
        // далёкие блоки на делёж не влияют
        if (o.x() > x0 + w + 2 * w || o.x() + o.width() < x0 - 2 * w || o.y() > y0 + h + 2 * h || o.y() + o.height() < y0 - 2 * h)
            continue;
        const Floats d = distTo(w, h, x0, y0, o);
        for (size_t i = 0; i < cell.px.size(); ++i)
            cell.px[i] = cell.px[i] && mine.v[i] <= d.v[i];
    }
    return cell;
}

std::optional<Clean::Plan> Clean::plan(const Rgb &page, const Box &b) {
    const int H = page.h, W = page.w;
    const int bw = b.w, bh = b.h;
    const int pad = int(std::max(6.0, 0.14 * std::min(bw, bh)));
    const int reach = b.bubble ? int(std::max(double(pad), 0.5 * std::min(bw, bh))) : pad;
    const Rect4 r = expand(b.x, b.y, bw, bh, reach, W, H);
    const int w = r.x1 - r.x0, h = r.y1 - r.y0;
    if (h < 8 || w < 8)
        return std::nullopt;
    const int ix0 = b.x - r.x0, iy0 = b.y - r.y0;
    // рамка блока внутри куска (как срез numpy: за краем куска — обрезается)
    const int ix1 = std::min(w, ix0 + bw), iy1 = std::min(h, iy0 + bh);
    const int sx0 = std::max(0, ix0), sy0 = std::max(0, iy0);
    if (ix1 <= sx0 || iy1 <= sy0)
        return std::nullopt;
    auto px = [&](int x, int y) { return page.at(r.x0 + x, r.y0 + y); };
    // цвет фона — самый частый цвет внутри рамки блока (по 5 бит на канал)
    std::vector<int> counts(1 << 15, 0);
    for (int y = sy0; y < iy1; ++y)
        for (int x = sx0; x < ix1; ++x) {
            const uint8_t *p = px(x, y);
            ++counts[size_t(((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3))];
        }
    int top = 0, best = -1;
    for (int k = 0; k < (1 << 15); ++k)    // при равенстве — меньший цвет (как np.unique + argmax)
        if (counts[size_t(k)] > best) {
            best = counts[size_t(k)];
            top = k;
        }
    const float center[3] = {float((top >> 10) & 31) * 8 + 4, float((top >> 5) & 31) * 8 + 4, float(top & 31) * 8 + 4};
    std::vector<float> ch[3];
    const int innerN = (ix1 - sx0) * (iy1 - sy0);
    for (int y = sy0; y < iy1; ++y)
        for (int x = sx0; x < ix1; ++x) {
            const uint8_t *p = px(x, y);
            if (dist3(p, center) < 26)
                for (int c = 0; c < 3; ++c)
                    ch[c].push_back(float(p[c]));
        }
    if (double(ch[0].size()) / innerN < 0.4)
        return std::nullopt;
    Plan pl;
    for (int c = 0; c < 3; ++c)
        pl.bg[c] = median32(ch[c]);
    pl.x0 = r.x0;
    pl.y0 = r.y0;
    pl.dist = {w, h, std::vector<float>(size_t(w) * h)};
    Gray near(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float d = dist3(px(x, y), pl.bg);
            pl.dist.v[size_t(y) * w + x] = d;
            near.at(x, y) = d < 26;
        }
    // фон пузыря: связная область цвета фона, которая занимает рамку блока
    std::vector<int> lab;
    connectedComponents(near, 4, lab);
    std::map<int, int> inBox;
    for (int y = sy0; y < iy1; ++y)
        for (int x = sx0; x < ix1; ++x)
            if (const int l = lab[size_t(y) * w + x])
                ++inBox[l];
    if (inBox.empty())
        return std::nullopt;
    int main = 0, cMain = -1;
    for (const auto &[l, c] : inBox)
        if (c >= cMain) {                          // max((count, label)): при равенстве — больший номер
            cMain = c;
            main = l;
        }
    if (cMain < 0.45 * bw * bh)
        return std::nullopt;
    Gray interior(w, h);
    for (size_t i = 0; i < interior.px.size(); ++i)
        interior.px[i] = lab[i] == main;
    pl.enclosed = enclosed(interior);
    if (!b.others.isEmpty()) {                     // чужие блоки текста и их половину пузыря не трогаем
        const Gray cell = cellMask(w, h, r.x0, r.y0, QRect(b.x, b.y, b.w, b.h), b.others);
        for (size_t i = 0; i < pl.enclosed.px.size(); ++i)
            pl.enclosed.px[i] = pl.enclosed.px[i] && cell.px[i];
    }
    Gray fgAll(w, h);
    pl.core = Gray(w, h);
    for (size_t i = 0; i < fgAll.px.size(); ++i) {
        fgAll.px[i] = pl.dist.v[i] > 30;
        pl.core.px[i] = pl.enclosed.px[i] && fgAll.px[i];
    }
    long coreIn = 0;
    for (int y = sy0; y < iy1; ++y)
        for (int x = sx0; x < ix1; ++x)
            coreIn += pl.core.at(x, y);
    const double area = double(coreIn) / innerN;
    if (area < 0.02 || area > 0.45)
        return std::nullopt;
    // в середине блока почти всё «не фоновое» должно быть буквами
    const int my = int(bh * 0.14), mx = int(bw * 0.14);
    auto clip = [](int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); };
    const int cy0 = clip(iy0 + my, 0, h), cy1 = clip(iy0 + bh - my, 0, h), cx0 = clip(ix0 + mx, 0, w), cx1 = clip(ix0 + bw - mx, 0, w);
    double cAll = 0, cIn = 0;
    for (int y = cy0; y < cy1; ++y)
        for (int x = cx0; x < cx1; ++x) {
            cAll += fgAll.at(x, y);
            cIn += pl.core.at(x, y);
        }
    if (cAll > 0 && cIn / cAll < 0.85)
        return std::nullopt;
    if (!b.bubble) {
        // текст без пузыря: заливкой стираем только мелкий текст на ровном фоне
        std::vector<int> l3;
        std::vector<Stat> st;
        const int n3 = connectedComponents(pl.core, 8, l3, &st);
        int biggest = 0;
        for (int i = 1; i < n3; ++i)
            biggest = std::max(biggest, st[size_t(i)].area);
        if (n3 - 1 < 6 || biggest > 0.04 * bw * bh)
            return std::nullopt;
    }
    pl.keepArt = Gray(w, h);
    for (size_t i = 0; i < fgAll.px.size(); ++i)
        pl.keepArt.px[i] = fgAll.px[i] && !pl.enclosed.px[i];
    return pl;
}

bool Clean::fastFill(const Rgb &page, Rgb &out, const Box &b, QRect *ebox) {
    const std::optional<Plan> p = plan(page, b);
    if (!p)
        return false;
    const int w = p->core.w, h = p->core.h;
    // вместе с буквой стираем её размытый край (на сжатых и увеличенных сканах он широкий)
    const Gray near = dilate(p->core, ellipse(13, 13));
    Gray both(w, h);
    for (size_t i = 0; i < both.px.size(); ++i)
        both.px[i] = std::max<uint8_t>(p->core.px[i], (p->dist.v[i] > 8 && near.px[i]) ? 1 : 0);
    Gray fg = dilate(both, rect(3, 3));
    for (size_t i = 0; i < fg.px.size(); ++i)
        if (p->enclosed.px[i] && near.px[i])
            fg.px[i] = 1;
    // ...но контур пузыря и рисунок рядом с буквами не трогаем (вместе с их размытым краем)
    if (p->keepArt.any()) {
        Gray soft(w, h);
        for (size_t i = 0; i < soft.px.size(); ++i)
            soft.px[i] = p->dist.v[i] > 8;
        std::vector<int> l3;
        const int n3 = connectedComponents(soft, 8, l3);
        std::vector<uint8_t> hit(size_t(n3), 0);
        for (size_t i = 0; i < l3.size(); ++i)
            if (p->keepArt.px[i] && l3[i])
                hit[size_t(l3[i])] = 1;
        const Gray own = dilate(p->core, rect(3, 3));
        const Gray nearArt = dilate(p->keepArt, ellipse(5, 5));
        for (size_t i = 0; i < fg.px.size(); ++i) {
            bool guard = hit[size_t(l3[i])] || p->keepArt.px[i];
            guard = guard && !(own.px[i] && !nearArt.px[i]);
            if (guard)
                fg.px[i] = 0;
        }
    }
    uint8_t color[3];
    for (int c = 0; c < 3; ++c)
        color[c] = uint8_t(std::clamp(roundEven(double(p->bg[c])), 0.0, 255.0));
    int cx0 = INT_MAX, cy0 = INT_MAX, cx1 = -1, cy1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (fg.at(x, y)) {
                uint8_t *o = out.at(p->x0 + x, p->y0 + y);
                o[0] = color[0];
                o[1] = color[1];
                o[2] = color[2];
            }
            if (p->core.at(x, y)) {
                cx0 = std::min(cx0, x);
                cy0 = std::min(cy0, y);
                cx1 = std::max(cx1, x);
                cy1 = std::max(cy1, y);
            }
        }
    if (ebox && cx1 >= 0) {
        const int ex0 = std::min(b.x, p->x0 + cx0), ey0 = std::min(b.y, p->y0 + cy0);
        const int ex1 = std::max(b.x + b.w, p->x0 + cx1 + 1), ey1 = std::max(b.y + b.h, p->y0 + cy1 + 1);
        *ebox = QRect(ex0, ey0, ex1 - ex0, ey1 - ey0);
    }
    return true;
}

bool Clean::fastMissed(const Rgb &orig, const Rgb &out, const Box &b) {
    const int H = orig.h, W = orig.w;
    struct Part { int x0, y0, w, h; Gray ch; };
    auto part = [&](int pad) {
        const int x0 = std::max(0, b.x - pad), y0 = std::max(0, b.y - pad);
        const int x1 = std::min(W, b.x + b.w + pad), y1 = std::min(H, b.y + b.h + pad);
        Part p{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0), {}};
        p.ch = Gray(p.w, p.h);
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x) {
                const uint8_t *o = orig.at(x0 + x, y0 + y), *n = out.at(x0 + x, y0 + y);
                int m = 0;
                for (int c = 0; c < 3; ++c)
                    m = std::max(m, std::abs(int(o[c]) - int(n[c])));
                p.ch.at(x, y) = m > 40;
            }
        return p;
    };
    Part p = part(0);
    const size_t cnt = p.ch.count();
    if (cnt < 30)
        return false;
    double ink[3], bg[3];
    for (int c = 0; c < 3; ++c) {
        std::vector<int> vo, vn;
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x)
                if (p.ch.at(x, y)) {
                    vo.push_back(orig.at(p.x0 + x, p.y0 + y)[c]);
                    vn.push_back(out.at(p.x0 + x, p.y0 + y)[c]);
                }
        ink[c] = median(vo);
        bg[c] = median(vn);
    }
    double diff = 0;
    for (int c = 0; c < 3; ++c)
        diff = std::max(diff, std::abs(ink[c] - bg[c]));
    if (diff < 60)
        return false;
    const bool coloured = *std::max_element(ink, ink + 3) - *std::min_element(ink, ink + 3) >= 60;
    if (coloured)                                  // остаток обычно торчит за край рамки
        p = part(int(std::max(4.0, 0.08 * std::min(b.w, b.h))));
    Gray left(p.w, p.h);
    const double lim = coloured ? 60 : 45;
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) {
            const uint8_t *n = out.at(p.x0 + x, p.y0 + y);
            double m = 0;
            for (int c = 0; c < 3; ++c)
                m = std::max(m, std::abs(double(n[c]) - ink[c]));
            left.at(x, y) = m < lim && !p.ch.at(x, y);
        }
    left = open(left, rect(2, 2));
    // рамку правил сам пользователь — значит, в ней точно только текст: проверяем строго
    return double(left.count()) > std::max(25.0, ((coloured || b.trust) ? 0.05 : 0.2) * double(cnt));
}

// ---------------------------------------------------------------- свободное место

QRect Clean::bubbleWindow(const Rgb &cleaned, const QRect &b, int pad) {
    const int W = cleaned.w, H = cleaned.h;
    const Rect4 base = expand(b.x(), b.y(), b.width(), b.height(), pad, W, H);
    const QRect baseR(base.x0, base.y0, base.x1 - base.x0, base.y1 - base.y0);
    const int cx = b.x() + b.width() / 2, cy = b.y() + b.height() / 2;
    bool haveBg = false;
    float bg[3] = {0, 0, 0};
    for (const double mult : {3.0, 6.0, 10.0}) {        // пузырь бывает намного больше самого текста — окно растёт по шагам
        const int big = int(mult * std::max(b.width(), b.height())) + pad;
        const Rect4 r = expand(b.x(), b.y(), b.width(), b.height(), big, W, H);
        const int w = r.x1 - r.x0, h = r.y1 - r.y0;
        const int bx0 = std::max(0, b.x() - r.x0), by0 = std::max(0, b.y() - r.y0);
        const int ix1 = std::min(w, bx0 + b.width()), iy1 = std::min(h, by0 + b.height());
        if (!haveBg) {
            if (ix1 <= bx0 || iy1 <= by0)
                return baseR;
            for (int k = 0; k < 3; ++k) {
                std::vector<float> v;
                v.reserve(size_t(ix1 - bx0) * size_t(iy1 - by0));
                for (int y = by0; y < iy1; ++y)
                    for (int x = bx0; x < ix1; ++x)
                        v.push_back(float(cleaned.at(r.x0 + x, r.y0 + y)[k]));
                bg[k] = median32(std::move(v));
            }
            haveBg = true;
        }
        Gray ok(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint8_t *p = cleaned.at(r.x0 + x, r.y0 + y);
                const float d0 = float(p[0]) - bg[0], d1 = float(p[1]) - bg[1], d2 = float(p[2]) - bg[2];
                float s = d0 * d0;
                s = s + d1 * d1;
                s = s + d2 * d2;
                ok.at(x, y) = s < 1600.0f;               // расстояние цвета < 40, без корня
            }
        for (int y = by0; y < iy1; ++y)                   // сам текст (и его следы) — тоже место пузыря
            for (int x = bx0; x < ix1; ++x)
                ok.at(x, y) = 1;
        ok = close(ok, rect(3, 3));
        std::vector<int> lab;
        connectedComponents(ok, 4, lab);
        const int k = lab[size_t(std::min(h - 1, cy - r.y0)) * w + std::min(w - 1, cx - r.x0)];
        if (k == 0)
            return baseR;
        int rx0 = INT_MAX, ry0 = INT_MAX, rx1 = INT_MIN, ry1 = INT_MIN;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (lab[size_t(y) * w + x] == k) {
                    rx0 = std::min(rx0, x);
                    ry0 = std::min(ry0, y);
                    rx1 = std::max(rx1, x + 1);
                    ry1 = std::max(ry1, y + 1);
                }
        if (double(rx1 - rx0) * double(ry1 - ry0) > 0.45 * W * H)
            return baseR;                                  // это не пузырь, а открытый фон страницы
        // упёрлись в край окна (не в край страницы) — пробуем окно побольше
        if ((rx0 == 0 && r.x0 > 0) || (ry0 == 0 && r.y0 > 0) || (rx1 == w && r.x1 < W) || (ry1 == h && r.y1 < H))
            continue;
        const int m = 8;
        const int X0 = std::min(base.x0, std::max(0, r.x0 + rx0 - m)), Y0 = std::min(base.y0, std::max(0, r.y0 + ry0 - m));
        const int X1 = std::max(base.x1, std::min(W, r.x0 + rx1 + m)), Y1 = std::max(base.y1, std::min(H, r.y0 + ry1 + m));
        return QRect(X0, Y0, X1 - X0, Y1 - Y0);
    }
    return baseR;                                          // пузырь не замкнут
}

std::optional<Gray> Clean::freeMap(const Rgb &crop, double gcx, double gcy, double gw, double gh, const Gray *textMask) {
    const int h = crop.h, w = crop.w;
    const int cx = int(std::nearbyint(gcx)), cy = int(std::nearbyint(gcy));
    if (!(0 <= cx && cx < w && 0 <= cy && cy < h))
        return std::nullopt;
    const int x0 = std::max(0, int(gcx - gw / 2)), x1 = std::min(w, int(gcx + gw / 2) + 1);
    const int y0 = std::max(0, int(gcy - gh / 2)), y1 = std::min(h, int(gcy + gh / 2) + 1);
    if (x1 - x0 < 4 || y1 - y0 < 4)
        return std::nullopt;
    float bg[3];
    for (int k = 0; k < 3; ++k) {
        std::vector<float> v;
        v.reserve(size_t(x1 - x0) * size_t(y1 - y0));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                v.push_back(float(crop.at(x, y)[k]));
        bg[k] = median32(std::move(v));
    }
    Gray ok(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            ok.at(x, y) = dist3(crop.at(x, y), bg) < 40.0f;
    if (textMask && textMask->w == w && textMask->h == h) {
        // там, где стояли буквы, место свободно по определению (слабые следы букв не мешают)
        Gray t(w, h);
        for (size_t i = 0; i < t.px.size(); ++i)
            t.px[i] = textMask->px[i] > 0;
        t = dilate(t, rect(7, 7));
        for (size_t i = 0; i < ok.px.size(); ++i)
            ok.px[i] = std::max(ok.px[i], t.px[i]);
    }
    ok = close(ok, rect(3, 3));
    long in = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            in += ok.at(x, y);
    if (double(in) / double(long(x1 - x0) * (y1 - y0)) < 0.95)
        return std::nullopt;
    std::vector<int> lab;
    const int n = connectedComponents(ok, 4, lab);
    std::vector<long> cnt(size_t(n), 0);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            ++cnt[size_t(lab[size_t(y) * w + x])];
    int best = 0;           // max((число, номер)): больше точек, при равенстве — больший номер
    for (int i = 1; i < n; ++i)
        if (cnt[size_t(i)] > 0 && (best == 0 || cnt[size_t(i)] >= cnt[size_t(best)]))
            best = i;
    if (best == 0)
        return std::nullopt;
    Gray out(w, h);
    for (size_t i = 0; i < out.px.size(); ++i)
        out.px[i] = lab[i] == best;
    return out;
}

namespace {
// clean._runs_at: границы свободного участка строки y, в который попадает столбец x
inline void runAt(const Gray &fr, int y, int x, int &L, int &R) {
    int l = x;
    while (l >= 0 && fr.at(l, y))
        --l;
    int r = x;
    while (r < fr.w && fr.at(r, y))
        ++r;
    L = l + 1;          // x − kl + 1, где kl — расстояние до первой занятой точки слева (включая x)
    R = r - 1;
}
}

std::optional<QRect> Clean::bestRect(const Gray &fr, int px, int py, const QList<QPoint> &avoid) {
    const int h = fr.h, w = fr.w;
    if (!(0 <= px && px < w && 0 <= py && py < h) || !fr.at(px, py))
        return std::nullopt;
    int t = py;
    while (t > 0 && fr.at(px, t - 1))
        --t;
    int bt = py;
    while (bt < h - 1 && fr.at(px, bt + 1))
        ++bt;
    std::vector<int> L(size_t(h), 0), R(size_t(h), 0);
    for (int y = t; y <= bt; ++y)
        runAt(fr, y, px, L[size_t(y)], R[size_t(y)]);
    const int nu = py - t + 1, nd = bt - py + 1;
    std::vector<int> Lu(static_cast<size_t>(nu)), Ru(static_cast<size_t>(nu)), Ld(static_cast<size_t>(nd)), Rd(static_cast<size_t>(nd));
    for (int i = 0; i < nu; ++i) {
        const int y = py - i;
        Lu[size_t(i)] = i ? std::max(Lu[size_t(i - 1)], L[size_t(y)]) : L[size_t(y)];
        Ru[size_t(i)] = i ? std::min(Ru[size_t(i - 1)], R[size_t(y)]) : R[size_t(y)];
    }
    for (int j = 0; j < nd; ++j) {
        const int y = py + j;
        Ld[size_t(j)] = j ? std::max(Ld[size_t(j - 1)], L[size_t(y)]) : L[size_t(y)];
        Rd[size_t(j)] = j ? std::min(Rd[size_t(j - 1)], R[size_t(y)]) : R[size_t(y)];
    }
    double bestA = -DBL_MAX;
    int bi = 0, bj = 0, bL = 0, bR = 0;
    for (int i = 0; i < nu; ++i)
        for (int j = 0; j < nd; ++j) {
            const int LL = std::max(Lu[size_t(i)], Ld[size_t(j)]), RR = std::min(Ru[size_t(i)], Rd[size_t(j)]);
            const int up = py - i, dn = py + j;
            double area = double(RR - LL + 1) * double(dn - up + 1);
            for (const QPoint &q : avoid)
                if (up <= q.y() && q.y() <= dn && LL <= q.x() && q.x() <= RR)
                    area = -1;
            if (area > bestA) {               // argmax — первое наибольшее
                bestA = area;
                bi = i;
                bj = j;
                bL = LL;
                bR = RR;
            }
        }
    if (bestA <= 0)
        return std::nullopt;
    const int y0 = py - bi, y1 = py + bj + 1;
    return QRect(bL, y0, bR + 1 - bL, y1 - y0);
}

std::optional<Clean::Shared> Clean::splitShared(const Gray &free, int x0, int y0, const QRect &own, const QList<QRect> &others) {
    const int H = free.h, W = free.w;
    Gray full(W, H);
    for (size_t i = 0; i < full.px.size(); ++i)
        full.px[i] = free.px[i] > 0;
    const double k = std::max(1.0, std::max(H, W) / 220.0);       // считаем на уменьшенной копии — так быстрее
    const int sw = std::max(8, int(std::nearbyint(W / k))), sh = std::max(8, int(std::nearbyint(H / k)));
    const Gray fr = resizeNearest(full, sw, sh);
    const double kx = double(W) / sw, ky = double(H) / sh;
    auto centre = [&](const QRect &r) {
        return QPoint(int((r.x() + r.width() / 2.0 - x0) / kx), int((r.y() + r.height() / 2.0 - y0) / ky));
    };
    auto inside = [&](const QPoint &p) { return 0 <= p.x() && p.x() < sw && 0 <= p.y() && p.y() < sh && fr.at(p.x(), p.y()); };
    QList<QPoint> pts{centre(own)};
    if (!inside(pts[0]))
        return std::nullopt;
    for (const QRect &o : others)
        if (const QPoint p = centre(o); inside(p))
            pts.append(p);
    if (pts.size() < 2)
        return std::nullopt;
    QList<QRect> rects;
    for (int i = 0; i < pts.size(); ++i) {
        QList<QPoint> avoid;
        for (int j = 0; j < pts.size(); ++j)
            if (j != i)
                avoid.append(pts[j]);
        const auto r = bestRect(fr, pts[i].x(), pts[i].y(), avoid);
        if (!r)
            return std::nullopt;
        rects.append(*r);
    }
    // ядро каждой части: её прямоугольник без того, что попало в чужие прямоугольники
    std::vector<Floats> dist;
    for (int i = 0; i < rects.size(); ++i) {
        Gray m(sw, sh);
        auto fill = [&](const QRect &q, uint8_t v) {
            for (int y = q.y(); y < q.y() + q.height(); ++y)
                for (int x = q.x(); x < q.x() + q.width(); ++x)
                    m.at(x, y) = v;
        };
        fill(rects[i], 1);
        for (int j = 0; j < rects.size(); ++j)
            if (j != i)
                fill(rects[j], 0);
        if (!m.any())
            return std::nullopt;
        for (uint8_t &v : m.px)
            v = !v;
        dist.push_back(distanceL2(m, 5));
    }
    Gray mine = fr;
    for (size_t d = 1; d < dist.size(); ++d)
        for (size_t i = 0; i < mine.px.size(); ++i)
            mine.px[i] = mine.px[i] && dist[0].v[i] <= dist[d].v[i];
    if (!mine.at(pts[0].x(), pts[0].y()))
        return std::nullopt;
    std::vector<int> lab;
    connectedComponents(mine, 4, lab);
    const int l0 = lab[size_t(pts[0].y()) * sw + pts[0].x()];
    for (size_t i = 0; i < mine.px.size(); ++i)
        mine.px[i] = lab[i] == l0;
    Shared res;
    const QRect &r0 = rects[0];
    const double c0x = (r0.x() + r0.x() + r0.width()) / 2.0, c0y = (r0.y() + r0.y() + r0.height()) / 2.0;
    if (mine.at(int(c0x), int(c0y)))
        res.centers.append(QPointF(c0x * kx, c0y * ky));
    if (const auto r1 = bestRect(mine, pts[0].x(), pts[0].y(), {}))
        res.centers.append(QPointF((r1->x() + r1->x() + r1->width()) / 2.0 * kx, (r1->y() + r1->y() + r1->height()) / 2.0 * ky));
    if (res.centers.isEmpty())
        return std::nullopt;
    res.mine = resizeNearest(mine, W, H);
    for (size_t i = 0; i < res.mine.px.size(); ++i)
        res.mine.px[i] = res.mine.px[i] && full.px[i];
    return res;
}

// ---------------------------------------------------------------- тело пузыря

namespace {
// Расстояние до ближайшей точки s (по прямой, в точках); вне картинки точек s нет
std::vector<float> distanceTo(const Gray &s, int pad) {
    Typeset::Mask m;
    m.w = s.w + 2 * pad;
    m.h = s.h + 2 * pad;
    m.bits.assign(size_t(m.w) * m.h, 1);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x)
            if (s.at(x, y))
                m.bits[size_t(y + pad) * m.w + x + pad] = 0;
    const std::vector<float> d = Typeset::edgeDistance(m);   // у точки s — 0, у соседней — 1
    std::vector<float> out(size_t(s.w) * s.h);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x)
            out[size_t(y) * s.w + x] = s.at(x, y) ? 0.0f : d[size_t(y + pad) * m.w + x + pad];
    return out;
}
}

std::optional<Gray> Clean::bubbleBody(const Gray &free, double cx, double cy, double tw, double th, QPoint offset, QSize full) {
    const int W = free.w, H = free.h;
    if (full.isEmpty())
        full = QSize(W, H);
    if (W < 4 || H < 4)
        return std::nullopt;
    Typeset::Mask fm;
    fm.w = W;
    fm.h = H;
    fm.bits.resize(size_t(W) * H);
    for (size_t i = 0; i < fm.bits.size(); ++i)
        fm.bits[i] = free.px[i] ? 1 : 0;
    const std::vector<float> dt = Typeset::edgeDistance(fm);   // до края свободного места
    // самый большой круг, вписанный в место у текста
    const int bx0 = std::clamp(int(cx - tw / 2), 0, W - 1), bx1 = std::clamp(int(cx + tw / 2), 0, W - 1);
    const int by0 = std::clamp(int(cy - th / 2), 0, H - 1), by1 = std::clamp(int(cy + th / 2), 0, H - 1);
    float R = 0;
    for (int y = by0; y <= by1; ++y)
        for (int x = bx0; x <= bx1; ++x)
            R = std::max(R, dt[size_t(y) * W + x]);
    if (R < 6)
        return std::nullopt;
    const float r = 0.5f * R;
    // ядро: куда вписывается круг радиуса r; из ядер — то, где стоит текст (или ближайшее к нему)
    Gray core(W, H);
    for (size_t i = 0; i < core.px.size(); ++i)
        core.px[i] = dt[i] > r;
    std::vector<int> lab;
    connectedComponents(core, 4, lab);
    int pick = 0;
    double best = 1e18;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (const int l = lab[size_t(y) * W + x]) {
                const bool inText = x >= bx0 && x <= bx1 && y >= by0 && y <= by1;
                const double d = (x - cx) * (x - cx) + (y - cy) * (y - cy) - (inText ? 1e12 : 0.0);
                if (d < best) {
                    best = d;
                    pick = l;
                }
            }
    if (!pick)
        return std::nullopt;
    for (size_t i = 0; i < core.px.size(); ++i)
        core.px[i] = lab[i] == pick;
    // расширить ядро обратно на r: всё, что покрывают круги, вписанные в эту часть (тонкое не дотягивается)
    const std::vector<float> back = distanceTo(core, int(std::ceil(r)) + 2);
    Gray body(W, H);
    for (size_t i = 0; i < body.px.size(); ++i)
        body.px[i] = free.px[i] && back[i] <= r;
    // края тела — на место: сглаженная кромка пузыря, неровности контура
    const float k = std::max(2.0f, 0.15f * r);
    const std::vector<float> near = distanceTo(body, int(std::ceil(k)) + 2);
    Gray out(W, H);
    long area = 0;
    for (size_t i = 0; i < out.px.size(); ++i) {
        out.px[i] = free.px[i] && near[i] <= k;
        area += out.px[i];
    }
    // Прилипшая лента: отрезанная тонкая часть — длинная прямая полоса (поле страницы, край неба), которая тянется
    // за край куска. Её продолжение сквозь пузырь — тоже не пузырь: у тела убираются те же столбцы (или строки).
    {
        Gray thin(W, H);
        for (size_t i = 0; i < thin.px.size(); ++i)
            thin.px[i] = free.px[i] && !out.px[i];
        std::vector<int> tl;
        std::vector<Stat> st;
        const int n = connectedComponents(thin, 8, tl, &st);
        const std::vector<float> nearBody = distanceTo(out, 4);
        std::vector<bool> touches(size_t(n), false);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (const int l = tl[size_t(y) * W + x]; l && nearBody[size_t(y) * W + x] <= 2)
                    touches[size_t(l)] = true;
        Gray cut = out;
        for (int l = 1; l < n; ++l) {
            const Stat &c = st[size_t(l)];
            const bool edge = c.left + offset.x() == 0 || c.top + offset.y() == 0 || c.left + c.width + offset.x() == full.width()
                              || c.top + c.height + offset.y() == full.height();
            if (!touches[size_t(l)] || !edge || c.area < 0.6 * c.width * c.height)
                continue;                    // не касается тела, не уходит за край или не сплошная лента
            if (c.height >= 3 * c.width) {
                for (int y = 0; y < H; ++y)
                    for (int x = c.left; x < c.left + c.width; ++x)
                        cut.at(x, y) = 0;
            } else if (c.width >= 3 * c.height) {
                for (int y = c.top; y < c.top + c.height; ++y)
                    for (int x = 0; x < W; ++x)
                        cut.at(x, y) = 0;
            }
        }
        long left = 0;
        for (uint8_t v : cut.px)
            left += v;
        if (left != area && left >= 0.6 * area) {
            // остаётся часть с текстом
            std::vector<int> cl;
            connectedComponents(cut, 4, cl);
            int pk = 0;
            double bd = 1e18;
            for (int y = by0; y <= by1; ++y)
                for (int x = bx0; x <= bx1; ++x)
                    if (const int l = cl[size_t(y) * W + x]) {
                        const double d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
                        if (d < bd) {
                            bd = d;
                            pk = l;
                        }
                    }
            if (pk) {
                area = 0;
                for (size_t i = 0; i < out.px.size(); ++i)
                    area += (out.px[i] = cl[i] == pk);
            }
        }
    }
    if (area < 1.15 * tw * th)
        return std::nullopt;             // тело меньше самого текста — форму не узнали, место остаётся как было
    return out;
}


Gray Clean::sameColor(const Rgb &crop, const Gray &place, const QRectF &text, float tol) {
    const int W = place.w, H = place.h;
    const int x0 = std::clamp(int(text.left()), 0, W - 1), x1 = std::clamp(int(text.right()), 0, W - 1);
    const int y0 = std::clamp(int(text.top()), 0, H - 1), y1 = std::clamp(int(text.bottom()), 0, H - 1);
    float c[3];
    for (int k = 0; k < 3; ++k) {
        std::vector<float> v;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                if (place.at(x, y))
                    v.push_back(float(crop.at(x, y)[k]));
        c[k] = v.empty() ? 255.0f : median32(std::move(v));
    }
    Gray out(W, H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            out.at(x, y) = place.at(x, y) && dist3(crop.at(x, y), c) < tol;
    return close(out, rect(3, 3));      // одиночные точки шума внутри пузыря — не дыры
}

Gray Clean::growWithin(const Gray &body, const Gray &place, float grow) {
    const std::vector<float> d = distanceTo(body, int(std::ceil(grow)) + 2);
    Gray out(body.w, body.h);
    for (size_t i = 0; i < out.px.size(); ++i)
        out.px[i] = place.px[i] && d[i] <= grow;
    return out;
}

// ======================================================================== чистка нейросетью

Gray Clean::lamaHole(const Rgb &orig, const QList<HardBox> &boxes) {
    const int W = orig.w, H = orig.h;
    Gray hole(W, H);
    for (const HardBox &hb : boxes) {
        const QRect &b = hb.r;
        const int reach = int(std::max(8.0, 0.45 * std::max(b.width(), b.height())));
        const Rect4 e = expand(b.x(), b.y(), b.width(), b.height(), reach, W, H);
        const int cw = e.x1 - e.x0, ch = e.y1 - e.y0;
        const Rgb crop = Analyze::crop(orig, e.x0, e.y0, e.x1, e.y1);
        const int ix0 = std::max(0, b.x()), iy0 = std::max(0, b.y());
        const Rgb inner = Analyze::crop(orig, ix0, iy0, std::min(W, b.x() + b.width()), std::min(H, b.y() + b.height()));
        Gray m(cw, ch);
        double uni = 0;
        const bool haveInner = !inner.px.empty();
        const Analyze::Color bgc = haveInner ? Analyze::bgInfo(inner, &uni) : Analyze::Color{};
        if (haveInner && uni > 0.55) {
            // фон вокруг букв ровный: буквы — всё, что заметно отличается от него (и за рамкой тоже)
            const float c[3] = {bgc[0], bgc[1], bgc[2]};
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x)
                    m.at(x, y) = dist3(crop.at(x, y), c) > 60;
        } else if (haveInner) {
            const Gray rough = Analyze::roughTextMask(inner);
            for (int y = 0; y < rough.h; ++y)
                for (int x = 0; x < rough.w; ++x)
                    m.at(ix0 - e.x0 + x, iy0 - e.y0 + y) = rough.at(x, y);
        }
        const int k = int(std::max(3.0, 0.06 * std::min(b.height(), b.width()))) | 1;
        const Gray joined = dilate(m, rect(3, 3));
        std::vector<int> lab;
        std::vector<Stat> st;
        const int n = connectedComponents(joined, 8, lab, &st);
        const int bx0 = b.x() - e.x0, by0 = b.y() - e.y0, bx1 = bx0 + b.width(), by1 = by0 + b.height();
        const int ix = std::max(0, bx0), iy = std::max(0, by0), jx = std::min(cw, bx1), jy = std::min(ch, by1);
        std::set<int> touching;
        for (int y = iy; y < jy; ++y)
            for (int x = ix; x < jx; ++x)
                if (const int l = lab[size_t(y) * cw + x])
                    touching.insert(l);
        std::vector<bool> take(size_t(n), false);
        for (int c = 1; c < n; ++c) {
            if (!touching.count(c))
                continue;                      // не заходит в рамку — чужое (контур пузыря, соседний текст)
            const Stat &s = st[size_t(c)];
            if (s.width > 1.5 * b.width() + 20 && s.height > 1.5 * b.height() + 20)
                continue;                      // больше самой фразы во все стороны — это пузырь или рисунок
            take[size_t(c)] = true;
        }
        Gray keep(cw, ch);
        bool any = false;
        for (size_t i = 0; i < keep.px.size(); ++i)
            if (take[size_t(lab[i])] && lab[i]) {
                keep.px[i] = 1;
                any = true;
            }
        long in = 0, inN = 0;
        for (int y = iy; y < jy; ++y)
            for (int x = ix; x < jx; ++x) {
                in += keep.at(x, y);
                ++inN;
            }
        if (!any || (inN && double(in) / double(inN) > 0.6)) {
            // букв не видно или они занимают почти всю рамку — заливаем рамку
            std::fill(keep.px.begin(), keep.px.end(), 0);
            for (int y = iy; y < jy; ++y)
                for (int x = ix; x < jx; ++x)
                    keep.at(x, y) = 1;
        }
        keep = dilate(keep, rect(k, k));          // с обводкой и краем
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                if (keep.at(x, y))
                    hole.at(e.x0 + x, e.y0 + y) = 1;
    }
    return hole;
}

namespace {
// Прямоугольник (x0, y0, x1, y1) в куске: занулить в маске куска (чужая рамка)
void clearBox(Gray &d, int X0, int Y0, const QRect &o) {
    const int x0 = std::max(0, o.x() - X0), y0 = std::max(0, o.y() - Y0);
    const int x1 = std::min(d.w, std::max(0, o.x() + o.width() - X0)), y1 = std::min(d.h, std::max(0, o.y() + o.height() - Y0));
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            d.at(x, y) = 0;
}
// Разница с допуском > 30, без одиночных точек — что нейросеть стёрла
Gray erased(const Rgb &orig, const Rgb &net, int X0, int Y0, int X1, int Y1) {
    const std::vector<int> td = Analyze::tolerantDiff(Analyze::crop(orig, X0, Y0, X1, Y1), Analyze::crop(net, X0, Y0, X1, Y1));
    Gray d(X1 - X0, Y1 - Y0);
    for (size_t i = 0; i < d.px.size(); ++i)
        d.px[i] = td[i] > 30;
    return open(d, rect(2, 2));
}
inline double maxAbs3d(const uint8_t *a, const double c[3]) {
    double m = 0;
    for (int k = 0; k < 3; ++k)
        m = std::max(m, std::abs(double(a[k]) - c[k]));
    return m;
}
// np.median по каналу набора точек (целые) — float64
double medianOf(std::vector<double> v) { return Analyze::medianD(std::move(v)); }

// Кусок маски страницы: маска m с левым верхним углом (x0, y0)
struct Patch {
    Gray m;
    int x0, y0;
};

// Сердечки, нотки и похожие значки рядом с текстом (clean._icons): маска (кусок страницы) или пусто
std::optional<Patch> icons(const Rgb &orig, const Rgb &net, const QRect &b, int reach) {
    const int W = orig.w, H = orig.h;
    const Rect4 e = expand(b.x(), b.y(), b.width(), b.height(), reach, W, H);
    const int cw = e.x1 - e.x0, ch = e.y1 - e.y0;
    std::vector<int> diff(size_t(cw) * ch);
    Gray d(cw, ch), inb(cw, ch);
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const uint8_t *o = orig.at(e.x0 + x, e.y0 + y), *q = net.at(e.x0 + x, e.y0 + y);
            int m = 0;
            for (int k = 0; k < 3; ++k)
                m = std::max(m, std::abs(int(o[k]) - int(q[k])));
            diff[size_t(y) * cw + x] = m;
            d.at(x, y) = m > 30;
        }
    const int bx = b.x() - e.x0, by = b.y() - e.y0;
    for (int y = std::max(0, by); y < std::min(ch, by + b.height()); ++y)
        for (int x = std::max(0, bx); x < std::min(cw, bx + b.width()); ++x)
            inb.at(x, y) = 1;
    std::vector<double> selDiff;
    for (size_t i = 0; i < d.px.size(); ++i)
        if (d.px[i] && inb.px[i])
            selDiff.push_back(diff[i]);
    if (selDiff.size() < 40)
        return std::nullopt;
    const double p50 = Analyze::percentile(selDiff, 50);
    auto sat = [&](int x, int y) {
        const uint8_t *o = orig.at(e.x0 + x, e.y0 + y);
        return int(std::max({o[0], o[1], o[2]})) - int(std::min({o[0], o[1], o[2]}));
    };
    std::vector<size_t> strong;
    long strongSat = 0;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const size_t i = size_t(y) * cw + x;
            if (d.px[i] && inb.px[i] && diff[i] >= p50) {
                strong.push_back(i);
                strongSat += sat(x, y) >= 60;
            }
        }
    if (double(strongSat) >= 0.3 * double(strong.size())) {
        std::vector<size_t> keep;
        for (size_t i : strong)
            if (sat(int(i % cw), int(i / cw)) >= 60)
                keep.push_back(i);
        strong = keep;
    }
    double ink[3], bg[3];
    for (int k = 0; k < 3; ++k) {
        std::vector<double> a, c;
        for (size_t i : strong)
            a.push_back(orig.at(e.x0 + int(i % cw), e.y0 + int(i / cw))[k]);
        for (size_t i = 0; i < d.px.size(); ++i)
            if (d.px[i] && inb.px[i])
                c.push_back(net.at(e.x0 + int(i % cw), e.y0 + int(i / cw))[k]);
        ink[k] = medianOf(a);           // цвет букв
        bg[k] = medianOf(c);
    }
    if (std::max({std::abs(ink[0] - bg[0]), std::abs(ink[1] - bg[1]), std::abs(ink[2] - bg[2])}) < 60)
        return std::nullopt;
    const Gray near = dilate(d, rect(3, 3));
    const double boxArea = double(b.width()) * b.height();
    Gray res(cw, ch);
    auto compact = [](const Stat &s, int area) {
        return area >= 0.42 * s.width * s.height && 0.45 <= double(s.width) / std::max(1, s.height) && double(s.width) / std::max(1, s.height) <= 2.2;
    };
    // 1) значки цвета букв: пятно толще штриха
    Gray same(cw, ch);
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x)
            same.at(x, y) = maxAbs3d(orig.at(e.x0 + x, e.y0 + y), ink) < 60;
    same = open(same, rect(2, 2));
    std::vector<int> lab;
    std::vector<Stat> st;
    int n = connectedComponents(same, 8, lab, &st);
    const Floats dtm = distanceL2(same, 5);
    struct Comp { int k, area; float t; };
    std::vector<Comp> comps;
    {
        std::vector<float> tmax(size_t(n), 0.0f);
        std::vector<bool> touch(size_t(n), false);
        for (size_t i = 0; i < lab.size(); ++i)
            if (const int l = lab[i]) {
                tmax[size_t(l)] = std::max(tmax[size_t(l)], dtm.v[i]);
                if (near.px[i])
                    touch[size_t(l)] = true;
            }
        for (int k = 1; k < n; ++k)
            if (st[size_t(k)].area >= 12 && touch[size_t(k)])
                comps.push_back({k, st[size_t(k)].area, tmax[size_t(k)]});
    }
    std::vector<float> inkIn;
    for (size_t i = 0; i < same.px.size(); ++i)
        if (inb.px[i] && same.px[i])
            inkIn.push_back(dtm.v[i]);
    if (inkIn.size() >= 40) {
        const double t0 = std::max(1.0, double(Analyze::percentileF(inkIn, 90)));   // полутолщина штриха букв
        const double size = 0.45 * std::min(b.width(), b.height());                // значок меньше половины высоты рамки
        std::vector<bool> mark(size_t(n), false);
        for (const Comp &c : comps) {
            const Stat &s = st[size_t(c.k)];
            const double fill = c.area / double(s.width * s.height);
            const double t = c.t;
            if (c.area < 12 * t0 * t0 || c.area > 0.12 * boxArea || std::max(s.width, s.height) > size
                || !(0.45 <= double(s.width) / std::max(1, s.height) && double(s.width) / std::max(1, s.height) <= 2.2))
                continue;
            if (t >= 3.0 && ((fill >= 0.5 && t >= 1.45 * t0) || (fill >= 0.62 && t >= 1.05 * t0)))
                mark[size_t(c.k)] = true;
        }
        for (size_t i = 0; i < lab.size(); ++i)
            if (lab[i] && mark[size_t(lab[i])])
                res.px[i] = 1;
    }
    // 2) значки другого цвета: яркое цветное пятнышко при тёмных или иначе окрашенных буквах
    Gray other(cw, ch);
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
            const uint8_t *o = orig.at(e.x0 + x, e.y0 + y);
            other.at(x, y) = sat(x, y) >= 70 && maxAbs3d(o, ink) >= 70 && maxAbs3d(o, bg) >= 50;
        }
    other = open(other, rect(2, 2));
    n = connectedComponents(other, 8, lab, &st);
    {
        std::vector<long> hit(size_t(n), 0);
        for (size_t i = 0; i < lab.size(); ++i)
            if (lab[i] && d.px[i])
                ++hit[size_t(lab[i])];
        std::vector<bool> mark(size_t(n), false);
        for (int k = 1; k < n; ++k) {
            const int area = st[size_t(k)].area;
            // нейросеть его действительно стёрла (иначе и трогать нечего)
            if (area >= 20 && area <= 0.12 * boxArea && compact(st[size_t(k)], area) && hit[size_t(k)] >= 0.3 * area)
                mark[size_t(k)] = true;
        }
        for (size_t i = 0; i < lab.size(); ++i)
            if (lab[i] && mark[size_t(lab[i])])
                res.px[i] = 1;
    }
    if (!res.any())
        return std::nullopt;
    return Patch{dilate(res, rect(5, 5)), e.x0, e.y0};   // с запасом на сглаженный край и обводку
}

// Чужая надпись рядом с рамкой (clean._foreign_strokes): маска того, что стирать нельзя (кусок страницы), или пусто
std::optional<Patch> foreignStrokes(const Rgb &orig, const Rgb &net, const QRect &b, const QList<QRect> &all, int join, int reach) {
    const int W = orig.w, H = orig.h;
    const Rect4 e = expand(b.x(), b.y(), b.width(), b.height(), reach, W, H);
    const int cw = e.x1 - e.x0, ch = e.y1 - e.y0;
    Gray d = erased(orig, net, e.x0, e.y0, e.x1, e.y1);
    for (const QRect &o : all)
        if (o != b)
            clearBox(d, e.x0, e.y0, o);
    const int bx0 = b.x() - e.x0, by0 = b.y() - e.y0;
    const int ys0 = std::max(0, by0), ys1 = std::min(ch, by0 + b.height()), xs0 = std::max(0, bx0), xs1 = std::min(cw, bx0 + b.width());
    const Floats dtm = distanceL2(d, 3);
    const double T = std::max(3.5, 0.06 * std::min(b.width(), b.height()));
    const float Tf = float(T);       // float32 против числа Python — во float32
    Gray core(cw, ch);
    bool anyCore = false;
    for (size_t i = 0; i < core.px.size(); ++i)
        if (dtm.v[i] >= Tf)
            core.px[i] = 1, anyCore = true;
    if (!anyCore)
        return std::nullopt;
    const int kk = int(2 * T + 3) | 1;
    Gray grown = dilate(core, rect(kk, kk));
    for (size_t i = 0; i < grown.px.size(); ++i)
        grown.px[i] = grown.px[i] & d.px[i];
    std::vector<int> clab;
    const int nc = connectedComponents(grown, 8, clab);
    std::vector<long> tot(size_t(nc), 0), ins(size_t(nc), 0);
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x)
            if (const int l = clab[size_t(y) * cw + x]) {
                ++tot[size_t(l)];
                if (y >= ys0 && y < ys1 && x >= xs0 && x < xs1)
                    ++ins[size_t(l)];
            }
    Gray fm(cw, ch), mine(cw, ch);
    std::vector<int> cand, far;
    for (int k = 1; k < nc; ++k) {
        if (tot[size_t(k)] >= 60 && ins[size_t(k)] < 0.35 * tot[size_t(k)]) {
            cand.push_back(k);
            if (ins[size_t(k)] <= 0.02 * tot[size_t(k)])
                far.push_back(k);
        } else if (ins[size_t(k)]) {
            for (size_t i = 0; i < clab.size(); ++i)
                if (clab[i] == k)
                    mine.px[i] = 1;
        }
    }
    // буква целиком за рамкой своя, только если стоит вплотную к своим же толстым буквам (звук шире рамки);
    // если между ними зазор или мелкий мусор — это соседняя надпись
    std::vector<int> todo = far;
    while (!todo.empty() && mine.any()) {
        const Gray near = dilate(mine, rect(join, join));
        std::vector<int> hit, rest;
        for (int q : todo) {
            bool h = false;
            for (size_t i = 0; i < clab.size() && !h; ++i)
                h = clab[i] == q && near.px[i];
            (h ? hit : rest).push_back(q);
        }
        if (hit.empty())
            break;
        for (int q : hit)
            for (size_t i = 0; i < clab.size(); ++i)
                if (clab[i] == q)
                    mine.px[i] = 1;
        todo = rest;
    }
    std::vector<bool> isTodo(size_t(nc), false);
    for (int q : todo)
        isTodo[size_t(q)] = true;
    for (size_t i = 0; i < clab.size(); ++i)
        if (clab[i] && isTodo[size_t(clab[i])])
            fm.px[i] = 1;
    std::vector<int> cand2;
    for (int q : cand) {
        bool inFm = false;
        for (size_t i = 0; i < clab.size() && !inFm; ++i)
            inFm = clab[i] == q && fm.px[i];
        if (!inFm)
            cand2.push_back(q);
    }
    if (!cand2.empty()) {
        // чужим считаем только штрих заметно толще своих букв: у крупного звука, который сам вылез за рамку,
        // буквы одной толщины — его надо стирать целиком
        std::vector<bool> isCand(size_t(nc), false);
        for (int q : cand2)
            isCand[size_t(q)] = true;
        std::vector<float> ownT;
        for (int y = ys0; y < ys1; ++y)
            for (int x = xs0; x < xs1; ++x) {
                const size_t i = size_t(y) * cw + x;
                if (d.px[i] && !(clab[i] && isCand[size_t(clab[i])]))
                    ownT.push_back(dtm.v[i]);
            }
        if (ownT.size() >= 30) {
            const double lim = 1.8 * double(Analyze::percentileF(ownT, 95));
            std::vector<float> mx(size_t(nc), 0.0f);
            for (size_t i = 0; i < clab.size(); ++i)
                if (clab[i])
                    mx[size_t(clab[i])] = std::max(mx[size_t(clab[i])], dtm.v[i]);
            for (int q : cand2)
                if (double(mx[size_t(q)]) >= lim)
                    for (size_t i = 0; i < clab.size(); ++i)
                        if (clab[i] == q)
                            fm.px[i] = 1;
        }
    }
    if (!fm.any())
        return std::nullopt;
    // сужающиеся кончики тех же штрихов тоньше порога: доращиваем по стёртому — вне рамки далеко, внутри чуть-чуть
    const int nIn = int(5 * T), nOut = int(8 * T);
    for (int it = 0; it < nOut; ++it) {
        Gray nxt = dilate(fm, rect(3, 3));
        for (size_t i = 0; i < nxt.px.size(); ++i)
            nxt.px[i] = nxt.px[i] & d.px[i];
        if (it >= nIn)
            for (int y = ys0; y < ys1; ++y)
                for (int x = xs0; x < xs1; ++x)
                    nxt.at(x, y) = fm.at(x, y);
        if (nxt.px == fm.px)
            break;
        fm = std::move(nxt);
    }
    return Patch{dilate(fm, rect(5, 5)), e.x0, e.y0};
}
}

QList<QRect> Clean::pasteRegions(const Rgb &orig, const Rgb &net, const QList<HardBox> &boxes, Rgb &out, const QList<QRect> &others) {
    const int W = orig.w, H = orig.h;
    Gray mask(W, H);                       // где берём заливку нейросети целиком
    Gray protect(W, H);                    // чужие надписи и значки: сюда чистка не заходит даже размытым краем
    QList<QRect> eboxes;
    std::vector<Rect4> spots;              // где маска у каждой фразы (для мягкого края)
    QList<QRect> all;
    for (const HardBox &hb : boxes)
        all << hb.r;
    all << others;
    for (const HardBox &hb : boxes) {      // сердечки и другие значки рядом с текстом оставляем как были
        if (auto ic = icons(orig, net, hb.r, int(std::max(12.0, 0.35 * std::max(hb.r.width(), hb.r.height())))))
            for (int y = 0; y < ic->m.h; ++y)
                for (int x = 0; x < ic->m.w; ++x)
                    protect.at(ic->x0 + x, ic->y0 + y) |= ic->m.at(x, y);
    }
    for (int bi = 0; bi < boxes.size(); ++bi) {
        const HardBox &hb = boxes[bi];
        const QRect &b = hb.r;
        // расширяем область только для надписей поверх рисунка; текст в пузыре за рамку не выходит
        int reach = hb.grow ? int(std::max(b.width(), b.height()) * 0.35) : 0;
        if (hb.trust)          // рамку ставил или правил человек: за неё выходим совсем чуть-чуть
            reach = std::min(reach, int(std::max(6.0, 0.12 * std::min(b.width(), b.height()))));
        const Rect4 e = expand(b.x(), b.y(), b.width(), b.height(), reach, W, H);
        const int cw = e.x1 - e.x0, ch = e.y1 - e.y0;
        Gray d = erased(orig, net, e.x0, e.y0, e.x1, e.y1);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                if (protect.at(e.x0 + x, e.y0 + y))
                    d.at(x, y) = 0;
        for (int k = 0; k < all.size(); ++k)       // чужие блоки не захватываем
            if (k != bi)
                clearBox(d, e.x0, e.y0, all[k]);
        const int join = int(std::min(25.0, std::max(7.0, std::min(b.width(), b.height()) * 0.12))) | 1;
        const int bx0 = b.x() - e.x0, by0 = b.y() - e.y0;
        std::optional<Gray> foreign;
        if (hb.grow) {
            QList<QRect> rest;
            for (int k = 0; k < all.size(); ++k)
                if (k != bi)
                    rest << all[k];
            rest.prepend(b);     // своя рамка в списке, но пропускается
            if (auto f = foreignStrokes(orig, net, b, rest, join, std::max({reach, int(0.6 * std::max(b.width(), b.height())), 40}))) {
                Gray fc(cw, ch);
                bool any = false;
                for (int y = 0; y < f->m.h; ++y)
                    for (int x = 0; x < f->m.w; ++x) {
                        const int X = f->x0 + x - e.x0, Y = f->y0 + y - e.y0;
                        if (f->m.at(x, y) && X >= 0 && X < cw && Y >= 0 && Y < ch)
                            fc.at(X, Y) = 1, any = true;
                    }
                if (any) {
                    for (size_t i = 0; i < d.px.size(); ++i)
                        d.px[i] = d.px[i] & !fc.px[i];
                    foreign = std::move(fc);
                }
            }
        }
        const Gray grown = dilate(d, rect(join, join));
        std::vector<int> lab;
        connectedComponents(grown, 8, lab);
        std::set<int> ids;
        for (int y = std::max(0, by0); y < std::min(ch, by0 + b.height()); ++y)
            for (int x = std::max(0, bx0); x < std::min(cw, bx0 + b.width()); ++x)
                if (const int l = lab[size_t(y) * cw + x])
                    ids.insert(l);
        const int pad = int(std::max(10.0, 0.15 * std::min(b.width(), b.height())));
        const Rect4 p = expand(b.x(), b.y(), b.width(), b.height(), pad, W, H);
        int ex0 = b.x(), ey0 = b.y(), ex1 = b.x() + b.width(), ey1 = b.y() + b.height();
        auto grow = [&](int X, int Y) {
            ex0 = std::min(ex0, X);
            ey0 = std::min(ey0, Y);
            ex1 = std::max(ex1, X + 1);
            ey1 = std::max(ey1, Y + 1);
        };
        if (foreign) {
            // только свои буквы (с запасом на размытый край), чужие штрихи остаются как в оригинале
            const Gray fd = dilate(*foreign, rect(3, 3));
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x) {
                    const int X = e.x0 + x, Y = e.y0 + y;
                    const size_t i = size_t(y) * cw + x;
                    const bool own = lab[i] && ids.count(lab[i]) && X >= p.x0 && X < p.x1 && Y >= p.y0 && Y < p.y1 && !fd.px[i];
                    if (own) {
                        mask.at(X, Y) = 1;
                        grow(X, Y);
                    }
                    if (foreign->px[i])
                        protect.at(X, Y) = 1;
                }
            eboxes << QRect(ex0, ey0, ex1 - ex0, ey1 - ey0);
            spots.push_back({ex0, ey0, ex1, ey1});
            continue;
        }
        for (int Y = p.y0; Y < p.y1; ++Y)
            for (int X = p.x0; X < p.x1; ++X)
                mask.at(X, Y) = 1;
        Rect4 spot = p;
        if (!ids.empty() && reach > 0) {
            // Стёртое пятно тянется за рамку. Если большая его часть лежит вне рамки — это не продолжение нашей
            // надписи, а соседняя (крупный звук рядом с мелким текстом): её не трогаем.
            long inside = 0, total = 0;
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x) {
                    const size_t i = size_t(y) * cw + x;
                    if (lab[i] && ids.count(lab[i])) {
                        ++total;
                        if (y >= std::max(0, by0) && y < by0 + b.height() && x >= std::max(0, bx0) && x < bx0 + b.width())
                            ++inside;
                    }
                }
            if (inside >= 0.35 * total && total > 0)
                for (int y = 0; y < ch; ++y)
                    for (int x = 0; x < cw; ++x) {
                        const size_t i = size_t(y) * cw + x;
                        if (lab[i] && ids.count(lab[i])) {
                            mask.at(e.x0 + x, e.y0 + y) = 1;
                            grow(e.x0 + x, e.y0 + y);
                        }
                    }
        }
        eboxes << QRect(ex0, ey0, ex1 - ex0, ey1 - ey0);
        spot = {std::min(spot.x0, ex0), std::min(spot.y0, ey0), std::max(spot.x1, ex1), std::max(spot.y1, ey1)};
        spots.push_back(spot);
    }
    // мягкий край: расширение 9×9 и размытие σ=4 (ядро 33) — только у маски, в рамках с запасом 4+16+16:
    // дальше расширенная маска — нули, и размытие (вместе с отражением у края рамки) даёт там те же нули.
    // Пересекающиеся рамки сливаем, чтобы каждую точку считать один раз
    std::vector<Rect4> zones;
    for (const Rect4 &r : spots)
        if (r.x0 < r.x1 && r.y0 < r.y1)
            zones.push_back(expand(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, 36, W, H));
    for (bool merged = true; merged;) {
        merged = false;
        for (size_t i = 0; i < zones.size() && !merged; ++i)
            for (size_t j = i + 1; j < zones.size() && !merged; ++j) {
                Rect4 &a = zones[i];
                const Rect4 &b = zones[j];
                if (a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1) {
                    a = {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
                    zones.erase(zones.begin() + std::ptrdiff_t(j));
                    merged = true;
                }
            }
    }
    for (const Rect4 &c : zones) {
        const int cw = c.x1 - c.x0, ch = c.y1 - c.y0;
        Gray hard(cw, ch);
        bool any = false;
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                if (mask.at(c.x0 + x, c.y0 + y))
                    hard.at(x, y) = 1, any = true;
        if (!any)
            continue;
        const Gray dil = dilate(hard, rect(9, 9));
        std::vector<float> dv(dil.px.cbegin(), dil.px.cend());
        const std::vector<float> soft = Lama::gaussian(dv, cw, ch, 4.0);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                const size_t i = size_t(c.y0 + y) * W + c.x0 + x;
                float m = mask.px[i] ? std::max(soft[size_t(y) * cw + x], 1.0f) : soft[size_t(y) * cw + x];
                if (protect.px[i])
                    m = 0.0f;
                if (m <= 0.0f)
                    continue;
                uint8_t *o = &out.px[i * 3];
                const uint8_t *q = &net.px[i * 3];
                for (int k = 0; k < 3; ++k)
                    o[k] = uint8_t(std::clamp(float(o[k]) * (1 - m) + float(q[k]) * m, 0.0f, 255.0f));
            }
    }
    return eboxes;
}
