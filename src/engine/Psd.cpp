#include "Psd.h"
#include "Effects.h"
#include "LayerTransform.h"
#include <QPoint>
#include <QRect>
#include <cstring>
#include <cmath>

namespace Psd {
namespace {
// Числа в PSD — старшим байтом вперёд
struct Out {
    QByteArray d;
    void u8(quint8 v) { d.append(char(v)); }
    void u16(quint16 v) { d.append(char(v >> 8)).append(char(v)); }
    void i16(qint16 v) { u16(quint16(v)); }
    void u32(quint32 v) { d.append(char(v >> 24)).append(char(v >> 16)).append(char(v >> 8)).append(char(v)); }
    void i32(qint32 v) { u32(quint32(v)); }
    void raw(const QByteArray &b) { d.append(b); }
    void raw(const char *s, int n) { d.append(s, n); }
    void zeros(int n) { d.append(n, '\0'); }
    void setU32(qsizetype at, quint32 v) {
        d[at] = char(v >> 24);
        d[at + 1] = char(v >> 16);
        d[at + 2] = char(v >> 8);
        d[at + 3] = char(v);
    }
};

// Сжатие PackBits одной строки
void packRow(const uchar *row, int n, QByteArray &out) {
    int i = 0;
    while (i < n) {
        int run = 1;
        while (i + run < n && run < 128 && row[i + run] == row[i])
            ++run;
        if (run >= 3 || (run == 2 && (i + 2 >= n))) {
            out.append(char(quint8(257 - run)));
            out.append(char(row[i]));
            i += run;
            continue;
        }
        // разные подряд: до первого повтора из трёх
        const int start = i;
        int len = 0;
        while (i < n && len < 128) {
            if (i + 2 < n && row[i] == row[i + 1] && row[i] == row[i + 2])
                break;
            ++i;
            ++len;
        }
        out.append(char(quint8(len - 1)));
        out.append(reinterpret_cast<const char *>(row + start), len);
    }
}

// Один канал картинки: способ сжатия (1 — PackBits), длины строк, сами строки
QByteArray packChannel(const uchar *bits, int width, int height, qsizetype stride, int step, int offset) {
    Out o;
    o.u16(1);
    QByteArray rows;
    QByteArray lens(height * 2, '\0');
    QByteArray line(width, '\0');
    for (int y = 0; y < height; ++y) {
        const uchar *src = bits + y * stride + offset;
        uchar *dst = reinterpret_cast<uchar *>(line.data());
        for (int x = 0; x < width; ++x)
            dst[x] = src[x * step];
        const qsizetype before = rows.size();
        packRow(dst, width, rows);
        const quint16 len = quint16(rows.size() - before);
        lens[y * 2] = char(len >> 8);
        lens[y * 2 + 1] = char(len);
    }
    o.raw(lens);
    o.raw(rows);
    return o.d;
}

QByteArray emptyChannel() {
    Out o;
    o.u16(0);
    return o.d;
}

// Имя слоя в старом виде (одним байтом на букву): всё, что не латиница, заменяется — настоящее имя идёт в блоке luni
QByteArray pascalName(const QString &name) {
    QByteArray a;
    for (QChar c : name.left(31))
        a.append(c.unicode() >= 32 && c.unicode() < 127 ? char(c.unicode()) : '_');
    QByteArray out;
    out.append(char(a.size()));
    out.append(a);
    while (out.size() % 4)
        out.append('\0');
    return out;
}

void block(Out &o, const char *key, const QByteArray &data) {
    o.raw("8BIM", 4);
    o.raw(key, 4);
    QByteArray d = data;
    if (d.size() % 2)
        d.append('\0');
    o.u32(quint32(d.size()));
    o.raw(d);
}

QByteArray unicodeName(const QString &name) {
    Out o;
    o.u32(quint32(name.size()));
    for (QChar c : name)
        o.u16(c.unicode());
    while (o.d.size() % 4)
        o.u8(0);
    return o.d;
}

// ---- Корректирующие слои: блоки настроек в том виде, в каком их пишет Photoshop ----

// «Описатель» Photoshop — список пар «имя — значение». Нужен для чёрно-белого и для яркости / контраста.
struct Desc {
    Out o;
    int count = 0;
    void key(const char *k) {
        const int n = int(strlen(k));
        if (n == 4) {
            o.u32(0);
            o.raw(k, 4);
        } else {
            o.u32(quint32(n));
            o.raw(k, n);
        }
        ++count;
    }
    void integer(const char *k, int v) { key(k); o.raw("long", 4); o.i32(v); }
    void boolean(const char *k, bool v) { key(k); o.raw("bool", 4); o.u8(v ? 1 : 0); }
    void real(const char *k, double v) {
        key(k);
        o.raw("doub", 4);
        quint64 bits;
        memcpy(&bits, &v, 8);
        o.u32(quint32(bits >> 32));
        o.u32(quint32(bits));
    }
    void text(const char *k, const QString &v) {
        key(k);
        o.raw("TEXT", 4);
        o.u32(quint32(v.size() + 1));
        for (QChar c : v)
            o.u16(c.unicode());
        o.u16(0);
    }
    void object(const char *k, const char *classId, const Desc &d) { key(k); o.raw("Objc", 4); o.raw(d.bytes(classId)); }
    // имя (пустое), класс, число пар, сами пары
    QByteArray bytes(const char *classId) const {
        Out r;
        r.u32(1);
        r.u16(0);
        const int n = int(strlen(classId));
        if (n == 4) {
            r.u32(0);
            r.raw(classId, 4);
        } else {
            r.u32(quint32(n));
            r.raw(classId, n);
        }
        r.u32(quint32(count));
        r.raw(o.d);
        return r.d;
    }
};

int whole(double v, int lo, int hi) { return qBound(lo, int(std::lround(v)), hi); }

void adjustBlocks(Out &o, const Adjust::Params &p) {
    using T = Adjust::Params::Type;
    switch (p.type) {
    case T::Invert:
        block(o, "nvrt", {});
        break;
    case T::Levels: {
        Out b;
        b.u16(2);
        auto record = [&b](const Adjust::Params::LevelsChannel *l) {
            b.u16(quint16(l ? qBound(0, l->inBlack, 253) : 0));
            b.u16(quint16(l ? qBound(2, l->inWhite, 255) : 255));
            b.u16(quint16(l ? qBound(0, l->outBlack, 255) : 0));
            b.u16(quint16(l ? qBound(0, l->outWhite, 255) : 255));
            b.u16(quint16(l ? whole(l->gamma * 100.0, 10, 999) : 100));
        };
        for (size_t i = 0; i < 29; ++i)
            record(i < 4 ? &p.levels[i] : nullptr); // общий канал, красный, зелёный, синий; остальные записи — «без изменений»
        b.raw("Lvls", 4);
        b.u16(3);
        b.u32(33);
        for (int i = 0; i < 4; ++i)
            record(nullptr);
        block(o, "levl", b.d);
        break;
    }
    case T::Curves: {
        // у каждого канала со своей линией — её точки (выход, вход), целые 0…255, от 2 до 19 штук
        QList<QPair<int, QList<QPoint>>> curves;
        for (size_t c = 0; c < 4; ++c) {
            QList<QPointF> src = p.curves[c];
            std::sort(src.begin(), src.end(), [](const QPointF &a, const QPointF &b2) { return a.x() < b2.x(); });
            QList<QPoint> pts;
            for (const QPointF &pt : std::as_const(src)) {
                const QPoint q(whole(pt.x(), 0, 255), whole(pt.y(), 0, 255));
                if (pts.isEmpty() || q.x() > pts.last().x())
                    pts << q;
            }
            if (pts.size() == 1) // одна точка — ровная линия на её высоте: в PSD меньше двух точек не бывает
                pts = {QPoint(0, pts[0].y()), QPoint(255, pts[0].y())};
            while (pts.size() > 19)
                pts.removeAt(int(pts.size()) / 2);
            if (pts.size() >= 2)
                curves << qMakePair(int(c), pts);
        }
        Out b;
        b.u8(0);
        b.u16(1);
        quint32 bits = 0;
        for (const auto &c : std::as_const(curves))
            bits |= 1u << c.first;
        b.u32(bits);
        auto points = [&b](const QList<QPoint> &pts) {
            b.u16(quint16(pts.size()));
            for (const QPoint &pt : pts) {
                b.u16(quint16(pt.y()));
                b.u16(quint16(pt.x()));
            }
        };
        for (const auto &c : std::as_const(curves))
            points(c.second);
        // (дополнительную запись «Crv », описанную в формате, не пишем: с ней Photoshop 2020 файл не открывает — проверено)
        block(o, "curv", b.d);
        break;
    }
    case T::HueSaturation: {
        Out b;
        b.u16(2);
        b.u8(p.colorize ? 1 : 0);
        b.u8(0);
        // «тонирование»: тон в файле — от −180 до 180
        double tintHue = std::fmod(std::fmod(p.hue, 360.0) + 360.0, 360.0);
        if (tintHue > 180.0)
            tintHue -= 360.0;
        b.i16(qint16(p.colorize ? whole(tintHue, -180, 180) : 0));
        b.i16(qint16(p.colorize ? whole(p.saturation, 0, 100) : 25));
        b.i16(qint16(p.colorize ? whole(p.lightness, -100, 100) : 0));
        b.i16(qint16(p.colorize ? 0 : whole(p.hue, -180, 180)));
        b.i16(qint16(p.colorize ? 0 : whole(p.saturation, -100, 100)));
        b.i16(qint16(p.colorize ? 0 : whole(p.lightness, -100, 100)));
        // шесть отдельных цветов (красные, жёлтые…): их границы — как по умолчанию в Photoshop, изменений нет
        const int ranges[6][4] = {{315, 345, 15, 45}, {15, 45, 75, 105}, {75, 105, 135, 165}, {135, 165, 195, 225}, {195, 225, 255, 285}, {255, 285, 315, 345}};
        for (const auto &r : ranges) {
            for (int v : r)
                b.i16(qint16(v));
            b.zeros(6);
        }
        for (int i = 0; i < 6; ++i) {
            b.i16(qint16(i * 60));
            b.i16(100);
            b.i16(50);
        }
        block(o, "hue2", b.d);
        break;
    }
    case T::ColorBalance: {
        Out b;
        for (const auto &range : p.balance)
            for (double v : range)
                b.i16(qint16(whole(v, -100, 100)));
        b.u8(p.preserveLuminosity ? 1 : 0);
        b.u8(0);
        block(o, "blnc", b.d);
        break;
    }
    case T::BlackWhite: {
        Desc d;
        d.integer("Rd  ", whole(p.bwReds, -200, 300));
        d.integer("Yllw", whole(p.bwYellows, -200, 300));
        d.integer("Grn ", whole(p.bwGreens, -200, 300));
        d.integer("Cyn ", whole(p.bwCyans, -200, 300));
        d.integer("Bl  ", whole(p.bwBlues, -200, 300));
        d.integer("Mgnt", whole(p.bwMagentas, -200, 300));
        d.boolean("useTint", false);
        Desc tint;
        tint.real("Rd  ", 225.0);
        tint.real("Grn ", 211.0);
        tint.real("Bl  ", 179.0);
        d.object("tintColor", "RGBC", tint);
        d.integer("bwPresetKind", 1);
        d.text("blackAndWhitePresetFileName", QString());
        Out b;
        b.u32(16);
        b.raw(d.bytes("null"));
        block(o, "blwh", b.d);
        break;
    }
    case T::BrightnessContrast: {
        // старый блок (его читают старые программы) и новый описатель — им пользуется сам Photoshop
        Out b;
        b.i16(qint16(whole(p.brightness, -150, 150)));
        b.i16(qint16(whole(p.contrast, -50, 100)));
        b.u16(127);
        b.u8(0);
        b.u8(0);
        block(o, "brit", b.d);
        Desc d;
        d.integer("Vrsn", 1);
        d.integer("Brgh", whole(p.brightness, -150, 150));
        d.integer("Cntr", whole(p.contrast, -50, 100));
        d.integer("means", 127);
        d.boolean("Lab ", false);
        d.boolean("useLegacy", false);
        d.boolean("Auto", false);
        Out c;
        c.u32(16);
        c.raw(d.bytes("null"));
        block(o, "CgEd", c.d);
        break;
    }
    }
}

struct Rec {            // одна запись слоя в файле
    const Layer *layer = nullptr;
    int section = 0;    // 0 — обычный слой, 1 — заголовок группы, 3 — нижняя граница группы
};

void collect(const std::vector<Layer> &layers, QList<Rec> &out) {
    for (const Layer &l : layers) {
        if (l.kind == Layer::Kind::Group) {
            out << Rec{&l, 3};
            collect(l.children, out);
            out << Rec{&l, 1};
        } else {
            out << Rec{&l, 0};
        }
    }
}

struct Mask {
    QImage image;   // Grayscale8
    QRect rect;
    quint8 outside = 255;
    bool present = false, disabled = false;
};

// Маска для PSD. Там «снаружи» бывает только чёрным или белым; другое значение — маска расширяется на всю страницу.
Mask maskOf(const Layer &l, QSize page) {
    Mask m;
    if (l.mask.isNull())
        return m;
    m.present = true;
    m.disabled = !l.maskEnabled;
    const QImage src = l.mask.convertToFormat(QImage::Format_Grayscale8);
    const QRect own(l.maskPos, src.size());
    if (l.maskOutside == 0 || l.maskOutside == 255) {
        m.image = src;
        m.rect = own;
        m.outside = l.maskOutside;
        return m;
    }
    QRect all = QRect(QPoint(0, 0), page).united(own);
    if (!l.image.isNull())
        all = all.united(QRect(l.pos, l.image.size()));
    QImage full(all.size(), QImage::Format_Grayscale8);
    full.fill(l.maskOutside);
    for (int y = 0; y < src.height(); ++y)
        memcpy(full.scanLine(y + own.top() - all.top()) + (own.left() - all.left()), src.constScanLine(y), size_t(src.width()));
    m.image = full;
    m.rect = all;
    m.outside = l.maskOutside >= 128 ? 255 : 0;
    return m;
}
}

QByteArray write(const std::vector<Layer> &source, QSize page, const QImage &composite, const Export::Meta &meta, QString *error) {
    // Слой с эффектами идёт в PSD группой обычных слоёв (буквы, обводка, тень… — каждый со своим наложением):
    // так в Photoshop страница выглядит точно как у нас. Стилями слоя Photoshop они не пишутся.
    // Слой с трансформацией пишется уже готовой картинкой (исходник и настройки остаются в проекте Transbik).
    const bool moved = Transform::anyTransforms(source);
    const std::vector<Layer> placed = moved ? Transform::resolveAll(source) : std::vector<Layer>();
    const std::vector<Layer> &base = moved ? placed : source;
    const bool fx = Effects::anyEffects(base);
    const std::vector<Layer> expanded = fx ? Effects::expandAll(base) : std::vector<Layer>();
    const std::vector<Layer> &layers = fx ? expanded : base;
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QByteArray();
    };
    if (page.isEmpty())
        return fail(QStringLiteral("Пустая страница"));
    if (page.width() > kMaxSide || page.height() > kMaxSide)
        return fail(QStringLiteral("Страница больше 30000 точек по стороне — в PSD такая не помещается"));
    if (composite.size() != page)
        return fail(QStringLiteral("Готовая картинка не того размера"));

    Out o;
    // ---- Заголовок ----
    o.raw("8BPS", 4);
    o.u16(1);
    o.zeros(6);
    o.u16(3);                       // готовая картинка: R, G, B
    o.u32(quint32(page.height()));
    o.u32(quint32(page.width()));
    o.u16(8);
    o.u16(3);                       // RGB
    o.u32(0);                       // палитры нет

    // ---- Сведения о картинке: плотность точек и цветовой профиль ----
    {
        Out res;
        auto resource = [&res](quint16 id, const QByteArray &data) {
            res.raw("8BIM", 4);
            res.u16(id);
            res.u16(0); // без имени
            res.u32(quint32(data.size()));
            res.raw(data);
            if (data.size() % 2)
                res.u8(0);
        };
        const double dpiX = meta.dotsPerMeterX > 0 ? meta.dotsPerMeterX * 0.0254 : 72.0, dpiY = meta.dotsPerMeterY > 0 ? meta.dotsPerMeterY * 0.0254 : 72.0;
        Out r;
        r.u32(quint32(std::lround(dpiX * 65536.0)));
        r.u16(1);
        r.u16(1);
        r.u32(quint32(std::lround(dpiY * 65536.0)));
        r.u16(1);
        r.u16(1);
        resource(1005, r.d);
        const QByteArray icc = meta.colorSpace.isValid() ? meta.colorSpace.iccProfile() : QByteArray();
        if (!icc.isEmpty())
            resource(1039, icc);
        o.u32(quint32(res.d.size()));
        o.raw(res.d);
    }

    // ---- Слои ----
    QList<Rec> recs;
    collect(layers, recs);
    if (recs.size() > 8000)
        return fail(QStringLiteral("Слишком много слоёв для PSD"));
    const qsizetype sectionAt = o.d.size();
    o.u32(0); // длина раздела слоёв и масок — допишем
    const qsizetype infoAt = o.d.size();
    o.u32(0); // длина сведений о слоях — допишем
    o.i16(qint16(recs.size()));
    QList<QByteArray> channelData;
    for (const Rec &rec : std::as_const(recs)) {
        const Layer &l = *rec.layer;
        const bool group = rec.section != 0;
        const QImage img = group || l.image.isNull() ? QImage() : l.image.convertToFormat(QImage::Format_RGBA8888);
        const QRect rect = img.isNull() ? QRect() : QRect(l.pos, img.size());
        const Mask mask = rec.section == 3 ? Mask() : maskOf(l, page);
        // каналы: прозрачность, R, G, B (+ маска)
        QList<QPair<int, QByteArray>> channels;
        const int order[4] = {3, 0, 1, 2};
        const int ids[4] = {-1, 0, 1, 2};
        for (int c = 0; c < 4; ++c)
            channels << qMakePair(ids[c], img.isNull() ? emptyChannel()
                                                        : packChannel(img.constBits(), img.width(), img.height(), img.bytesPerLine(), 4, order[c]));
        if (mask.present)
            channels << qMakePair(-2, packChannel(mask.image.constBits(), mask.image.width(), mask.image.height(), mask.image.bytesPerLine(), 1, 0));

        o.i32(rect.isNull() ? 0 : rect.top());
        o.i32(rect.isNull() ? 0 : rect.left());
        o.i32(rect.isNull() ? 0 : rect.top() + rect.height());
        o.i32(rect.isNull() ? 0 : rect.left() + rect.width());
        o.u16(quint16(channels.size()));
        for (const auto &ch : std::as_const(channels)) {
            o.i16(qint16(ch.first));
            o.u32(quint32(ch.second.size()));
            channelData << ch.second;
        }
        o.raw("8BIM", 4);
        const bool pass = rec.section == 1 && l.passThrough;
        const QByteArray key = rec.section == 3 ? QByteArray("norm") : pass ? QByteArray("pass") : Blend::psdKey(l.blend);
        o.raw(key.constData(), 4);
        o.u8(rec.section == 3 ? 255 : quint8(qBound(0, int(std::lround(l.opacity * 255.0f)), 255)));
        o.u8(rec.section != 3 && l.clip ? 1 : 0);
        quint8 flags = 0x08;                       // «в следующем бите — правда»
        if (rec.section != 3 && !l.visible)
            flags |= 0x02;                         // слой скрыт
        if (group)
            flags |= 0x10;                         // точек у слоя нет
        o.u8(flags);
        o.u8(0);
        const qsizetype extraAt = o.d.size();
        o.u32(0);
        // маска
        if (mask.present) {
            o.u32(20);
            o.i32(mask.rect.top());
            o.i32(mask.rect.left());
            o.i32(mask.rect.top() + mask.rect.height());
            o.i32(mask.rect.left() + mask.rect.width());
            o.u8(mask.outside);
            o.u8(mask.disabled ? 0x02 : 0x00);
            o.zeros(2);
        } else {
            o.u32(0);
        }
        // диапазоны смешивания: всё целиком (серый и четыре канала)
        o.u32(40);
        for (int i = 0; i < 10; ++i) {
            o.u8(0);
            o.u8(0);
            o.u8(255);
            o.u8(255);
        }
        const QString name = rec.section == 3 ? QStringLiteral("</Layer group>") : l.name.isEmpty() ? l.id : l.name;
        o.raw(pascalName(name));
        block(o, "luni", unicodeName(name));
        if (rec.section == 0 && l.kind == Layer::Kind::Adjustment)
            adjustBlocks(o, l.adjust);
        if (group) {
            Out s;
            s.u32(quint32(rec.section));
            s.raw("8BIM", 4);
            s.raw(key.constData(), 4);
            block(o, "lsct", s.d);
        }
        o.setU32(extraAt, quint32(o.d.size() - extraAt - 4));
    }
    for (const QByteArray &c : std::as_const(channelData))
        o.raw(c);
    while ((o.d.size() - infoAt - 4) % 4)
        o.u8(0);
    o.setU32(infoAt, quint32(o.d.size() - infoAt - 4));
    o.u32(0); // общей маски слоёв нет
    o.setU32(sectionAt, quint32(o.d.size() - sectionAt - 4));

    // ---- Готовая картинка целиком ----
    {
        QImage flat(page, QImage::Format_RGB888);
        flat.fill(Qt::white);
        const QImage src = composite.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < page.height(); ++y) {
            const uchar *s = src.constScanLine(y);
            uchar *d = flat.scanLine(y);
            for (int x = 0; x < page.width(); ++x, s += 4, d += 3) {
                const int a = s[3];
                d[0] = uchar((s[0] * a + 255 * (255 - a) + 127) / 255);
                d[1] = uchar((s[1] * a + 255 * (255 - a) + 127) / 255);
                d[2] = uchar((s[2] * a + 255 * (255 - a) + 127) / 255);
            }
        }
        o.u16(1);
        QList<QByteArray> packed;
        for (int c = 0; c < 3; ++c)
            packed << packChannel(flat.constBits(), flat.width(), flat.height(), flat.bytesPerLine(), 3, c);
        // у готовой картинки сначала длины строк всех каналов, потом сами строки
        for (const QByteArray &p : std::as_const(packed))
            o.raw(p.mid(2, page.height() * 2));
        for (const QByteArray &p : std::as_const(packed))
            o.raw(p.mid(2 + page.height() * 2));
    }
    if (quint64(o.d.size()) > 0x7FFFFFFFull)
        return fail(QStringLiteral("PSD получился больше 2 ГБ — в этот формат не помещается"));
    return o.d;
}
}
