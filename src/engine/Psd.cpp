#include "Psd.h"
#include "Effects.h"
#include <QRect>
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
    const bool fx = Effects::anyEffects(source);
    const std::vector<Layer> expanded = fx ? Effects::expandAll(source) : std::vector<Layer>();
    const std::vector<Layer> &layers = fx ? expanded : source;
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
