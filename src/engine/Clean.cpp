#include "Clean.h"
#include <algorithm>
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
