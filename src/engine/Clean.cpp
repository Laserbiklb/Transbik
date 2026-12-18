#include "Clean.h"
#include "Typeset.h"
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
