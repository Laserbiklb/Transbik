#include "Insert.h"
#include "Clean.h"
#include "Font.h"
#include "Typeset.h"
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <climits>

using namespace CvLike;

namespace Insert {

Fonts defaultFonts() {
    QStringList dirs;
#ifdef Q_OS_WIN
    dirs << QDir::fromNativeSeparators(qEnvironmentVariable("WINDIR", QStringLiteral("C:\\Windows"))) + QStringLiteral("/Fonts");
    dirs << QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + QStringLiteral("/Microsoft/Windows/Fonts");
#else
    dirs << QStringLiteral("/usr/share/fonts/truetype/msttcorefonts") << QStringLiteral("/usr/share/fonts/truetype/dejavu");
#endif
    auto first = [&](const QStringList &names) {
        for (const QString &n : names)
            for (const QString &d : dirs) {
                const QString p = d + QLatin1Char('/') + n;
                if (QFileInfo::exists(p))
                    return p;
            }
        return QString();
    };
    Fonts f;
    f.dialog = first({QStringLiteral("comicbd.ttf"), QStringLiteral("comic.ttf"), QStringLiteral("arialbd.ttf"), QStringLiteral("DejaVuSans-Bold.ttf")});
    f.sfx = first({QStringLiteral("impact.ttf"), QStringLiteral("ariblk.ttf"), QStringLiteral("arialbd.ttf"), QStringLiteral("DejaVuSans-Bold.ttf")});
    return f;
}

Cleaned clean(const Rgb &orig, QList<Phrase> &items, bool fast) {
    Cleaned out;
    out.clean = orig;
    for (int i = 0; i < items.size(); ++i) {
        Phrase &p = items[i];
        p.item.cleaned.clear();
        p.item.ebox.reset();
        if (!p.erase)
            continue;
        const QRect &r = p.item.bbox;
        Clean::Box b{r.x(), r.y(), r.width(), r.height(), p.item.cls == QLatin1String("text_bubble"), {}, p.trust};
        for (int j = 0; j < items.size(); ++j)
            if (j != i)
                b.others << items[j].item.bbox;
        bool ok = false;
        QRect ebox;
        if (fast && Clean::isSimple(orig, b)) {
            const Rgb keep = out.clean;
            ok = Clean::fastFill(orig, out.clean, b, &ebox);
            if (ok && Clean::fastMissed(orig, out.clean, b)) {
                // в рамке остались буквы (строка на контуре пузыря или за ним) — эту фразу стирает нейросеть
                out.clean = keep;
                ok = false;
            }
        }
        if (ok) {
            p.item.cleaned = QStringLiteral("fast");
            if (ebox.isValid() && ebox != r)
                p.item.ebox = ebox;
        } else {
            out.waiting << p.item.n;
        }
    }
    return out;
}

namespace {
Typeset::Mask toMask(const Gray &g) {
    Typeset::Mask m;
    m.w = g.w;
    m.h = g.h;
    m.bits.assign(g.px.cbegin(), g.px.cend());
    return m;
}
// Рамка ненулевых точек маски
QRect inkedMask(const Gray &m) {
    int x0 = INT_MAX, y0 = INT_MAX, x1 = -1, y1 = -1;
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            if (m.at(x, y)) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    return x1 < 0 ? QRect(0, 0, m.w, m.h) : QRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}
// Где на картинке краска (рамка непрозрачных точек)
QRect inked(const QImage &img) {
    int x0 = INT_MAX, y0 = INT_MAX, x1 = -1, y1 = -1;
    for (int y = 0; y < img.height(); ++y) {
        const uchar *row = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x)
            if (row[x * 4 + 3]) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    }
    return x1 < 0 ? QRect() : QRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}
}

QList<Placed> place(const Rgb &orig, const Rgb &cleaned, const QList<Phrase> &items, const Fonts &fonts) {
    QList<Parse::Item> all;
    for (const Phrase &p : items)
        all << p.item;
    const QSet<int> bold = Parse::boldAuto(orig, cleaned, all);
    Gray taken(orig.w, orig.h);
    // Деление цветов на буквы и обводку (k-средних) берёт случайные числа: свой генератор у каждой страницы —
    // одна и та же страница всегда выходит одинаково, какие бы страницы ни делались вместе с ней
    Rng rng;
    QList<Placed> out;
    for (int i = 0; i < items.size(); ++i) {
        const Phrase &p = items[i];
        const Parse::Item &it = p.item;
        if (!p.insert || it.cleaned.isEmpty() || !Parse::active(it))
            continue;
        const Parse::Result r = Parse::phrase(orig, cleaned, all, i, taken, rng);
        const QString font = it.kind == QLatin1String("sfx") ? fonts.sfx : fonts.dialog;
        const bool upper = Parse::upperCase(it, all);
        const Analyze::Geom g = Parse::layoutGeom(it, r, upper, capsOnly(font));
        Placed pl;
        pl.n = it.n;
        pl.warn = r.warn;
        pl.fill = r.st.fill;
        pl.stroke = r.st.stroke;
        pl.strokeW = r.st.stroke.isEmpty() ? 0.0 : r.st.strokeW;
        const Typeset::Marked marked = Typeset::markStyles(it.ru);
        const Typeset::Prepared prep = Typeset::prepareText(marked.text, font, upper);
        if (!prep.missing.isEmpty())
            pl.warn = (pl.warn + QStringLiteral(" В шрифте нет символов: ") + prep.missing.join(QLatin1Char(' '))).trimmed();
        Typeset::Style ts;
        ts.fill = r.st.fill;
        const bool stroked = !r.st.stroke.isEmpty();
        if (stroked) {
            ts.stroke = r.st.stroke;
            ts.strokeW = r.st.strokeW;
        }
        ts.wordColors = marked.colors;
        ts.letterAdj = marked.letters;
        if (r.grad) {
            ts.lineGradient = r.grad->stops;
            ts.lineGradientAcross = r.grad->dir == QLatin1String("h");
        }
        Typeset::BubbleOptions o;
        o.spacing = g.spacing;
        o.stroke = stroked ? r.st.strokeW : 0.0;
        o.angle = g.angle;
        o.boldAll = bold.contains(it.n);
        o.vertical = g.vertical;
        o.letterAdj = marked.letters;
        // обводка найдена для букв оригинала: вышли мельче — обводка тоньше в той же доле
        o.strokeForSize = std::max(4.0, g.cap) / capRatio(font);
        QList<Typeset::Rendered> drawn;
        bool fits = true;
        if (r.free && it.cls == QLatin1String("text_bubble")) {
            o.anchor = QPointF(g.cx, g.cy);          // где стоял оригинал (в куске): в сдвоенном пузыре — его половинка
            // Общий пузырь (слившиеся или наложенные пузыри нескольких фраз): каждая точка всего общего места — той фразе,
            // к чьему английскому тексту она ближе (текст стоит посередине своего пузыря), а не по прямоугольникам
            Gray place = *r.free;
            if (r.shared && r.freeAll) {
                QList<QRect> others;
                for (int k = 0; k < items.size(); ++k)
                    if (k != i && items[k].item.kind != QLatin1String("skip"))
                        others << (items[k].item.ebox ? *items[k].item.ebox : items[k].item.bbox);
                const QRect ownBox = it.ebox ? *it.ebox : it.bbox;
                const QRect fb = inkedMask(*r.freeAll);      // считаем только в рамке общего места
                const Gray cell = Clean::cellMask(fb.width(), fb.height(), r.x0 + fb.x(), r.y0 + fb.y(), ownBox, others);
                Gray lobe(r.freeAll->w, r.freeAll->h);
                long area = 0;
                for (int y = 0; y < fb.height(); ++y)
                    for (int x = 0; x < fb.width(); ++x) {
                        const int X = fb.x() + x, Y = fb.y() + y;
                        if (r.freeAll->at(X, Y) && cell.at(x, y) && !taken.at(r.x0 + X, r.y0 + Y))   // уже вставленный перевод — занято
                            area += (lobe.at(X, Y) = 1);
                    }
                if (area >= 1.15 * g.w * g.h)
                    place = lobe;
            }
            // только цвет самого пузыря (светлый фон похожего цвета не в счёт), и только тело пузыря:
            // прилипшие поле страницы, небо, хвостик не в счёт. Не вышло — место как было.
            // считаем только в рамке самого места (окно пузыря бывает в разы больше), с запасом в 2 точки
            const QRect pb = inkedMask(place).adjusted(-2, -2, 2, 2).intersected(QRect(0, 0, place.w, place.h));
            const Gray lp = place.crop(pb.x(), pb.y(), pb.width(), pb.height());
            const double lcx = g.cx - pb.x(), lcy = g.cy - pb.y();
            const QRectF textBox(lcx - g.w / 2, lcy - g.h / 2, g.w, g.h);
            std::optional<Gray> body;
            {
                const Rgb crop = Analyze::crop(cleaned, r.x0 + pb.x(), r.y0 + pb.y(), r.x0 + pb.right() + 1, r.y0 + pb.bottom() + 1);
                body = Clean::bubbleBody(Clean::sameColor(crop, lp, textBox, 20.0f), lcx, lcy, g.w, g.h, pb.topLeft(), QSize(place.w, place.h));
                if (body)      // мягкий край пузыря (белое плавно переходит в фон) — снова место
                    body = Clean::growWithin(*body, lp, 8.0f);
            }
            if (!body)
                body = Clean::bubbleBody(lp, lcx, lcy, g.w, g.h, pb.topLeft(), QSize(place.w, place.h));
            if (body) {      // обратно в координаты окна
                Gray full(place.w, place.h);
                for (int y = 0; y < body->h; ++y)
                    for (int x = 0; x < body->w; ++x)
                        full.at(pb.x() + x, pb.y() + y) = body->at(x, y);
                body = std::move(full);
            }
            const QList<Typeset::BubblePart> parts = Typeset::layoutBubbleParts(prep.text, font, toMask(body ? *body : place), o);
            for (const Typeset::BubblePart &part : parts) {
                drawn << Typeset::renderBubble(part.layout, font, ts, QPoint(r.x0, r.y0));
                fits = fits && part.layout.fits;
            }
        } else {
            // рамка оригинала — по самим буквам, его обводка лежала вокруг: место, которое оригинал закрывал, — с ней
            const double around = stroked ? 2.0 * r.st.strokeW : 0.0;
            const int al = g.align == QLatin1String("left") ? -1 : g.align == QLatin1String("right") ? 1 : 0;
            const auto lay = Typeset::layoutFrame(prep.text, font, QPointF(r.x0 + g.cx, r.y0 + g.cy), QSizeF(g.w + around, g.h + around), al, o);
            if (lay) {
                drawn << Typeset::renderBubble(*lay, font, ts);
                fits = lay->fits;
            }
        }
        pl.fits = fits;
        // части (половинки сдвоенного пузыря) — одной картинкой
        QRect area;
        for (const Typeset::Rendered &d : std::as_const(drawn))
            if (!d.layer.isNull())
                area = area.united(QRect(d.left, d.top, d.layer.width(), d.layer.height()));
        if (area.isEmpty()) {
            pl.warn = (pl.warn + QStringLiteral(" Перевод не поместился — проверь эту фразу")).trimmed();
            out << pl;
            continue;
        }
        if (drawn.size() == 1) {
            pl.image = drawn.first().layer;
        } else {
            pl.image = QImage(area.size(), QImage::Format_RGBA8888);
            pl.image.fill(Qt::transparent);
            for (const Typeset::Rendered &d : std::as_const(drawn))
                if (!d.layer.isNull())
                    Typeset::alphaCompositeLikePillow(pl.image, d.layer, QPoint(d.left, d.top) - area.topLeft());
        }
        pl.pos = area.topLeft();
        for (const Typeset::Rendered &d : std::as_const(drawn)) {
            pl.size = std::max(pl.size, d.size);
            pl.lines << d.lines;
        }
        const QRect ink = inked(pl.image);
        if (!ink.isEmpty()) {
            pl.box = ink.translated(pl.pos);
            Parse::markTaken(taken, pl.box);      // здесь уже стоит перевод — другим фразам место не занимать
        }
        out << pl;
    }
    return out;
}

}
