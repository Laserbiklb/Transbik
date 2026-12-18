#include "Parse.h"
#include "Clean.h"
#include "Typeset.h"
#include <algorithm>
#include <climits>
#include <cmath>

using namespace CvLike;

namespace Parse {

namespace {
// len(str) в Python — число символов (а не половинок UTF-16)
int pyLen(const QString &s) { return int(s.toUcs4().size()); }
QString noSpaces(QString s) { return s.remove(QLatin1Char(' ')); }
double meanOf(const Gray &m) {
    long s = 0;
    for (uint8_t v : m.px)
        s += v;
    return m.px.empty() ? 0.0 : double(s) / double(m.px.size());
}
QRect own(const Item &it) { return it.ebox ? *it.ebox : it.bbox; }
}

bool active(const Item &it) { return it.kind != QLatin1String("skip") && !it.ru.isEmpty() && it.ru != QLatin1String("-"); }

void markTaken(Gray &taken, const QRect &r, int g) {
    const int x0 = std::max(0, r.x() - g), y0 = std::max(0, r.y() - g);
    const int x1 = std::min(taken.w, std::max(0, r.x() + r.width() + g)), y1 = std::min(taken.h, std::max(0, r.y() + r.height() + g));
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            taken.at(x, y) = 1;
}

Result phrase(const Rgb &orig, const Rgb &cleaned, const QList<Item> &items, int idx, const Gray &taken, Rng &rng) {
    const Item &it = items[idx];
    const int H = orig.h, W = orig.w;
    Result res;
    const QString orient = it.orient.isEmpty() ? QStringLiteral("h") : it.orient;
    const bool useFree = it.cleaned == QLatin1String("fast");     // фон ровный: текст можно вписать по форме места
    // Пузырь чистила нейросеть (рядом с буквами было сердечко или тень): перевод всё равно вписываем в пузырь
    const bool qwenBubble = !useFree && it.cls == QLatin1String("text_bubble");
    // После нейросети стёртая область шире текста: буквы этой фразы ищем только в её собственной рамке
    const QRect b = useFree ? own(it) : it.bbox;
    int pad = int(std::max(8.0, 0.12 * std::min(b.width(), b.height())));
    if (useFree)        // берём кусок с запасом, чтобы видеть весь пузырь
        pad = int(std::max(double(pad), 0.7 * std::max(b.width(), b.height())));
    int x0 = std::max(0, b.x() - pad), y0 = std::max(0, b.y() - pad);
    int x1 = std::min(W, b.x() + b.width() + pad), y1 = std::min(H, b.y() + b.height() + pad);
    if (useFree && it.cls == QLatin1String("text_bubble")) {     // пузырь нужен целиком, а не только место у текста
        const QRect r = Clean::bubbleWindow(cleaned, b, pad);
        x0 = r.x();
        y0 = r.y();
        x1 = r.x() + r.width();
        y1 = r.y() + r.height();
    }
    const Rgb oc = Analyze::crop(orig, x0, y0, x1, y1), cc = Analyze::crop(cleaned, x0, y0, x1, y1);
    const int cw = oc.w, ch = oc.h;
    Gray mask = Analyze::textMaskFromClean(oc, cc);
    const int nChars = int(std::max(double(pyLen(noSpaces(it.en))), 0.85 * pyLen(noSpaces(Typeset::plain(it.ru)))));
    // Цветной текст с обводкой поверх рисунка: стёртое место — буквы вместе с обводкой; размер и место — по самим буквам
    const std::optional<Analyze::Letters> let = useFree ? std::nullopt : Analyze::letters(oc, cc, mask, rng);
    const std::optional<Analyze::Geom> lgeom = let ? Analyze::geometry(let->mask, orient, nChars) : std::nullopt;
    bool warnClean = false;
    if (!lgeom && !mask.px.empty() && meanOf(mask) > 0.45) {
        const Gray rough = Analyze::roughTextMask(oc);
        const double rm = meanOf(rough);
        if (0.01 < rm && rm < 0.45) {
            mask = rough;
            warnClean = true;
        }
    }
    if (useFree) {      // буквы ищем только в рамке блока, а не во всём увеличенном куске
        const int kx0 = std::max(0, b.x() - 6 - x0), ky0 = std::max(0, b.y() - 6 - y0);
        const int kx1 = std::clamp(b.x() + b.width() + 6 - x0, 0, cw), ky1 = std::clamp(b.y() + b.height() + 6 - y0, 0, ch);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                if (!(y >= ky0 && y < ky1 && x >= kx0 && x < kx1))
                    mask.at(x, y) = 0;
    }
    if (qwenBubble && !lgeom && mask.any()) {
        // Вместе с буквами нейросеть стёрла значок рядом: место и размер — только по серым буквам, без цветного значка
        Gray sat(cw, ch);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                const uint8_t *p = oc.at(x, y);
                sat.at(x, y) = std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > 70;
            }
        std::vector<int> lab;
        const int nb = connectedComponents(dilate(mask, rect(3, 3)), 8, lab);
        std::vector<long> nk(size_t(nb), 0), ns(size_t(nb), 0);
        for (size_t i = 0; i < mask.px.size(); ++i)
            if (mask.px[i] > 0 && lab[i] > 0) {
                ++nk[size_t(lab[i])];
                ns[size_t(lab[i])] += sat.px[i];
            }
        Gray keep(cw, ch);
        bool dropped = false;
        std::vector<bool> drop(size_t(nb), false);
        for (int k = 1; k < nb; ++k)
            if (nk[size_t(k)] && double(ns[size_t(k)]) / double(nk[size_t(k)]) >= 0.35) {
                drop[size_t(k)] = true;
                dropped = true;          // цветной значок вместе с его тёмным контуром
            }
        long kept = 0;
        for (size_t i = 0; i < mask.px.size(); ++i)
            if (mask.px[i] > 0 && lab[i] > 0 && !drop[size_t(lab[i])]) {
                keep.px[i] = 1;
                ++kept;
            }
        if (dropped && kept >= 40)
            mask = keep;
    }
    const Gray rawMask = mask;            // до заливки дырок: по нему определяем цвета
    mask = Analyze::fillHoles(mask);
    std::optional<Analyze::Geom> geom = lgeom ? lgeom : Analyze::geometry(mask, orient, nChars);
    if (!geom) {
        // текст не стёрся — ставим по рамке блока
        const int ne = pyLen(it.en);
        const int nl = it.orient == QLatin1String("h")
                           ? std::max(1, int(std::nearbyint(b.height() / std::max(8.0, double(b.width()) / std::max(1, ne) * 2.2))))
                           : 1;
        const double ang = it.orient == QLatin1String("ccw") ? 90.0 : it.orient == QLatin1String("cw") ? -90.0 : 0.0;
        const double bw = ang != 0 ? b.height() : b.width(), bh = ang != 0 ? b.width() : b.height();
        Analyze::Geom g;
        g.angle = ang;
        g.cx = (b.x() - x0) + b.width() / 2.0;
        g.cy = (b.y() - y0) + b.height() / 2.0;
        g.w = bw * 0.92;
        g.h = bh * 0.92;
        g.cap = bh * 0.92 / (nl * 1.25);
        g.spacing = 1.25;
        g.nLines = nl;
        g.vertical = it.orient == QLatin1String("stack");
        geom = g;
        res.guessed = true;
        std::vector<double> all(oc.px.cbegin(), oc.px.cend());
        const double bgm = Analyze::medianD(std::move(all));
        res.st.fill = bgm > 128 ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
        res.st.stroke = bgm > 128 ? QStringLiteral("#ffffff") : QStringLiteral("#000000");
        res.st.strokeW = std::max(2.0, g.cap * 0.08);
        res.warn = QStringLiteral("Оригинальный текст не стёрся — проверь эту фразу");
    } else {
        Gray gmask;
        double gsw = 0.0;
        if (lgeom) {
            res.st = {let->fill, let->stroke, let->strokeW};
            gmask = let->mask;            // маска — уже одни буквы, без обводки
        } else {
            // Цвет — по маске без залитых дырок (иначе белые дырки в «О» принимаются за цвет букв),
            // но не у обведённых букв: там «дырка» — вся середина буквы
            const bool ol = Analyze::outlined(rawMask, mask);
            res.st = Analyze::style(oc, cc, ol ? mask : rawMask, !ol, rng);
            if (res.st.stroke.isEmpty())
                if (const auto thin = Analyze::thinOutline(oc, cc, rawMask, mask))   // светлые буквы с тонким тёмным контуром
                    res.st = *thin;
            gmask = ol ? mask : rawMask;
            gsw = res.st.stroke.isEmpty() ? 0.0 : res.st.strokeW;
        }
        // переход цвета в буквах оригинала (если он есть) повторяем в переводе
        std::optional<Analyze::Gradient> g = Analyze::gradient(oc, gmask, geom->angle, 0.0);
        if (g && !res.st.stroke.isEmpty()) {
            if (g->ringVaries.value_or(false)) {
                res.st.stroke.clear();       // «обводка» оказалась вторым концом перехода
                res.st.strokeW = 0.0;
            } else {
                g = Analyze::gradient(oc, gmask, geom->angle, gsw);     // цвет — без точек обводки
            }
        } else if (!g && gsw > 0) {
            g = Analyze::gradient(oc, gmask, geom->angle, gsw);
        }
        if (g) {
            g->ringVaries.reset();
            res.grad = g;
            res.st.fill = g->stops[1];       // одноцветная замена — середина перехода
        }
        if (useFree) {
            std::optional<Gray> free = Clean::freeMap(cc, geom->cx, geom->cy, geom->w, geom->h, &mask);
            if (free) {
                // чужое место занимать нельзя: ни уже вставленный перевод, ни часть пузыря с другим блоком текста
                QList<QRect> others;
                for (int k = 0; k < items.size(); ++k)
                    if (k != idx && items[k].kind != QLatin1String("skip"))
                        others.append(own(items[k]));
                if (!others.isEmpty()) {
                    for (const QRect &o : others) {      // есть ли в этом же пузыре другой блок текста?
                        const int sy0 = std::min(ch, std::max(0, o.y() - y0)), sy1 = std::min(ch, std::max(0, o.y() + o.height() - y0));
                        const int sx0 = std::min(cw, std::max(0, o.x() - x0)), sx1 = std::min(cw, std::max(0, o.x() + o.width() - x0));
                        for (int y = sy0; y < sy1 && !res.shared; ++y)
                            for (int x = sx0; x < sx1; ++x)
                                if (free->at(x, y)) {
                                    res.shared = true;
                                    break;
                                }
                    }
                    if (res.shared) {
                        res.freeAll = *free;    // всё общее место — для дележа по форме пузырей при вставке
                        if (auto part = Clean::splitShared(*free, x0, y0, own(it), others)) {
                            free = part->mine;
                            res.centers = part->centers;
                        } else {
                            const Gray cell = Clean::cellMask(cw, ch, x0, y0, own(it), others);
                            for (size_t i = 0; i < free->px.size(); ++i)
                                free->px[i] = free->px[i] && cell.px[i];
                        }
                    }
                }
                for (int y = 0; y < ch; ++y)
                    for (int x = 0; x < cw; ++x)
                        if (taken.at(x0 + x, y0 + y))
                            free->at(x, y) = 0;
                res.free = std::move(free);
            }
        }
    }
    if (!res.free && qwenBubble && std::abs(geom->angle) < 8 && !geom->vertical) {
        // Пузырь чистила нейросеть: ищем сам пузырь на чистой странице и вписываем перевод в него
        const QRect wr = Clean::bubbleWindow(cleaned, b, int(std::max(double(pad), 0.7 * std::max(b.width(), b.height()))));
        const int wx0 = wr.x(), wy0 = wr.y(), wx1 = wr.x() + wr.width(), wy1 = wr.y() + wr.height();
        const Rgb wc = Analyze::crop(cleaned, wx0, wy0, wx1, wy1);
        Gray wmask(wc.w, wc.h);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                const int tx = x0 - wx0 + x, ty = y0 - wy0 + y;
                if (tx >= 0 && ty >= 0 && tx < wc.w && ty < wc.h)
                    wmask.at(tx, ty) = mask.at(x, y);
            }
        Analyze::Geom wgeom = *geom;
        wgeom.cx = geom->cx + x0 - wx0;
        wgeom.cy = geom->cy + y0 - wy0;
        if (const auto wfree = Clean::freeMap(wc, wgeom.cx, wgeom.cy, wgeom.w, wgeom.h, &wmask)) {
            const Gray &wf = *wfree;
            long area = 0, sx = 0, sy = 0;
            int fx0 = INT_MAX, fx1 = INT_MIN, fy0 = INT_MAX, fy1 = INT_MIN;
            for (int y = 0; y < wf.h; ++y)
                for (int x = 0; x < wf.w; ++x)
                    if (wf.at(x, y)) {
                        ++area;
                        sx += x;
                        sy += y;
                        fx0 = std::min(fx0, x);
                        fx1 = std::max(fx1, x);
                        fy0 = std::min(fy0, y);
                        fy1 = std::max(fy1, y);
                    }
            const double boxArea = std::max(1.0, geom->w * geom->h);
            long edge = 0;
            for (int x = 0; x < wf.w; ++x)
                edge += wf.at(x, 0) + wf.at(x, wf.h - 1);
            for (int y = 0; y < wf.h; ++y)
                edge += wf.at(0, y) + wf.at(wf.w - 1, y);
            const int icx = int(wgeom.cx), icy = int(wgeom.cy);
            const bool inside = 0 <= icy && icy < wf.h && 0 <= icx && icx < wf.w && wf.at(icx, icy);
            // это действительно пузырь: текст внутри, место заметно больше текста, но не «весь кусок страницы»
            const double big = std::max(geom->w, geom->h);
            const bool near = area > 0 && std::abs(double(sx) / area - wgeom.cx) <= 0.45 * big && std::abs(double(sy) / area - wgeom.cy) <= 0.45 * big
                              && (fx1 - fx0) <= 3.0 * std::max(geom->w, 40.0) && (fy1 - fy0) <= 4.0 * std::max(geom->h, 30.0);
            if (inside && near && boxArea * 1.15 <= area && area <= 0.7 * double(wf.px.size()) && edge <= 0.02 * area) {
                Gray f = wf;
                for (int y = 0; y < f.h; ++y)
                    for (int x = 0; x < f.w; ++x)
                        if (taken.at(wx0 + x, wy0 + y))
                            f.at(x, y) = 0;
                res.free = std::move(f);
                geom = wgeom;
                x0 = wx0;
                y0 = wy0;
                x1 = wx1;
                y1 = wy1;
            }
        }
    }
    if (!res.free && std::abs(geom->angle) < 45 && !geom->vertical && !qwenBubble) {
        // Текст поверх рисунка: сколько места вокруг можно занять, если перевод длиннее оригинала.
        // Растём от рамки оригинала, пока не упрёмся в соседний блок текста или в край страницы.
        const double gcx = x0 + geom->cx, gcy = y0 + geom->cy;
        QList<QRect> rects;
        for (int k = 0; k < items.size(); ++k)
            if (k != idx && items[k].kind != QLatin1String("skip"))
                rects.append(items[k].bbox);
        const double bw0 = geom->w * 1.04 + 2, bh0 = geom->h * 1.08 + 2;
        const double a = std::abs(geom->angle) * M_PI / 180.0, c = std::cos(a), s = std::sin(a);
        auto hits = [&](double w_, double h_) {      // у наклонного текста — его «лежачие» габариты на странице
            const double ww = w_ * c + h_ * s, hh = w_ * s + h_ * c;
            QSet<int> out;
            for (int k = 0; k < rects.size(); ++k) {
                const QRect &r = rects[k];
                if (gcx - ww / 2 < r.x() + r.width() && gcx + ww / 2 > r.x() && gcy - hh / 2 < r.y() + r.height() && gcy + hh / 2 > r.y())
                    out.insert(k);
            }
            return out;
        };
        const QSet<int> base = hits(bw0, bh0);
        const bool sfx = it.kind == QLatin1String("sfx");
        for (const double f : {1.0, 0.75, 0.5, 0.25}) {
            // звук не должен становиться крупнее оригинала: ему — лишь небольшой запас в ширину и ни одной строки
            const double gw = sfx ? 0.12 : 0.36;
            const double w_ = std::min(geom->w * (1.04 + gw * f) + 2, 2 * std::min(gcx, W - gcx) - 4);
            const double growH = sfx ? 0.0 : std::min(geom->h * 0.72, geom->cap * 2.9) * f;
            const double h_ = std::min(geom->h * 1.08 + 2 + growH, 2 * std::min(gcy, H - gcy) - 4);
            if (w_ >= bw0 && h_ >= bh0 && base.contains(hits(w_, h_))) {
                geom->maxW = w_;
                geom->maxH = h_;
                break;
            }
        }
    }
    if (warnClean)
        res.warn = QStringLiteral("Чистка задела не только буквы — проверь эту фразу");
    res.x0 = x0;
    res.y0 = y0;
    res.geom = *geom;
    return res;
}

QSet<int> boldAuto(const Rgb &orig, const Rgb &cleaned, const QList<Item> &items) {
    // Смотрим только реплики в простых пузырях — там буквы видны чисто
    const int H = orig.h, W = orig.w;
    QList<std::pair<int, double>> vals;
    for (const Item &it : items) {
        if (!active(it) || it.kind != QLatin1String("dialog") || it.cleaned != QLatin1String("fast"))
            continue;
        const QRect &r = it.bbox;
        const int x0 = std::max(0, r.x() - 3), y0 = std::max(0, r.y() - 3);
        const int x1 = std::min(W, r.x() + r.width() + 3), y1 = std::min(H, r.y() + r.height() + 3);
        const auto v = Analyze::strokeRatio(Analyze::crop(orig, x0, y0, x1, y1), Analyze::crop(cleaned, x0, y0, x1, y1));
        if (v && *v != 0)
            vals.append({it.n, *v});
    }
    QSet<int> out;
    if (vals.size() < 4)
        return out;                     // не с чем сравнивать
    std::vector<double> v;
    for (const auto &p : vals)
        v.push_back(p.second);
    const double med = Analyze::medianD(std::move(v));
    for (const auto &p : vals)
        if (p.second >= 1.2 * med)
            out.insert(p.first);
    return out;
}

bool upperCase(const Item &it, const QList<Item> &items) {
    auto hasAlpha = [](const QString &s) { return std::any_of(s.cbegin(), s.cend(), [](QChar c) { return c.isLetter(); }); };
    if (hasAlpha(it.en)) {
        // распознавание иногда путает регистр отдельных букв («WoW, So MUCH») — решает большинство
        int al = 0, up = 0;
        for (QChar c : it.en)
            if (c.isLetter()) {
                ++al;
                up += c.isUpper();
            }
        return up >= 0.7 * al;
    }
    // английский текст не распознан: регистр — как у большинства фраз на странице
    int votes = 0, yes = 0;
    for (const Item &o : items)
        if (hasAlpha(o.en)) {
            ++votes;
            yes += o.en.toUpper() == o.en;
        }
    return votes ? yes * 2 >= votes : true;
}

Analyze::Geom layoutGeom(const Item &it, const Result &r, bool upper, bool capsOnlyFont) {
    Analyze::Geom g = r.geom;
    if (it.kind == QLatin1String("sfx") && g.wText > g.cap && g.wText * 1.1 < g.w) {
        // Рамка звука шире самих букв (по краям сердечки, волны, тире): перевод занимает столько же, сколько буквы
        g.w = g.wText * 1.1;
        if (g.maxW != 0)
            g.maxW = std::min(g.maxW, g.w * 1.16);
    }
    const bool alpha = std::any_of(it.en.cbegin(), it.en.cend(), [](QChar c) { return c.isLetter(); });
    if (!upper && alpha && capsOnlyFont)
        g.cap *= 0.78;     // оригинал строчными, а в шрифте только заглавные: высоту мерили по высоким буквам
    return g;
}

}
