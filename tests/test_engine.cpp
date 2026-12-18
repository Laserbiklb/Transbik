#include "engine/Blend.h"
#include "engine/Compositor.h"
#include "engine/PageDoc.h"
#include "engine/Export.h"
#include "engine/Release.h"
#include "engine/Psd.h"
#include "engine/Watermark.h"
#include "engine/Font.h"
#include "engine/Typeset.h"
#include "engine/Effects.h"
#include "engine/Adjust.h"
#include "engine/Filters.h"
#include "engine/Transform.h"
#include "engine/LayerTransform.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QBuffer>
#include <QCryptographicHash>
#include <QImageWriter>
#include <QMutex>
#include <QPainter>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include "core/Project.h"
#include "engine/Numbered.h"
#include "engine/CvLike.h"
#include "engine/Clean.h"
#include "engine/Parse.h"
#include "engine/Insert.h"
#include "engine/Lama.h"
#include "engine/Brush.h"
#include "engine/Sam.h"
#include "engine/QwenPlan.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QtTest>

using Blend::Mode;

namespace {
QImage solid(int w, int h, QColor c) {
    QImage img(w, h, QImage::Format_RGBA8888);
    img.fill(c);
    return img;
}
Layer raster(const QString &id, QImage img, QPoint pos = {}) {
    Layer l;
    l.id = id;
    l.image = std::move(img);
    l.pos = pos;
    return l;
}
// Кусок эффектов на пустом листе размером с картинку слоя (кусок занимает только видимую часть слоя)
QImage onCanvas(const Effects::Piece &p, QSize size) {
    QImage out(size, QImage::Format_RGBA8888);
    out.fill(Qt::transparent);
    for (int y = 0; y < p.image.height(); ++y) {
        const int ty = y + p.pos.y();
        if (ty < 0 || ty >= size.height())
            continue;
        const int x0 = qMax(0, -p.pos.x()), x1 = qMin(p.image.width(), size.width() - p.pos.x());
        if (x1 > x0)
            memcpy(out.scanLine(ty) + size_t(x0 + p.pos.x()) * 4, p.image.constScanLine(y) + size_t(x0) * 4, size_t(x1 - x0) * 4);
    }
    return out;
}
const int kFxPsdTolerance = 2;  // насколько PSD с эффектами в Photoshop может отличаться от нашей картинки, из 255
const int kAdjustTolerance = 1; // насколько корректирующие слои могут отличаться от Photoshop, из 255
QColor at(const QImage &img, int x, int y) { return img.pixelColor(x, y); }
bool near(QColor a, int r, int g, int b, int al, int tol = 1) {
    return qAbs(a.red() - r) <= tol && qAbs(a.green() - g) <= tol && qAbs(a.blue() - b) <= tol && qAbs(a.alpha() - al) <= tol;
}
#define NEAR(color, r, g, b, a) \
    QVERIFY2(near(color, r, g, b, a), qPrintable(QString("получилось %1 %2 %3 %4").arg((color).red()).arg((color).green()).arg((color).blue()).arg((color).alpha())))
bool feq(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }
// Пробная «страница комикса»: градиент, цветные пятна с чёрной обводкой, красный и чёрный текст
QImage comicPage(int w = 1200, int h = 1800) {
    QImage img(w, h, QImage::Format_RGB888);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, w, h);
    g.setColorAt(0, QColor(80, 160, 240));
    g.setColorAt(1, QColor(250, 200, 150));
    p.fillRect(0, 0, w, h / 2, g);
    QRandomGenerator r(7);
    for (int i = 0; i < 300; ++i) {
        p.setBrush(QColor(r.bounded(256), r.bounded(256), r.bounded(256)));
        p.setPen(QPen(Qt::black, 3));
        p.drawEllipse(QPoint(r.bounded(w), r.bounded(h)), r.bounded(10, 90), r.bounded(10, 60));
    }
    QFont f;
    f.setPixelSize(30);
    p.setFont(f);
    for (int i = 0; i < 30; ++i) {
        p.setPen(i % 2 ? Qt::red : Qt::black);
        p.drawText(40, 60 + i * 55, QStringLiteral("Съешь ещё этих мягких булок 1234567890 ABCDEFG"));
    }
    return img;
}
// Разбор JPG: прогрессивный ли и какая цветность (множители первой составляющей)
struct JpgInfo { bool progressive = false; int h = 0, v = 0; bool icc = false; };
JpgInfo jpgInfo(const QByteArray &d) {
    JpgInfo info;
    int i = 2;
    while (i + 4 < d.size() && uchar(d[i]) == 0xFF) {
        const int marker = uchar(d[i + 1]), len = (uchar(d[i + 2]) << 8) | uchar(d[i + 3]);
        if (marker == 0xC0 || marker == 0xC2) {
            info.progressive = marker == 0xC2;
            info.h = uchar(d[i + 11]) >> 4;
            info.v = uchar(d[i + 11]) & 15;
        }
        if (marker == 0xE2 && d.mid(i + 4, 11) == QByteArray("ICC_PROFILE"))
            info.icc = true;
        if (marker == 0xDA)
            break;
        i += 2 + len;
    }
    return info;
}
// Пробная стопка слоёв для PSD: все режимы наложения, обтравка, маски, скрытый слой, группы
// Корректирующие слои всех видов с разными непрозрачностью, маской, наложением — для проверки записи в PSD
std::vector<Layer> adjustSamples() {
    std::vector<Layer> out;
    using P = Adjust::Params;
    auto adj = [](const QString &id, const QString &name, P::Type type) {
        Layer l;
        l.kind = Layer::Kind::Adjustment;
        l.id = id;
        l.name = name;
        l.adjust.type = type;
        return l;
    };
    Layer a = adj("adj-levels", QStringLiteral("Уровни"), P::Type::Levels);
    a.adjust.levels[0] = {12, 240, 1.25, 4, 250};
    a.adjust.levels[2] = {0, 200, 0.8, 0, 255};
    a.opacity = 0.5f;
    out.push_back(a);
    a = adj("adj-curves", QStringLiteral("Кривые"), P::Type::Curves);
    a.adjust.curves[0] = {QPointF(0, 0), QPointF(70, 60), QPointF(180, 200), QPointF(255, 255)};
    a.adjust.curves[3] = {QPointF(0, 10), QPointF(255, 240)};
    a.mask = QImage(200, 100, QImage::Format_Grayscale8);
    a.mask.fill(255);
    a.maskPos = QPoint(300, 200);
    a.maskOutside = 0;
    out.push_back(a);
    a = adj("adj-hue", QStringLiteral("Цветовой тон / насыщенность"), P::Type::HueSaturation);
    a.adjust.hue = 20;
    a.adjust.saturation = 15;
    a.adjust.lightness = -5;
    a.opacity = 0.4f;
    out.push_back(a);
    a = adj("adj-tint", QStringLiteral("Тонирование"), P::Type::HueSaturation);
    a.adjust.colorize = true;
    a.adjust.hue = 215;
    a.adjust.saturation = 30;
    a.adjust.lightness = 5;
    a.visible = false;
    out.push_back(a);
    a = adj("adj-balance", QStringLiteral("Цветовой баланс"), P::Type::ColorBalance);
    a.adjust.balance = {{{-10, 0, 15}, {5, -8, 12}, {10, 0, -6}}};
    a.blend = Blend::Mode::SoftLight;
    out.push_back(a);
    a = adj("adj-bw", QStringLiteral("Чёрно-белое"), P::Type::BlackWhite);
    a.adjust.bwReds = 55;
    a.adjust.bwBlues = 10;
    a.opacity = 0.3f;
    out.push_back(a);
    a = adj("adj-invert", QStringLiteral("Инверсия"), P::Type::Invert);
    a.visible = false;
    out.push_back(a);
    a = adj("adj-bright", QStringLiteral("Яркость / контраст"), P::Type::BrightnessContrast);
    a.adjust.brightness = 12;
    a.adjust.contrast = 18;
    out.push_back(a);
    return out;
}

std::vector<Layer> psdStack(QSize page) {
    auto pattern = [](int w, int h, int k, int alpha) {
        QImage img(w, h, QImage::Format_RGBA8888);
        for (int y = 0; y < h; ++y) {
            uchar *p = img.scanLine(y);
            for (int x = 0; x < w; ++x, p += 4) {
                p[0] = uchar((x * 3 + k * 60) % 256);
                p[1] = uchar((y * 2 + x / 5 * k) % 256);
                p[2] = uchar(((x + y) * 2 + k * 90) % 256);
                p[3] = uchar(alpha);
            }
        }
        return img;
    };
    std::vector<Layer> stack;
    Layer base = raster("base", pattern(page.width(), page.height(), 1, 255));
    base.name = QStringLiteral("Чистая страница");
    stack.push_back(base);
    for (int m = 0; m < 27; ++m) {
        Layer l = raster(QStringLiteral("mode-%1").arg(m), pattern(60, 50, m + 2, m % 3 == 0 ? 170 : 255), QPoint(10 + (m % 9) * 66, 10 + (m / 9) * 56));
        l.name = Blend::name(Blend::Mode(m));
        l.blend = Blend::Mode(m);
        l.opacity = m % 4 == 1 ? 0.6f : 1.0f;
        stack.push_back(l);
    }
    Layer clipBase = raster("clip-base", pattern(120, 80, 5, 255), QPoint(20, 190));
    clipBase.name = QStringLiteral("Основа обтравки");
    stack.push_back(clipBase);
    Layer clipped = raster("clipped", pattern(page.width(), page.height(), 6, 200));
    clipped.name = QStringLiteral("Обтравка");
    clipped.clip = true;
    clipped.blend = Blend::Mode::Multiply;
    stack.push_back(clipped);
    Layer masked = raster("masked", pattern(200, 100, 7, 255), QPoint(160, 180));
    masked.name = QStringLiteral("С маской");
    masked.mask = QImage(100, 60, QImage::Format_Grayscale8);
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 100; ++x)
            masked.mask.scanLine(y)[x] = uchar((x * 2 + y) % 256);
    masked.maskPos = QPoint(200, 200);
    masked.maskOutside = 0;
    stack.push_back(masked);
    Layer soft = raster("soft", pattern(150, 90, 8, 255), QPoint(380, 185));
    soft.name = QStringLiteral("Маска с серым снаружи");
    soft.mask = masked.mask;
    soft.maskPos = QPoint(400, 200);
    soft.maskOutside = 90;
    stack.push_back(soft);
    Layer hidden = raster("hidden", pattern(page.width(), 40, 9, 255), QPoint(0, 120));
    hidden.name = QStringLiteral("Спрятанная картинка");
    hidden.visible = false;
    stack.push_back(hidden);
    Layer outside = raster("outside", pattern(120, 120, 10, 220), QPoint(page.width() - 60, page.height() - 50));
    outside.name = QStringLiteral("Выходит за край");
    outside.blend = Blend::Mode::Screen;
    stack.push_back(outside);
    Layer through;
    through.kind = Layer::Kind::Group;
    through.id = "g-pass";
    through.name = QStringLiteral("Группа сквозная");
    through.passThrough = true;
    Layer g1 = raster("g1", pattern(90, 60, 11, 255), QPoint(30, 290));
    g1.name = "g1";
    g1.blend = Blend::Mode::Overlay;
    Layer g2 = raster("g2", pattern(90, 60, 12, 160), QPoint(70, 310));
    g2.name = "g2";
    g2.blend = Blend::Mode::Difference;
    through.children = {g1, g2};
    stack.push_back(through);
    Layer solidGroup;
    solidGroup.kind = Layer::Kind::Group;
    solidGroup.id = "g-norm";
    solidGroup.name = QStringLiteral("Группа обычная");
    solidGroup.passThrough = false;
    solidGroup.blend = Blend::Mode::Multiply;
    solidGroup.opacity = 0.7f;
    Layer g3 = raster("g3", pattern(110, 70, 13, 255), QPoint(240, 290));
    g3.name = "g3";
    Layer g4 = raster("g4", pattern(110, 70, 14, 200), QPoint(290, 310));
    g4.name = "g4";
    g4.blend = Blend::Mode::Screen;
    solidGroup.children = {g3, g4};
    stack.push_back(solidGroup);
    return stack;
}
// Эталонные случаи раскладки из старого typeset.py (tools/old_layout_gen.py): сколько сверено и что не совпало
struct GoldenResult { int checked = 0, bad = 0, skipped = 0; QStringList notes; };
GoldenResult runGolden(const QString &dir, const QString &fontDir) {
    GoldenResult res;
    QFile jf(dir + "/cases.json"), mf(dir + "/masks.bin");
    if (!jf.open(QIODevice::ReadOnly) || !mf.open(QIODevice::ReadOnly)) {
        res.notes << "нет файлов эталона в " + dir;
        res.bad = 1;
        return res;
    }
    const QByteArray mb = mf.readAll();
    auto u32 = [&](qsizetype at) { return quint32(uchar(mb[at])) | (quint32(uchar(mb[at + 1])) << 8) | (quint32(uchar(mb[at + 2])) << 16) | (quint32(uchar(mb[at + 3])) << 24); };
    std::vector<Typeset::Mask> masks;
    qsizetype at = 4;
    for (quint32 i = 0, n = u32(0); i < n; ++i) {
        Typeset::Mask m;
        m.h = int(u32(at));
        m.w = int(u32(at + 4));
        at += 8;
        const int rowBytes = (m.w + 7) / 8;
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = (uchar(mb[at + qsizetype(y) * rowBytes + x / 8]) >> (7 - x % 8)) & 1;
        at += qsizetype(rowBytes) * m.h;
        masks.push_back(std::move(m));
    }
    const QJsonObject root = QJsonDocument::fromJson(jf.readAll()).object();
    auto geomOf = [](const QJsonObject &g) {
        Typeset::Geom o;
        o.cx = g["cx"].toDouble();
        o.cy = g["cy"].toDouble();
        o.w = g["w"].toDouble();
        o.h = g["h"].toDouble();
        o.cap = g["cap"].toDouble();
        o.hasSpacing = g.contains("spacing");
        o.spacing = g["spacing"].toDouble(1.25);
        o.align = g["align"].toString("center");
        o.nLines = g["n_lines"].toInt();
        o.vertical = g["vertical"].toBool();
        o.maxW = g["max_w"].toDouble();
        o.maxH = g["max_h"].toDouble();
        return o;
    };
    auto note = [&](int i, const QString &what) {
        ++res.bad;
        if (res.notes.size() < 8)
            res.notes << QString("случай %1: %2").arg(i).arg(what);
    };
    const QJsonArray cases = root["cases"].toArray();
    for (int i = 0; i < cases.size(); ++i) {
        const QJsonObject c = cases[i].toObject();
        const QString path = fontDir + "/" + c["font"].toString();
        if (!QFile::exists(path)) {
            ++res.skipped;
            continue;
        }
        const Typeset::Geom geom = geomOf(c["geom"].toObject());
        const QString kind = c["kind"].toString();
        std::optional<Typeset::Layout> lay;
        if (kind == "box") {
            lay = Typeset::layoutBox(c["text"].toString(), path, geom, c["scale"].toDouble(1.0), c["stroke"].toDouble(), c["manual"].toBool());
        } else if (kind == "fixed") {
            QStringList lines;
            for (const QJsonValue &v : c["lines"].toArray())
                lines << v.toString();
            std::optional<QPointF> center;
            if (c["center"].isArray())
                center = QPointF(c["center"].toArray()[0].toDouble(), c["center"].toArray()[1].toDouble());
            lay = Typeset::layoutFixed(lines, path, geom, center, c["mask"].isNull() ? nullptr : &masks[size_t(c["mask"].toInt())], c["stroke"].toDouble(), c["manual"].toBool());
        } else {
            QList<QPointF> centers;
            for (const QJsonValue &v : c["centers"].toArray())
                centers << QPointF(v.toArray()[0].toDouble(), v.toArray()[1].toDouble());
            lay = Typeset::layoutShape(c["text"].toString(), path, geom, masks[size_t(c["mask"].toInt())], c["bubble"].toBool(), c["shared"].toBool(),
                                       c["stroke"].toDouble(), c["manual"].toBool(), centers);
        }
        ++res.checked;
        const QJsonValue outV = c["out"];
        if (outV.isNull() != !lay.has_value()) {
            note(i, kind + (lay ? ": у нас раскладка есть, у старого нет" : ": у старого раскладка есть, у нас нет"));
            continue;
        }
        if (!lay)
            continue;
        const QJsonObject out = outV.toObject();
        QStringList want;
        for (const QJsonValue &v : out["lines"].toArray())
            want << v.toString();
        if (lay->font->size() != out["size"].toInt()) {
            note(i, QString("%1: размер %2, у старого %3").arg(kind).arg(lay->font->size()).arg(out["size"].toInt()));
            continue;
        }
        if (lay->lines != want) {
            note(i, QString("%1: строки «%2», у старого «%3»").arg(kind, lay->lines.join(" / "), want.join(" / ")));
            continue;
        }
        if (qAbs(lay->pitch - out["pitch"].toDouble()) > 1e-9 || qAbs(lay->cap - out["cap"].toDouble()) > 1e-9 || qAbs(lay->shrink - out["shrink"].toDouble()) > 1e-9) {
            note(i, kind + ": шаг строк, высота букв или уменьшение не совпали");
            continue;
        }
        if (kind == "shape" && (lay->hyph != out["hyph"].toInt() || lay->orph != out["orph"].toInt() || lay->nat != out["nat"].toInt())) {
            note(i, "shape: счётчики переносов не совпали");
            continue;
        }
        const bool wantCenter = out["center"].isArray();
        if (wantCenter != lay->center.has_value()
            || (wantCenter && (qAbs(lay->center->x() - out["center"].toArray()[0].toDouble()) > 1e-9 || qAbs(lay->center->y() - out["center"].toArray()[1].toDouble()) > 1e-9)))
            note(i, kind + ": место (центр) не совпало");
    }
    // расстояние до края — как в OpenCV
    for (const QJsonValue &v : root["dt"].toArray()) {
        const QJsonObject d = v.toObject();
        const Typeset::Mask &m = masks[size_t(d["mask"].toInt())];
        const std::vector<float> dt = Typeset::distance(m);
        size_t arg = 0;
        double sum = 0;
        for (size_t k = 0; k < dt.size(); ++k) {
            sum += dt[k];
            if (dt[k] > dt[arg])
                arg = k;
        }
        ++res.checked;
        bool ok = qAbs(double(dt[arg]) - d["max"].toDouble()) < 1e-4 && int(arg / size_t(m.w)) == d["fy"].toInt() && int(arg % size_t(m.w)) == d["fx"].toInt()
                  && qAbs(sum - d["sum"].toDouble()) < 1e-3 * qMax(1.0, d["sum"].toDouble());
        for (const QJsonValue &pv : d["probe"].toArray())
            ok = ok && qAbs(double(dt[size_t(pv.toArray()[0].toInt()) * m.w + pv.toArray()[1].toInt()]) - pv.toArray()[2].toDouble()) < 1e-4;
        if (!ok)
            note(-1, QString("расстояние до края: маска %1 не совпала с OpenCV").arg(d["mask"].toInt()));
    }
    // кирпичики
    const QJsonObject bricks = root["bricks"].toObject();
    const QJsonObject hy = bricks["hyphen"].toObject();
    for (auto it = hy.begin(); it != hy.end(); ++it) {
        QList<int> want;
        for (const QJsonValue &v : it.value().toArray())
            want << v.toInt();
        ++res.checked;
        if (Typeset::hyphenPoints(it.key()) != want)
            note(-1, "переносы в слове «" + it.key() + "»");
    }
    for (const char *key : {"pieces", "pieces_plain"}) {
        const QJsonObject ps = bricks[key].toObject();
        for (auto it = ps.begin(); it != ps.end(); ++it) {
            const QList<Typeset::Piece> got = QByteArray(key) == "pieces" ? Typeset::makePieces(it.key(), true) : Typeset::pieces(it.key());
            const QJsonArray want = it.value().toArray();
            ++res.checked;
            bool ok = got.size() == want.size();
            for (int k = 0; ok && k < got.size(); ++k) {
                const QJsonArray w = want[k].toArray();
                ok = got[k].text == w[0].toString() && got[k].space == w[1].toBool() && (w.size() < 3 || got[k].soft == w[2].toBool());
            }
            if (!ok)
                note(-1, QString("куски текста (%1) «%2»").arg(key, it.key()));
        }
    }
    return res;
}
// Эталон подготовки текста и пометок (tools/old_text_gen.py)
GoldenResult runTextGolden(const QString &file, const QString &fontDir, const QString &ownDir) {
    GoldenResult res;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        res.bad = 1;
        res.notes << "нет файла " + file;
        return res;
    }
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    auto note = [&](const QString &what) {
        ++res.bad;
        if (res.notes.size() < 8)
            res.notes << what;
    };
    for (const QJsonValue &v : root["marks"].toArray()) {
        const QJsonObject c = v.toObject();
        const Typeset::Marked m = Typeset::markStyles(c["text"].toString());
        ++res.checked;
        QStringList colors;
        for (const QJsonValue &x : c["colors"].toArray())
            colors << x.toString();
        bool ok = m.text == c["marked"].toString() && m.colors == colors && m.letters.size() == c["letters"].toArray().size()
                  && Typeset::plain(c["text"].toString()) == c["plain"].toString();
        for (int k = 0; ok && k < m.letters.size(); ++k) {
            const QJsonArray l = c["letters"].toArray()[k].toArray();
            ok = m.letters[k].sizePercent == l[0].toDouble() && m.letters[k].angle == l[1].toDouble() && m.letters[k].shiftPx == l[2].toDouble();
        }
        if (!ok)
            note("пометки: «" + c["text"].toString() + "»");
    }
    for (const QJsonValue &v : root["glyphs"].toArray()) {
        const QJsonObject c = v.toObject();
        const QString path = (c["own"].toBool() ? ownDir : fontDir) + "/" + c["font"].toString();
        if (!QFile::exists(path)) {
            ++res.skipped;
            continue;
        }
        const auto font = fontAt(path, 48);
        const QJsonObject has = c["has"].toObject();
        for (auto it = has.begin(); it != has.end(); ++it) {
            ++res.checked;
            const QList<uint> u = it.key().toUcs4();
            if (font->draws(u.first()) != it.value().toBool())
                note(QString("%1: знак «%2» (U+%3): у нас %4").arg(c["font"].toString(), it.key()).arg(u.first(), 4, 16, QLatin1Char('0')).arg(font->draws(u.first()) ? "есть" : "нет"));
        }
    }
    for (const QJsonValue &v : root["prepare"].toArray()) {
        const QJsonObject c = v.toObject();
        const QString path = (c["own"].toBool() ? ownDir : fontDir) + "/" + c["font"].toString();
        if (!QFile::exists(path)) {
            ++res.skipped;
            continue;
        }
        const Typeset::Prepared p = Typeset::prepareText(c["text"].toString(), path, c["upper"].toBool());
        QStringList missing;
        for (const QJsonValue &x : c["missing"].toArray())
            missing << x.toString();
        ++res.checked;
        if (p.text != c["out"].toString() || p.missing != missing)
            note(QString("%1 %2: «%3» → «%4», у старого «%5»").arg(c["font"].toString(), c["upper"].toBool() ? "заглавными" : "как есть", c["text"].toString(), p.text, c["out"].toString()));
    }
    return res;
}
// Эталон рисования строки (tools/old_draw_gen.py): картинка должна совпасть с Pillow точка в точку
GoldenResult runDrawGolden(const QString &file, const QString &fontDir, const QString &ownDir, const QString &dumpDir = {}) {
    GoldenResult res;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        res.bad = 1;
        res.notes << "нет файла " + file;
        return res;
    }
    const QJsonArray cases = QJsonDocument::fromJson(f.readAll()).array();
    for (int i = 0; i < cases.size(); ++i) {
        const QJsonObject c = cases[i].toObject();
        const QString path = (c["own"].toBool() ? ownDir : fontDir) + "/" + c["font"].toString();
        if (!QFile::exists(path)) {
            ++res.skipped;
            continue;
        }
        const auto font = fontAt(path, c["size"].toInt());
        QImage layer(c["w"].toInt(), c["h"].toInt(), QImage::Format_RGBA8888);
        layer.fill(Qt::transparent);
        const QPointF at(c["x"].toDouble(), c["y"].toDouble());
        if (c["stroke"].toInt() > 0)
            drawText(layer, at, c["text"].toString(), *font, QColor(c["stroke_fill"].toString()), c["anchor"].toString(), c["stroke"].toInt());
        drawText(layer, at, c["text"].toString(), *font, QColor(c["fill"].toString()), c["anchor"].toString());
        QCryptographicHash h(QCryptographicHash::Sha1);
        for (int y = 0; y < layer.height(); ++y)
            h.addData(QByteArrayView(reinterpret_cast<const char *>(layer.constScanLine(y)), layer.width() * 4));
        ++res.checked;
        if (h.result().toHex() != c["sha1"].toString().toLatin1()) {
            ++res.bad;
            qint64 ink = 0;
            for (int y = 0; y < layer.height(); ++y)
                for (int x = 0; x < layer.width(); ++x)
                    ink += layer.constScanLine(y)[x * 4 + 3];
            if (res.notes.size() < 8)
                res.notes << QString("случай %1: %2 %3 «%4» привязка %5 обводка %6 — краски %7, у Pillow %8").arg(i).arg(c["font"].toString()).arg(c["size"].toInt())
                                 .arg(c["text"].toString(), c["anchor"].toString()).arg(c["stroke"].toInt()).arg(ink).arg(qint64(c["ink"].toDouble()));
            if (!dumpDir.isEmpty()) {
                QDir().mkpath(dumpDir);
                layer.save(QString("%1/%2.png").arg(dumpDir).arg(i));
            }
        }
    }
    return res;
}
// Эталон готового слоя фразы (tools/old_render_gen.py)
struct RenderGolden { int checked = 0, exact = 0, approx = 0, bad = 0, skipped = 0; QStringList notes; };
RenderGolden runRenderGolden(const QString &dir, const QString &fontDir, const QString &ownDir, const QString &dumpDir = {}) {
    RenderGolden res;
    QFile jf(dir + "/cases.json"), mf(dir + "/masks.bin");
    if (!jf.open(QIODevice::ReadOnly) || !mf.open(QIODevice::ReadOnly)) {
        res.bad = 1;
        res.notes << "нет файлов эталона в " + dir;
        return res;
    }
    const QByteArray mb = mf.readAll();
    auto u32 = [&](qsizetype at) { return quint32(uchar(mb[at])) | (quint32(uchar(mb[at + 1])) << 8) | (quint32(uchar(mb[at + 2])) << 16) | (quint32(uchar(mb[at + 3])) << 24); };
    std::vector<Typeset::Mask> masks;
    qsizetype at = 4;
    for (quint32 i = 0, n = u32(0); i < n; ++i) {
        Typeset::Mask m;
        m.h = int(u32(at));
        m.w = int(u32(at + 4));
        at += 8;
        const int rowBytes = (m.w + 7) / 8;
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = (uchar(mb[at + qsizetype(y) * rowBytes + x / 8]) >> (7 - x % 8)) & 1;
        at += qsizetype(rowBytes) * m.h;
        masks.push_back(std::move(m));
    }
    const QJsonArray cases = QJsonDocument::fromJson(jf.readAll()).array();
    for (int i = 0; i < cases.size(); ++i) {
        const QJsonObject c = cases[i].toObject();
        const QString path = (c["own"].toBool() ? ownDir : fontDir) + "/" + c["font"].toString();
        if (!QFile::exists(path)) {
            ++res.skipped;
            continue;
        }
        const QJsonObject g = c["geom"].toObject(), st = c["style"].toObject();
        Typeset::Geom geom;
        geom.cx = g["cx"].toDouble();
        geom.cy = g["cy"].toDouble();
        geom.w = g["w"].toDouble();
        geom.h = g["h"].toDouble();
        geom.cap = g["cap"].toDouble();
        geom.hasSpacing = g.contains("spacing");
        geom.spacing = g["spacing"].toDouble(1.25);
        geom.align = g["align"].toString("center");
        geom.nLines = g["n_lines"].toInt();
        geom.vertical = g["vertical"].toBool();
        geom.maxW = g["max_w"].toDouble();
        geom.maxH = g["max_h"].toDouble();
        geom.angle = g["angle"].toDouble();
        geom.flatMarks = g["flat_marks"].toBool();
        Typeset::Style style;
        style.fill = st["fill"].toString("#000000");
        style.stroke = st["stroke"].toString();
        style.strokeW = st["stroke_w"].toDouble();
        style.strokeManual = st["stroke_manual"].toBool();
        const Typeset::Rendered r = Typeset::render(c["text"].toString(), path, geom, style, QPoint(c["origin"].toArray()[0].toInt(), c["origin"].toArray()[1].toInt()),
                                                    c["mask"].isNull() ? nullptr : &masks[size_t(c["mask"].toInt())], c["bubble"].toBool(), c["shared"].toBool(), {}, c["bold_all"].toBool());
        ++res.checked;
        QStringList rows;
        for (const QJsonValue &v : c["rows"].toArray())
            rows << v.toString();
        QCryptographicHash h(QCryptographicHash::Sha1);
        for (int y = 0; y < r.layer.height(); ++y)
            h.addData(QByteArrayView(reinterpret_cast<const char *>(r.layer.constScanLine(y)), r.layer.width() * 4));
        const bool place = r.left == c["left"].toInt() && r.top == c["top"].toInt() && r.layer.width() == c["w"].toInt() && r.layer.height() == c["h"].toInt()
                           && r.size == c["size"].toInt() && r.lines == rows && r.strokeW == c["stroke_w"].toInt();
        const bool same = h.result().toHex() == c["sha1"].toString().toLatin1();
        if (place && same) {
            ++res.exact;
        } else if (place && r.approx) {
            ++res.approx; // волнистая черта линией: место и размер те же, точки самой черты свои
            if (!dumpDir.isEmpty()) {
                QDir().mkpath(dumpDir + "/approx");
                r.layer.save(QString("%1/approx/%2.png").arg(dumpDir).arg(i));
            }
        } else {
            ++res.bad;
            if (res.notes.size() < 10)
                res.notes << QString("случай %1: %2 «%3» наклон %4 — %5").arg(i).arg(c["font"].toString(), c["text"].toString()).arg(geom.angle)
                                 .arg(place ? "место и размер те же, точки отличаются"
                                            : QString("место %1,%2 размер слоя %3×%4 шрифт %5 обводка %6; у старого %7,%8 %9×%10 шрифт %11 обводка %12")
                                                  .arg(r.left).arg(r.top).arg(r.layer.width()).arg(r.layer.height()).arg(r.size).arg(r.strokeW)
                                                  .arg(c["left"].toInt()).arg(c["top"].toInt()).arg(c["w"].toInt()).arg(c["h"].toInt()).arg(c["size"].toInt()).arg(c["stroke_w"].toInt()));
            if (!dumpDir.isEmpty()) {
                QDir().mkpath(dumpDir);
                r.layer.save(QString("%1/%2.png").arg(dumpDir).arg(i));
            }
        }
    }
    return res;
}
std::vector<Typeset::Mask> readMasks(const QString &file) {
    std::vector<Typeset::Mask> masks;
    QFile mf(file);
    if (!mf.open(QIODevice::ReadOnly))
        return masks;
    const QByteArray mb = mf.readAll();
    auto u32 = [&](qsizetype at) { return quint32(uchar(mb[at])) | (quint32(uchar(mb[at + 1])) << 8) | (quint32(uchar(mb[at + 2])) << 16) | (quint32(uchar(mb[at + 3])) << 24); };
    qsizetype at = 4;
    for (quint32 i = 0, n = u32(0); i < n; ++i) {
        Typeset::Mask m;
        m.h = int(u32(at));
        m.w = int(u32(at + 4));
        at += 8;
        const int rowBytes = (m.w + 7) / 8;
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = (uchar(mb[at + qsizetype(y) * rowBytes + x / 8]) >> (7 - x % 8)) & 1;
        at += qsizetype(rowBytes) * m.h;
        masks.push_back(std::move(m));
    }
    return masks;
}
const QStringList kBubbleTexts{"ПРИВЕТ!", "ЧТО?", "Я НЕ ЗНАЮ, ЧТО ТЕБЕ СКАЗАТЬ.", "ЭТО БЫЛО НЕВЕРОЯТНО! ДАВАЙ ПОВТОРИМ КАК-НИБУДЬ ЕЩЁ РАЗ.",
                               "А Я ВОТ ДУМАЮ, ЧТО МЫ ЗРЯ СЮДА ПРИШЛИ", "ВА-А-АУ! ЭТО МОРЕ!", "ОНО ТАКОЕ СИНЕЕ!", "КАКАЯ КРАСОТА",
                               "И ЧТО МЫ БУДЕМ ДЕЛАТЬ ДАЛЬШЕ, ЕСЛИ НИКТО НЕ ПРИДЁТ ДО САМОГО ВЕЧЕРА?", "ТЫ ЭТО ВИДЕЛ? ВОТ ЭТО ДА!", "НЕТ",
                               "ПОДОЖДИ МИНУТКУ, Я СЕЙЧАС ВЕРНУСЬ И ВСЁ ОБЪЯСНЮ", "ДОСТОПРИМЕЧАТЕЛЬНОСТИ ЗДЕСЬ ПРОСТО ВОСХИТИТЕЛЬНЫЕ"};
QImage decoded(const QByteArray &d) {
    QImage img;
    img.loadFromData(d);
    return img;
}

}

// Трансформация: мелкая клетка при уменьшении — ровный серый с отклонением не больше kTransformMoire; полоски в одну
// точку при небольшом уменьшении — волна не выше kTransformWave; сетка против той же матрицы — до kTransformMeshVsMatrix
// у края при уменьшении и до kTransformMeshExact без уменьшения — это только сам край (у сетки он считается
// 16 ступенями, у матрицы 64), в среднем отличие меньше 0,05
constexpr int kTransformMoire = 4, kTransformWave = 14, kTransformMeshVsMatrix = 36, kTransformMeshExact = 28; // временно: сначала смотрю числа
// Размытие против Photoshop, отличие из 255
constexpr int kBlurTolerance = 3, kBlurLayerTolerance = 3, kBlurBigLineTolerance = 3; // радиусы от 3 и слой с прозрачностью
constexpr int kBlurSmallTolerance = 1;   // радиусы до 2: наборы весов Photoshop — совпадает
constexpr int kBlurMiddleTolerance = 11; // от 2,1 до 2,9 Photoshop считает ступенями (2,1 = 2,2 = 2,3), у нас — честно и плавно
class TestEngine : public QObject {
    Q_OBJECT
private slots:
    // ---- Шаг 3: чистка простых пузырей ----
    // Операции над масками — как в OpenCV 4 (tests/golden/cvlike.json, tools/old_cv_gen.py), точка в точку
    // Кисти шага «Результат»: маска мазка, «Вернуть оригинал», «Стереть» без LaMa и с ней, запись мазка
    void brushStrokes() {
        const int W = 300, H = 200;
        // маска: всё, что не дальше радиуса от ломаной
        Brush::Stroke s;
        s.t = QStringLiteral("orig");
        s.r = 10;
        s.pts = {QPointF(50, 100), QPointF(250, 100)};
        QRect box;
        const CvLike::Gray m = Brush::mask(W, H, s, &box);
        QVERIFY(m.at(50, 110) && m.at(150, 90) && m.at(40, 100) && m.at(260, 100));
        QVERIFY(!m.at(150, 111) && !m.at(150, 89) && !m.at(39, 100) && !m.at(261, 100));
        QCOMPARE(box, QRect(QPoint(40 - 16, 90 - 16), QPoint(260 + 16, 110 + 16)));
        Brush::Stroke mimo = s;
        mimo.pts = {QPointF(-100, -100)};
        Brush::mask(W, H, mimo, &box);
        QVERIFY(box.isEmpty());
        // «Вернуть оригинал»: середина мазка — точно оригинал, вдали — как было, край — мягкий
        CvLike::Rgb orig, bg;
        orig.w = bg.w = W;
        orig.h = bg.h = H;
        orig.px.assign(size_t(W) * H * 3, 0);
        bg.px.assign(size_t(W) * H * 3, 255);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                orig.at(x, y)[0] = uint8_t(x), orig.at(x, y)[1] = uint8_t(y), orig.at(x, y)[2] = 200;
        CvLike::Rgb out = bg;
        Brush::apply(out, orig, s, {});
        QVERIFY(std::equal(out.at(150, 100), out.at(150, 100) + 3, orig.at(150, 100)));
        QVERIFY(std::equal(out.at(150, 108), out.at(150, 108) + 3, orig.at(150, 108)));
        QVERIFY(out.at(150, 150)[0] == 255 && out.at(150, 50)[2] == 255);
        const int edge = out.at(150, 111)[0];
        QVERIFY2(edge > 150 && edge < 255, qPrintable(QString("край мазка: %1").arg(edge)));
        // «Стереть» без LaMa: чёрная полоса на переходе цвета затирается соседними точками
        CvLike::Rgb page = orig;
        for (int y = 95; y <= 105; ++y)
            for (int x = 60; x <= 240; ++x)
                std::fill_n(page.at(x, y), 3, 0);
        Brush::Stroke e;
        e.t = QStringLiteral("erase");
        e.r = 9;
        e.pts = {QPointF(60, 100), QPointF(240, 100)};
        CvLike::Rgb er = page;
        Brush::apply(er, orig, e, {});
        int worst = 0;
        for (int x = 70; x <= 230; ++x)
            for (int c = 0; c < 3; ++c)
                worst = std::max(worst, std::abs(int(er.at(x, 100)[c]) - int(orig.at(x, 100)[c])));
        QVERIFY2(worst <= 12, qPrintable(QString("полоса затёрлась неровно: отличие до %1").arg(worst)));
        QVERIFY(std::equal(er.at(10, 10), er.at(10, 10) + 3, page.at(10, 10)));
        // с умной заливкой: заливка получает маску и рамку мазка, затирание по соседним точкам не идёт
        bool called = false;
        CvLike::Rgb sm = page;
        Brush::apply(sm, orig, e, [&](CvLike::Rgb &b, const CvLike::Gray &mk, const QRect &bx) {
            called = mk.at(150, 100) && bx.contains(150, 100) && b.w == W;
            std::fill_n(b.at(150, 100), 3, 77);
            return true;
        });
        QVERIFY(called && sm.at(150, 100)[0] == 77 && sm.at(100, 100)[0] == 0);
        // запись мазка в проект и обратно
        Brush::Stroke p;
        p.t = QStringLiteral("erase");
        p.r = 7.5;
        p.poly = {QPolygonF({QPointF(10, 10), QPointF(40, 10), QPointF(40, 30)})};
        p.grow = 3;
        const Brush::Stroke back = Brush::Stroke::fromJson(p.toJson());
        QVERIFY(back.t == p.t && back.r == p.r && back.poly == p.poly && back.grow == 3 && back.pts.isEmpty());
        const Brush::Stroke back2 = Brush::Stroke::fromJson(s.toJson());
        QVERIFY(back2.pts == s.pts && back2.poly.isEmpty());
        // «По объекту»: маска нейросети, расширенная на grow, и её запись
        Brush::Stroke ob;
        ob.t = QStringLiteral("erase");
        ob.obj = CvLike::Gray(20, 10);
        for (int y = 2; y < 8; ++y)
            for (int x = 3; x < 17; ++x)
                ob.obj.at(x, y) = 1;
        ob.objAt = QPoint(100, 50);
        ob.grow = 3;
        const Brush::Stroke ob2 = Brush::Stroke::fromJson(ob.toJson());
        QVERIFY(ob2.obj.w == 20 && ob2.obj.h == 10 && ob2.obj.px == ob.obj.px && ob2.objAt == ob.objAt && ob2.grow == 3 && ob2.pts.isEmpty());
        const CvLike::Gray om = Brush::mask(W, H, ob2, &box);
        QVERIFY(om.at(103, 52) && om.at(100, 49) && om.at(119, 60) && !om.at(99, 50) && !om.at(120, 52) && !om.at(110, 61));
        QCOMPARE(int(om.count()), (14 + 6) * (6 + 6));
        // контур многоугольником: залит и расширен на grow
        const CvLike::Gray pm = Brush::mask(W, H, p, &box);
        QVERIFY(pm.at(35, 15) && pm.at(43, 12) && !pm.at(15, 28) && !pm.at(50, 20));
    }
    // Затирание по соседним точкам (кисть «Стереть» без LaMa) — как cv2.inpaint(…, INPAINT_TELEA) в старом Transbik
    void inpaintLikeOpenCv() {
        const QString dir = QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/inpaint/");
        const CvLike::Rgb src = CvLike::Rgb::from(QImage(dir + "src.png"));
        QVERIFY(src.w == 200 && src.h == 150);
        for (int k = 0; k < 3; ++k) {
            const QImage mi = QImage(dir + QString("mask%1.png").arg(k)).convertToFormat(QImage::Format_Grayscale8);
            CvLike::Gray m(mi.width(), mi.height());
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    m.at(x, y) = mi.constScanLine(y)[x] > 127;
            for (int r : {3, 5}) {
                QElapsedTimer t;
                t.start();
                const CvLike::Rgb got = CvLike::inpaintTelea(src, m, r);
                const double ms = t.nsecsElapsed() / 1e6;
                const CvLike::Rgb want = CvLike::Rgb::from(QImage(dir + QString("out%1_r%2.png").arg(k).arg(r)));
                int diff = 0, maxd = 0;
                for (size_t i = 0; i < got.px.size(); ++i) {
                    const int d = std::abs(int(got.px[i]) - int(want.px[i]));
                    diff += d > 0;
                    maxd = std::max(maxd, d);
                }
                qInfo().noquote() << QString("маска %1, радиус %2: отличий %3 (не больше %4), %5 мс").arg(k).arg(r).arg(diff).arg(maxd).arg(ms, 0, 'f', 1);
                QVERIFY2(diff == 0, qPrintable(QString("маска %1, радиус %2: %3 значений не как у OpenCV (до %4)").arg(k).arg(r).arg(diff).arg(maxd)));
            }
        }
    }
    void cvLikeOpenCv() {
        QFile f(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/cvlike.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject g = QJsonDocument::fromJson(f.readAll()).object();
        auto bytes = [](const QJsonValue &v) { return QByteArray::fromBase64(v.toString().toLatin1()); };
        int k = 0, lastBit = 0;
        for (const QJsonValue &cv : g["cases"].toArray()) {
            const QJsonObject c = cv.toObject();
            CvLike::Gray m(c["w"].toInt(), c["h"].toInt());
            const QByteArray mb = bytes(c["m"]);
            std::copy(mb.cbegin(), mb.cend(), m.px.begin());
            auto sameGray = [&](const CvLike::Gray &got, const char *key) {
                const QByteArray want = bytes(c[key]);
                QVERIFY2(size_t(want.size()) == got.px.size() && std::equal(got.px.cbegin(), got.px.cend(), reinterpret_cast<const uint8_t *>(want.constData())),
                         qPrintable(QString("%1, случай %2").arg(key).arg(k)));
            };
            for (int conn : {4, 8}) {
                std::vector<int> lab;
                std::vector<CvLike::Stat> st;
                const int n = CvLike::connectedComponents(m, conn, lab, &st);
                const QByteArray want = bytes(c[QString("cc%1").arg(conn)]);
                QVERIFY2(std::equal(lab.cbegin(), lab.cend(), reinterpret_cast<const int32_t *>(want.constData())), qPrintable(QString("номера областей %1, случай %2").arg(conn).arg(k)));
                const QJsonArray ws = c[QString("st%1").arg(conn)].toArray();
                QCOMPARE(n, ws.size());
                for (int i = 1; i < n; ++i) {
                    const QJsonArray s = ws[i].toArray();
                    QCOMPARE(st[size_t(i)].left, s[0].toInt());
                    QCOMPARE(st[size_t(i)].top, s[1].toInt());
                    QCOMPARE(st[size_t(i)].width, s[2].toInt());
                    QCOMPARE(st[size_t(i)].height, s[3].toInt());
                    QCOMPARE(st[size_t(i)].area, s[4].toInt());
                }
            }
            // расстояние: OpenCV из PyPI (и у старого Transbik) считает его библиотекой Intel IPP в float — её порядок
            // сложений закрыт; совпадение до последнего знака не всегда, поэтому допуск 0,001 % и счёт таких точек
            for (int ms : {3, 5}) {
                const CvLike::Floats d = CvLike::distanceL2(m, ms);
                const QByteArray want = bytes(c[QString("dt%1").arg(ms)]);
                const float *wv = reinterpret_cast<const float *>(want.constData());
                for (size_t i = 0; i < d.v.size(); ++i) {
                    QVERIFY2(std::abs(d.v[i] - wv[i]) <= 1e-5f * std::max(1.0f, wv[i]), qPrintable(QString("расстояние %1, случай %2: %3 против %4").arg(ms).arg(k).arg(d.v[i]).arg(wv[i])));
                    lastBit += d.v[i] != wv[i];
                }
            }
            sameGray(CvLike::dilate(m, CvLike::ellipse(13, 13)), "dilE13");
            sameGray(CvLike::dilate(m, CvLike::ellipse(5, 5)), "dilE5");
            sameGray(CvLike::dilate(m, CvLike::rect(3, 3)), "dil3");
            sameGray(CvLike::erode(m, CvLike::rect(3, 3)), "ero3");
            sameGray(CvLike::open(m, CvLike::rect(2, 2)), "open2");
            sameGray(CvLike::close(m, CvLike::rect(3, 3)), "close3");
            auto sameSized = [&](const CvLike::Gray &got, const QJsonObject &o, const char *what) {
                const QByteArray want = QByteArray::fromBase64(o["v"].toString().toLatin1());
                int diff = 0;
                for (size_t i = 0; i < got.px.size(); ++i)
                    diff += got.px[i] != uint8_t(want[qsizetype(i)]);
                QVERIFY2(got.w == o["w"].toInt(o["d"].toInt()) && diff == 0, qPrintable(QString("%1, случай %2: %3 точек отличаются").arg(what).arg(k).arg(diff)));
            };
            CvLike::Gray m255 = m;
            for (uint8_t &v : m255.px)
                v *= 255;
            const QJsonObject ar = c["area"].toObject(), ar2 = c["area2"].toObject(), nr = c["nearest"].toObject(), rt = c["rot"].toObject();
            sameSized(CvLike::resizeArea(m255, ar["w"].toInt(), ar["h"].toInt()), ar, "уменьшение по площади");
            sameSized(CvLike::resizeArea(m255, ar2["w"].toInt(), ar2["h"].toInt()), ar2, "уменьшение по площади вдвое");
            sameSized(CvLike::resizeNearest(m, nr["w"].toInt(), nr["h"].toInt()), nr, "уменьшение ближайшим");
            {
                const int d = rt["d"].toInt();
                double M[6];
                CvLike::rotationMatrix(d / 2.0, d / 2.0, rt["angle"].toDouble(), 1.0, M);
                const QJsonArray wm = rt["M"].toArray();
                for (int i = 0; i < 6; ++i)
                    QVERIFY2(std::abs(M[i] - wm[i / 3].toArray()[i % 3].toDouble()) < 1e-9, qPrintable(QString("матрица поворота, случай %1").arg(k)));
                CvLike::Gray canvas(d, d);
                for (int y = 0; y < m.h; ++y)
                    for (int x = 0; x < m.w; ++x)
                        canvas.at((d - m.w) / 2 + x, (d - m.h) / 2 + y) = m.at(x, y);
                sameSized(CvLike::warpAffineNearest(canvas, M, d, d), rt, "поворот");
            }
            ++k;
        }
        for (const QJsonValue &gv : g["grays"].toArray()) {
            const QJsonObject o = gv.toObject();
            const QByteArray rgb = bytes(o["rgb"]), gr = bytes(o["gray"]);
            CvLike::Gray gg(o["w"].toInt(), o["h"].toInt());
            for (size_t i = 0; i < gg.px.size(); ++i) {
                gg.px[i] = CvLike::gray(reinterpret_cast<const uint8_t *>(rgb.constData()) + i * 3);
                QVERIFY2(gg.px[i] == uint8_t(gr[qsizetype(i)]), "серое");
            }
            QCOMPARE(CvLike::otsu(gg), int(o["otsu"].toDouble()));
        }
        CvLike::Rng rng(7);
        int km = 0;
        for (const QJsonValue &kv : g["kmeans"].toArray()) {
            const QJsonObject o = kv.toObject();
            const QByteArray pb = bytes(o["px"]), lb = bytes(o["labels"]), cb = bytes(o["centers"]);
            const std::vector<float> px(reinterpret_cast<const float *>(pb.constData()), reinterpret_cast<const float *>(pb.constData()) + pb.size() / 4);
            std::vector<int> labels;
            std::vector<float> centers;
            const double comp = CvLike::kmeans(px, 3, o["K"].toInt(), o["iters"].toInt(), 1.0, o["attempts"].toInt(), rng, labels, centers);
            QVERIFY2(std::equal(labels.cbegin(), labels.cend(), reinterpret_cast<const int32_t *>(lb.constData())), qPrintable(QString("k-средних %1: группы").arg(km)));
            QVERIFY2(std::equal(centers.cbegin(), centers.cend(), reinterpret_cast<const float *>(cb.constData())), qPrintable(QString("k-средних %1: центры").arg(km)));
            QVERIFY2(std::abs(comp - o["compactness"].toDouble()) <= 1e-6 * std::max(1.0, comp), qPrintable(QString("k-средних %1: %2 против %3").arg(km).arg(comp).arg(o["compactness"].toDouble())));
            ++km;
        }
        qInfo().noquote() << QString("операции над масками: %1 случаев совпали с OpenCV %2 (расстояние: %3 точек отличаются в последнем знаке)")
                                 .arg(k).arg(g["opencv"].toString()).arg(lastBit);
    }
    // Чистка простых пузырей — как в старом Transbik (tests/golden/clean.json, tools/old_clean_gen.py) на страницах
    // Pepper&Carrot (tools/get_peppercarrot.py, папка — TRANSBIK_PC)
    void cleanLikeOldTransbik() {
        const QString dir = qEnvironmentVariable("TRANSBIK_PC");
        if (dir.isEmpty())
            QSKIP("нет страниц Pepper&Carrot (TRANSBIK_PC, tools/get_peppercarrot.py)");
        QFile pf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/pc_phrases.json")), gf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/clean.json"));
        QVERIFY(pf.open(QIODevice::ReadOnly) && gf.open(QIODevice::ReadOnly));
        const QJsonObject phr = QJsonDocument::fromJson(pf.readAll()).object()["pages"].toObject();
        const QJsonObject gold = QJsonDocument::fromJson(gf.readAll()).object()["pages"].toObject();
        auto unpack = [](const QJsonValue &v, int n) {
            const QByteArray b = QByteArray::fromBase64(v.toString().toLatin1());
            std::vector<uint8_t> out(static_cast<size_t>(n), 0);
            for (int i = 0; i < n; ++i)
                out[size_t(i)] = (uint8_t(b[i / 8]) >> (7 - i % 8)) & 1;
            return out;
        };
        int phrases = 0, plans = 0, fills = 0, missed = 0, simpleN = 0;
        double ms = 0, planMs = 0, fillMs = 0;
        for (auto it = phr.begin(); it != phr.end(); ++it) {
            const QImage img(dir + "/en/" + it.key());
            QVERIFY2(!img.isNull(), qPrintable(it.key()));
            const CvLike::Rgb orig = CvLike::Rgb::from(img);
            CvLike::Rgb out = orig;
            const QJsonArray items = it.value().toArray(), want = gold[it.key()].toArray();
            QList<QRect> all;
            for (const QJsonValue &v : items) {
                const QJsonArray bb = v.toObject()["bbox"].toArray();
                all << QRect(bb[0].toInt(), bb[1].toInt(), bb[2].toInt(), bb[3].toInt());
            }
            int wi = 0;
            for (int i = 0; i < items.size(); ++i) {
                const QJsonObject p = items[i].toObject();
                if (p["kind"].toString() == QLatin1String("skip"))
                    continue;
                const QJsonObject w = want[wi++].toObject();
                QCOMPARE(w["n"].toInt(), p["n"].toInt());
                const QString where = QString("%1 № %2").arg(it.key()).arg(p["n"].toInt());
                Clean::Box b{all[i].x(), all[i].y(), all[i].width(), all[i].height(), p["cls"].toString() == QLatin1String("text_bubble"), {}, false};
                for (int j = 0; j < all.size(); ++j)
                    if (j != i)
                        b.others << all[j];
                ++phrases;
                QElapsedTimer t;
                t.start();
                const std::optional<Clean::Plan> pl = Clean::plan(orig, b);
                planMs += t.nsecsElapsed() / 1e6;
                QVERIFY2(pl.has_value() == w["plan"].toBool(), qPrintable(where + ": простой ли пузырь"));
                if (pl) {
                    ++plans;
                    const QJsonArray bg = w["bg"].toArray(), rect = w["rect"].toArray();
                    for (int c = 0; c < 3; ++c)
                        QVERIFY2(pl->bg[c] == float(bg[c].toDouble()), qPrintable(where + QString(": цвет фона %1 против %2").arg(pl->bg[c]).arg(bg[c].toDouble())));
                    QCOMPARE(QRect(pl->x0, pl->y0, pl->core.w, pl->core.h), QRect(rect[0].toInt(), rect[1].toInt(), rect[2].toInt(), rect[3].toInt()));
                    const std::vector<uint8_t> core = unpack(w["core"], pl->core.w * pl->core.h);
                    QVERIFY2(core == pl->core.px, qPrintable(where + ": буквы"));
                }
                if (p["simple"].toBool()) {
                    const CvLike::Rgb keep = out;
                    QRect ebox;
                    QElapsedTimer ft;
                    ft.start();
                    const bool ok = Clean::fastFill(orig, out, b, &ebox);
                    const bool miss = ok && Clean::fastMissed(orig, out, b);
                    fillMs += ft.nsecsElapsed() / 1e6;
                    ++simpleN;
                    QVERIFY2(ok == w["fill"].toBool(), qPrintable(where + ": заливка"));
                    QVERIFY2(miss == w["missed"].toBool(), qPrintable(where + ": остались буквы"));
                    if (ok) {
                        ++fills;
                        const QJsonArray eb = w["ebox"].toArray();
                        QCOMPARE(ebox, QRect(eb[0].toInt(), eb[1].toInt(), eb[2].toInt(), eb[3].toInt()));
                        const QJsonArray fr = w["fillRect"].toArray(), fc = w["fillColor"].toArray();
                        const QRect r(fr[0].toInt(), fr[1].toInt(), fr[2].toInt(), fr[3].toInt());
                        const std::vector<uint8_t> mask = unpack(w["fillMask"], r.width() * r.height());
                        // закрашенные точки — ровно те же и тем же цветом
                        int diffs = 0, outside = 0;
                        for (int y = 0; y < out.h; ++y)
                            for (int x = 0; x < out.w; ++x) {
                                const bool changed = !std::equal(out.at(x, y), out.at(x, y) + 3, keep.at(x, y));
                                const bool wanted = r.contains(x, y) && mask[size_t(y - r.y()) * r.width() + (x - r.x())];
                                if (changed != wanted)
                                    ++(r.contains(x, y) ? diffs : outside);
                                if (changed && (out.at(x, y)[0] != fc[0].toInt() || out.at(x, y)[1] != fc[1].toInt() || out.at(x, y)[2] != fc[2].toInt()))
                                    ++diffs;
                            }
                        QVERIFY2(diffs == 0 && outside == 0, qPrintable(where + QString(": закрашено не так — %1 точек в куске, %2 вне").arg(diffs).arg(outside)));
                    }
                    if (miss) {
                        ++missed;
                        out = keep;
                    }
                }
                ms += t.nsecsElapsed() / 1e6;
            }
        }
        qInfo().noquote() << QString("чистка простых пузырей: %1 фраз, простых %2, залито %3, отменено %4 — совпало со старым Transbik; "
                                     "проверка простоты %5 мс на фразу, заливка %6 мс на простую фразу (старый Transbik, OpenCV с IPP: 2,1 и 4,7)")
                                 .arg(phrases).arg(plans).arg(fills).arg(missed).arg(planMs / std::max(1, phrases), 0, 'f', 1).arg(fillMs / std::max(1, simpleN), 0, 'f', 1);
        Q_UNUSED(ms)
    }
    // Разбор фраз перед вёрсткой — как в старом Transbik (tests/golden/analyze.json, tools/old_analyze_gen.py):
    // место, размер, наклон, цвета, обводка, переход цвета, свободное место пузыря, общий пузырь, жирность.
    // Чистая страница: простые пузыри — нашей заливкой, текст поверх рисунка — из версии без текста (на 34 точки ниже)
    void analyzeLikeOldTransbik() {
        const QString dir = qEnvironmentVariable("TRANSBIK_PC");
        if (dir.isEmpty())
            QSKIP("нет страниц Pepper&Carrot (TRANSBIK_PC, tools/get_peppercarrot.py)");
        QFile pf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/pc_phrases.json")), gf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/analyze.json"));
        QVERIFY(pf.open(QIODevice::ReadOnly) && gf.open(QIODevice::ReadOnly));
        const QJsonObject phr = QJsonDocument::fromJson(pf.readAll()).object()["pages"].toObject();
        const QJsonObject goldAll = QJsonDocument::fromJson(gf.readAll()).object();
        const QJsonObject gold = goldAll["pages"].toObject();
        const int shift = goldAll["shift"].toInt();
        QStringList errs;
        auto num = [&](const QString &where, double a, const QJsonValue &b) {
            if (!b.isDouble() || std::abs(a - b.toDouble()) > 1e-9 * std::max(1.0, std::abs(a)))
                errs << QString("%1: %2 против %3").arg(where).arg(a, 0, 'g', 17).arg(b.isDouble() ? QString::number(b.toDouble(), 'g', 17) : b.toVariant().toString());
        };
        auto str = [&](const QString &where, const QString &a, const QJsonValue &b) {
            const QString bs = b.isNull() ? QString() : b.toString();
            if (a != bs)
                errs << QString("%1: «%2» против «%3»").arg(where, a, bs);
        };
        auto flag = [&](const QString &where, bool a, const QJsonValue &b) {
            if (a != b.toBool())
                errs << QString("%1: %2 против %3").arg(where).arg(a).arg(b.toBool());
        };
        auto geomCmp = [&](const QString &where, const Analyze::Geom &g, bool guessed, const QJsonObject &w) {
            num(where + " angle", g.angle, w["angle"]);
            num(where + " cx", g.cx, w["cx"]);
            num(where + " cy", g.cy, w["cy"]);
            num(where + " w", g.w, w["w"]);
            num(where + " h", g.h, w["h"]);
            num(where + " cap", g.cap, w["cap"]);
            num(where + " spacing", g.spacing, w["spacing"]);
            str(where + " align", g.align, w["align"]);
            num(where + " n_lines", g.nLines, w["n_lines"]);
            flag(where + " vertical", g.vertical, w["vertical"]);
            if (guessed == w.contains("w_text"))
                errs << where + ": разбор по рамке не совпал";
            if (!guessed) {
                flag(where + " flat_marks", g.flatMarks, w["flat_marks"]);
                num(where + " w_text", g.wText, w["w_text"]);
            }
            if ((g.maxW != 0) != w.contains("max_w"))
                errs << where + QString(": место поверх рисунка %1 против %2").arg(g.maxW != 0).arg(w.contains("max_w"));
            else if (g.maxW != 0) {
                num(where + " max_w", g.maxW, w["max_w"]);
                num(where + " max_h", g.maxH, w["max_h"]);
            }
        };
        auto stCmp = [&](const QString &where, const Parse::Result &r, const QJsonObject &w) {
            str(where + " fill", r.st.fill, w["fill"]);
            str(where + " stroke", r.st.stroke, w["stroke"]);
            num(where + " stroke_w", r.st.strokeW, w["stroke_w"]);
            if (r.grad.has_value() != w.contains("grad"))
                errs << where + QString(": переход цвета %1 против %2").arg(r.grad.has_value()).arg(w.contains("grad"));
            else if (r.grad) {
                const QJsonObject g = w["grad"].toObject();
                str(where + " grad.dir", r.grad->dir, g["dir"]);
                const QJsonArray st = g["stops"].toArray();
                for (int k = 0; k < 3; ++k)
                    str(where + QString(" grad.stops[%1]").arg(k), r.grad->stops.value(k), st[k]);
            }
        };
        CvLike::Rng rng;            // один на весь прогон, страницы по порядку — как cv::theRNG в старом Transbik
        int ippPts = 0;
        QStringList ippNotes;
        int done = 0, skipped = 0, frees = 0, shareds = 0, strokes = 0, grads = 0, warns = 0, bolds = 0;
        double phraseMs = 0, boldMs = 0;
        for (auto pit = phr.begin(); pit != phr.end(); ++pit) {
            const QString name = pit.key();
            const QImage img(dir + "/en/" + name), gimg(dir + "/gfx/" + name);
            QVERIFY2(!img.isNull() && !gimg.isNull(), qPrintable(name));
            const CvLike::Rgb orig = CvLike::Rgb::from(img), gfx = CvLike::Rgb::from(gimg);
            const int W = orig.w, H = orig.h;
            QList<Parse::Item> items;
            for (const QJsonValue &v : pit.value().toArray()) {
                const QJsonObject o = v.toObject();
                const QJsonArray bb = o["bbox"].toArray();
                Parse::Item it;
                it.n = o["n"].toInt();
                it.bbox = QRect(bb[0].toInt(), bb[1].toInt(), bb[2].toInt(), bb[3].toInt());
                it.cls = o["cls"].toString();
                it.kind = o["kind"].toString();
                it.orient = o["orient"].toString();
                it.en = it.ru = o["en"].toString();
                items << it;
            }
            // чистая страница — как её соберёт программа: заливка простых пузырей, текст поверх рисунка — из версии без текста
            CvLike::Rgb out = orig;
            const QJsonArray src = pit.value().toArray();
            for (int i = 0; i < items.size(); ++i) {
                Parse::Item &it = items[i];
                Clean::Box b{it.bbox.x(), it.bbox.y(), it.bbox.width(), it.bbox.height(), it.cls == QLatin1String("text_bubble"), {}, false};
                for (int j = 0; j < items.size(); ++j)
                    if (j != i)
                        b.others << items[j].bbox;
                if (src[i].toObject()["simple"].toBool()) {
                    const CvLike::Rgb keep = out;
                    QRect eb;
                    bool ok = Clean::fastFill(orig, out, b, &eb);
                    if (ok && Clean::fastMissed(orig, out, b)) {
                        out = keep;
                        ok = false;
                    }
                    if (ok) {
                        it.cleaned = QStringLiteral("fast");
                        if (eb.isValid() && eb != it.bbox)
                            it.ebox = eb;
                        continue;
                    }
                }
                if (it.cls == QLatin1String("text_free")) {
                    const int pad = int(std::max(8.0, 0.45 * std::max(b.w, b.h)));
                    const int x0 = std::max(0, b.x - pad), y0 = std::max(0, b.y - pad);
                    const int x1 = std::min(W, b.x + b.w + pad), y1 = std::min(H, b.y + b.h + pad);
                    for (int y = y0; y < y1; ++y)
                        std::copy_n(gfx.at(x0, y + shift), size_t(x1 - x0) * 3, out.at(x0, y));
                    it.cleaned = QStringLiteral("qwen");
                }
            }
            const QJsonObject gp = gold[name].toObject();
            const QByteArray sha = QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(out.px.data()), qsizetype(out.px.size())),
                                                            QCryptographicHash::Sha256).toHex();
            QVERIFY2(sha == gp["clean"].toString().toLatin1(), qPrintable(name + ": чистая страница не та, что у старого Transbik"));
            QElapsedTimer bt;
            bt.start();
            const QSet<int> bold = Parse::boldAuto(orig, out, items);
            boldMs += bt.nsecsElapsed() / 1e6;
            bolds += int(bold.size());
            CvLike::Gray taken(W, H);
            const QJsonArray want = gp["items"].toArray();
            int wi = 0;
            for (int i = 0; i < items.size(); ++i) {
                const Parse::Item &it = items[i];
                if (!Parse::active(it))
                    continue;
                QVERIFY2(wi < want.size(), qPrintable(name + ": фраз больше, чем в эталоне"));
                const QJsonObject w = want[wi++].toObject();
                QCOMPARE(w["n"].toInt(), it.n);
                const QString where = QString("%1 № %2").arg(name).arg(it.n);
                flag(where + " жирная", bold.contains(it.n), w["boldAuto"]);
                str(where + " чистка", it.cleaned, w["cleaned"]);
                const QJsonArray eb = w["ebox"].toArray();
                if (it.ebox.has_value() != !eb.isEmpty() || (it.ebox && *it.ebox != QRect(eb[0].toInt(), eb[1].toInt(), eb[2].toInt(), eb[3].toInt())))
                    errs << where + ": рамка стёртого текста";
                if (it.cleaned.isEmpty()) {
                    flag(where + " пропуск", true, w["skipped"]);
                    ++skipped;
                    continue;
                }
                QElapsedTimer t;
                t.start();
                const Parse::Result r = Parse::phrase(orig, out, items, i, taken, rng);
                phraseMs += t.nsecsElapsed() / 1e6;
                ++done;
                num(where + " x0", r.x0, w["x0"]);
                num(where + " y0", r.y0, w["y0"]);
                geomCmp(where + " geom", r.geom, r.guessed, w["geom"].toObject());
                stCmp(where + " st", r, w["st"].toObject());
                flag(where + " shared", r.shared, w["shared"]);
                if (r.centers.has_value() != w["centers"].isArray())
                    errs << where + ": центры общего пузыря";
                else if (r.centers) {
                    const QJsonArray c = w["centers"].toArray();
                    if (c.size() != r.centers->size())
                        errs << where + ": число центров";
                    else
                        for (int k = 0; k < c.size(); ++k) {
                            num(where + " центр x", r.centers->at(k).x(), c[k].toArray()[0]);
                            num(where + " центр y", r.centers->at(k).y(), c[k].toArray()[1]);
                        }
                }
                str(where + " предупреждение", r.warn, w["warn"]);
                if (r.free.has_value() != w.contains("free"))
                    errs << where + QString(": свободное место %1 против %2").arg(r.free.has_value()).arg(w.contains("free"));
                else if (r.free) {
                    const QJsonObject f = w["free"].toObject();
                    if (r.free->w != f["w"].toInt() || r.free->h != f["h"].toInt())
                        errs << where + QString(": размер свободного места %1×%2 против %3×%4").arg(r.free->w).arg(r.free->h).arg(f["w"].toInt()).arg(f["h"].toInt());
                    else {
                        const QByteArray bits = QByteArray::fromBase64(f["bits"].toString().toLatin1());
                        int diff = 0;
                        for (size_t k = 0; k < r.free->px.size(); ++k)
                            diff += (r.free->px[k] != 0) != bool((uint8_t(bits[qsizetype(k / 8)]) >> (7 - k % 8)) & 1);
                        // Общий пузырь делится по расстоянию (маска 5): у OpenCV его считает Intel IPP, и на точном
                        // равенстве двух расстояний IPP иногда округляет на 1 единицу последнего знака float иначе.
                        // Такие точки на границе двух частей допускаем — не больше 0,05 % места — и показываем отдельно.
                        if (diff && r.shared && diff <= std::max<qsizetype>(16, qsizetype(r.free->px.size()) / 2000))
                            ippPts += diff, ippNotes << where;
                        else if (diff)
                            errs << where + QString(": свободное место — %1 точек не те").arg(diff);
                    }
                }
                // что получает вёрстка: место и размер после поправок, тот же стиль, жирность
                const QJsonObject rw = w["render"].toObject();
                geomCmp(where + " вёрстка", Parse::layoutGeom(it, r, Parse::upperCase(it, items), false), r.guessed, rw["geom"].toObject());
                stCmp(where + " вёрстка", r, rw["st"].toObject());
                flag(where + " вёрстка: пузырь", it.cls == QLatin1String("text_bubble"), rw["bubble"]);
                flag(where + " вёрстка: общий пузырь", r.shared, rw["shared"]);
                flag(where + " вёрстка: жирная", bold.contains(it.n), rw["boldAll"]);
                frees += r.free.has_value();
                shareds += r.shared;
                strokes += !r.st.stroke.isEmpty();
                grads += r.grad.has_value();
                warns += !r.warn.isEmpty();
                // место перевода этой фразы занято — отмечаем рамку оригинала (так же сделал эталон)
                Parse::markTaken(taken, it.bbox);
            }
            QCOMPARE(wi, int(want.size()));
        }
        if (!errs.isEmpty())
            QFAIL(qPrintable(QString("%1 расхождений со старым Transbik:\n").arg(errs.size()) + errs.mid(0, 60).join('\n')));
        qInfo().noquote() << QString("разбор фраз: %1 разобрано (%2 пропущено), свободное место у %3, общий пузырь %4, обводка %5, переход цвета %6, "
                                     "предупреждений %7, жирных %8 — совпало со старым Transbik; разбор %9 мс на фразу, жирность %10 мс на страницу")
                                 .arg(done).arg(skipped).arg(frees).arg(shareds).arg(strokes).arg(grads).arg(warns).arg(bolds)
                                 .arg(phraseMs / std::max(1, done), 0, 'f', 1).arg(boldMs / std::max<qsizetype>(1, phr.size()), 0, 'f', 1);
        if (ippPts)
            qInfo().noquote() << QString("  на границе частей общего пузыря отличаются %1 точек (%2): равные расстояния, IPP округляет иначе")
                                     .arg(ippPts).arg(ippNotes.join(", "));
    }
    // Умная заливка LaMa — как в старом Transbik (tests/golden/lama.json и lama/*.png, tools/old_lama_gen.py): на той же
    // маске та же модель дорисовывает то же. Сеть в другой сборке ONNX Runtime считает чуть иначе — сверка с допуском.
    // Куски для Qwen, общие листы и Lanczos из Pillow — как у старого Transbik (эталон tools/old_qwen_gen.py)
    void qwenPlanLikeOld() {
        QFile f(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/qwenplan.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject g = QJsonDocument::fromJson(f.readAll()).object();
        for (const QJsonValue &v : g["res"].toArray()) {
            const QJsonArray a = v.toArray();
            QCOMPARE(QwenPlan::res(a[0].toInt(), a[1].toInt(), a[2].toInt()), a[3].toInt());
        }
        int k = 0, whole = 0;
        for (const QJsonValue &v : g["crops"].toArray()) {
            const QJsonObject c = v.toObject();
            QList<QRect> boxes;
            for (const QJsonValue &b : c["boxes"].toArray())
                boxes << QRect(b[0].toInt(), b[1].toInt(), b[2].toInt(), b[3].toInt());
            const auto got = QwenPlan::crops(boxes, c["W"].toInt(), c["H"].toInt(), c["full"].toInt());
            QVERIFY2(got.has_value() == !c["out"].isNull(), qPrintable(QString("куски, случай %1: целиком — не так, как у старого").arg(k)));
            if (got) {
                const QJsonArray want = c["out"].toArray();
                QCOMPARE(got->size(), int(want.size()));
                for (int i = 0; i < got->size(); ++i) {
                    const QJsonArray r = want[i].toArray();
                    QCOMPARE((*got)[i], QRect(r[0].toInt(), r[1].toInt(), r[2].toInt(), r[3].toInt()));
                }
            } else {
                ++whole;
            }
            ++k;
        }
        int sheets = 0;
        k = 0;
        for (const QJsonValue &v : g["sheets"].toArray()) {
            const QJsonObject c = v.toObject();
            QList<QwenPlan::Size> sizes;
            for (const QJsonValue &sv : c["sizes"].toArray())
                sizes << QwenPlan::Size{sv[0].toInt(), sv[1].toInt(), sv[2].toInt()};
            const QList<QwenPlan::Sheet> got = QwenPlan::packSheets(sizes, c["full"].toInt());
            const QJsonArray want = c["out"].toArray();
            QVERIFY2(got.size() == want.size(), qPrintable(QString("листы, случай %1: %2 вместо %3").arg(k).arg(got.size()).arg(want.size())));
            for (int i = 0; i < got.size(); ++i) {
                const QJsonObject w = want[i].toObject();
                QVERIFY2(got[i].W == w["W"].toInt() && got[i].H == w["H"].toInt() && got[i].r == w["r"].toInt(),
                         qPrintable(QString("лист, случай %1/%2: %3×%4 r%5 вместо %6×%7 r%8").arg(k).arg(i).arg(got[i].W).arg(got[i].H).arg(got[i].r)
                                        .arg(w["W"].toInt()).arg(w["H"].toInt()).arg(w["r"].toInt())));
                const QJsonArray items = w["items"].toArray();
                QCOMPARE(got[i].items.size(), int(items.size()));
                for (int j = 0; j < items.size(); ++j) {
                    const QJsonArray it = items[j].toArray();
                    const QwenPlan::Item &gi = got[i].items[j];
                    QVERIFY2(gi.k == it[0].toInt() && gi.x == it[1].toInt() && gi.y == it[2].toInt() && gi.w == it[3].toInt() && gi.h == it[4].toInt(),
                             qPrintable(QString("кусок в листе, случай %1").arg(k)));
                }
                ++sheets;
            }
            ++k;
        }
        const CvLike::Rgb src = CvLike::Rgb::from(QImage(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/qwenplan_src.png")));
        for (const QJsonValue &v : g["lanczos"].toArray()) {
            const QJsonArray a = v.toArray();
            const CvLike::Rgb r = QwenPlan::resizeLanczos(src, a[0].toInt(), a[1].toInt());
            const QByteArray sha = QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(r.px.data()), qsizetype(r.px.size())),
                                                            QCryptographicHash::Sha256).toHex();
            QVERIFY2(sha == a[2].toString().toLatin1(), qPrintable(QString("Lanczos %1×%2 не как у Pillow").arg(a[0].toInt()).arg(a[1].toInt())));
        }
        qInfo().noquote() << QString("куски для Qwen: %1 страниц (целиком — %2), общих листов %3, Lanczos — %4 размеров: всё как у старого Transbik")
                                 .arg(g["crops"].toArray().size()).arg(whole).arg(sheets).arg(g["lanczos"].toArray().size());
    }
    // «По объекту»: маска SAM по рамке — как у старого Transbik (core/sam.py), эталон tools/old_sam_gen.py.
    // Картинку для сети уменьшаем своим кодом (как cv2.resize INTER_LINEAR), сеть считает в другой сборке ONNX Runtime —
    // поэтому сверка по совпадению масок (IoU), а не точка в точку
    void samLikeOldTransbik() {
        const QString dir = qEnvironmentVariable("TRANSBIK_PC"), models = qEnvironmentVariable("TRANSBIK_MODELS");
        if (dir.isEmpty() || !QFileInfo::exists(models + "/" + Sam::encoderRel()))
            QSKIP("нет страниц Pepper&Carrot (TRANSBIK_PC) или модели SAM (TRANSBIK_MODELS/sam2/onnx/…)");
        QFile gf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/sam.json"));
        QVERIFY(gf.open(QIODevice::ReadOnly));
        const QJsonArray cases = QJsonDocument::fromJson(gf.readAll()).object()["cases"].toArray();
        QString page;
        CvLike::Rgb img;
        double sumIou = 0, worst = 1, ms = 0;
        int n = 0;
        for (const QJsonValue &cv : cases) {
            const QJsonObject c = cv.toObject();
            if (c["page"].toString() != page) {
                page = c["page"].toString();
                img = CvLike::Rgb::from(QImage(dir + "/en/" + page));
            }
            const QJsonArray b = c["box"].toArray();
            QRect where;
            QString err;
            QElapsedTimer t;
            t.start();
            const CvLike::Gray m = Sam::segment(models, img, QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble()), &where, &err);
            ms += t.nsecsElapsed() / 1e6;
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QVERIFY2(c.contains("rect") == !m.empty(), qPrintable(page + QString(": фраза %1 — объект найден не так, как у старого").arg(c["n"].toInt())));
            if (m.empty())
                continue;
            const QJsonArray r = c["rect"].toArray();
            const QRect wr(r[0].toInt(), r[1].toInt(), r[2].toInt(), r[3].toInt());
            const QByteArray bits = QByteArray::fromBase64(c["bits"].toString().toLatin1());
            auto want = [&](int x, int y) {
                if (!wr.contains(x, y))
                    return false;
                const int k = (y - wr.y()) * wr.width() + (x - wr.x());
                return bool((uint8_t(bits[k / 8]) >> (7 - k % 8)) & 1);
            };
            const QRect all = wr.united(where);
            long inter = 0, uni = 0;
            for (int y = all.top(); y <= all.bottom(); ++y)
                for (int x = all.left(); x <= all.right(); ++x) {
                    const bool g = where.contains(x, y) && m.at(x - where.x(), y - where.y());
                    const bool w = want(x, y);
                    inter += g && w;
                    uni += g || w;
                }
            const double iou = uni ? double(inter) / uni : 1;
            sumIou += iou;
            worst = std::min(worst, iou);
            ++n;
            QVERIFY2(iou >= 0.97, qPrintable(page + QString(": фраза %1 — маска совпала со старой на %2").arg(c["n"].toInt()).arg(iou, 0, 'f', 4)));
        }
        qInfo().noquote() << QString("«По объекту» на %1 рамках: совпадение масок со старым Transbik в среднем %2, худшее %3; %4 мс на рамку (%5)")
                                 .arg(n).arg(sumIou / n, 0, 'f', 4).arg(worst, 0, 'f', 4).arg(ms / cases.size(), 0, 'f', 0).arg(Sam::deviceName());
    }
    void lamaFillLikeOld() {
        const QString dir = qEnvironmentVariable("TRANSBIK_PC"), models = qEnvironmentVariable("TRANSBIK_MODELS");
        const QString model = models + "/" + Lama::modelRel();
        if (dir.isEmpty() || !QFileInfo::exists(model))
            QSKIP("нет страниц Pepper&Carrot (TRANSBIK_PC) или модели LaMa (TRANSBIK_MODELS/lama/lama_fp32.onnx)");
        QFile gf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/lama.json"));
        QVERIFY(gf.open(QIODevice::ReadOnly));
        const QJsonObject gold = QJsonDocument::fromJson(gf.readAll()).object()["pages"].toObject();
        long pts = 0, big = 0;
        double sum = 0, ms = 0;
        int pages = 0;
        for (auto it = gold.begin(); it != gold.end(); ++it) {
            const QJsonObject r = it.value().toObject();
            if (!r.contains("hole"))
                continue;
            const CvLike::Rgb orig = CvLike::Rgb::from(QImage(dir + "/en/" + it.key()));
            const QJsonArray hr = r["holeRect"].toArray();
            const int x0 = hr[0].toInt(), y0 = hr[1].toInt(), w = hr[2].toInt(), h = hr[3].toInt();
            const QByteArray hb = QByteArray::fromBase64(r["hole"].toString().toLatin1());
            CvLike::Gray hole(orig.w, orig.h);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const int k = y * w + x;
                    hole.at(x0 + x, y0 + y) = (uint8_t(hb[k / 8]) >> (7 - k % 8)) & 1;
                }
            const QImage want = QImage(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/lama/") + QFileInfo(it.key()).completeBaseName() + ".png")
                                    .convertToFormat(QImage::Format_RGB888);
            QVERIFY(!want.isNull());
            QElapsedTimer t;
            t.start();
            QString err;
            const CvLike::Rgb got = Lama::fill(model, orig, hole, &err);
            ms += t.elapsed();
            QVERIFY2(!got.px.empty(), qPrintable(err));
            for (int y = 0; y < orig.h; ++y)
                for (int x = 0; x < orig.w; ++x) {
                    const uint8_t *g = got.at(x, y);
                    if (!hole.at(x, y)) {      // вне маски — оригинал
                        QVERIFY2(std::equal(g, g + 3, orig.at(x, y)), qPrintable(it.key() + ": заливка тронула точку вне маски"));
                        continue;
                    }
                    const uchar *wv = want.constScanLine(y - y0) + (x - x0) * 3;
                    const int d = std::max({std::abs(g[0] - wv[0]), std::abs(g[1] - wv[1]), std::abs(g[2] - wv[2])});
                    sum += d;
                    big += d > 24;
                    ++pts;
                }
            ++pages;
        }
        QVERIFY(pts > 0);
        const double mean = sum / pts, share = 100.0 * big / pts;
        qInfo().noquote() << QString("LaMa на %1 стр.: точек под маской %2, среднее отличие от старого Transbik %3 из 255, заметно отличаются (> 24) %4%; "
                                     "%5 с на страницу")
                                 .arg(pages).arg(pts).arg(mean, 0, 'f', 2).arg(share, 0, 'f', 2).arg(ms / 1000 / pages, 0, 'f', 1);
        QVERIFY2(mean < 0.5 && share < 0.1, "заливка заметно отличается от старого Transbik");
    }
    // Чистка умной заливкой — как в старом Transbik (tests/golden/lama.json, tools/old_lama_gen.py): что стирать LaMa
    // (маска) — точка в точку; вклейка выхода LaMa старого Transbik в чистую страницу (значки и чужие надписи остаются,
    // у надписей поверх рисунка стёртое выходит за рамку) и рамки стёртого — как у старого
    void lamaLikeOldTransbik() {
        const QString dir = qEnvironmentVariable("TRANSBIK_PC");
        if (dir.isEmpty())
            QSKIP("нет страниц Pepper&Carrot (TRANSBIK_PC, tools/get_peppercarrot.py)");
        QFile pf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/pc_phrases.json")), gf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/lama.json"));
        QVERIFY(pf.open(QIODevice::ReadOnly) && gf.open(QIODevice::ReadOnly));
        const QJsonObject phr = QJsonDocument::fromJson(pf.readAll()).object()["pages"].toObject();
        const QJsonObject gold = QJsonDocument::fromJson(gf.readAll()).object()["pages"].toObject();
        int pages = 0, hardN = 0, holePts = 0;
        long blendDiff = 0, blendMax = 0;
        double holeMs = 0, pasteMs = 0;
        for (auto pit = phr.begin(); pit != phr.end(); ++pit) {
            const QString name = pit.key();
            const QJsonObject g = gold[name].toObject();
            const CvLike::Rgb orig = CvLike::Rgb::from(QImage(dir + "/en/" + name));
            QList<Insert::Phrase> items;
            for (const QJsonValue &v : pit.value().toArray()) {
                const QJsonObject o = v.toObject();
                const QJsonArray bb = o["bbox"].toArray();
                Insert::Phrase p;
                p.item.n = o["n"].toInt();
                p.item.bbox = QRect(bb[0].toInt(), bb[1].toInt(), bb[2].toInt(), bb[3].toInt());
                p.item.cls = o["cls"].toString();
                p.item.kind = o["kind"].toString();
                p.item.en = p.item.ru = o["en"].toString();
                p.erase = p.insert = true;
                items << p;
            }
            const Insert::Cleaned c = Insert::clean(orig, items, true);
            CvLike::Rgb out = c.clean;
            QList<int> fast;
            for (const Insert::Phrase &p : items)
                if (p.item.cleaned == QLatin1String("fast"))
                    fast << p.item.n;
            QList<int> wantFast;
            for (const QJsonValue &v : g["fast"].toArray())
                wantFast << v.toInt();
            QCOMPARE(fast, wantFast);
            QList<Clean::HardBox> hard;
            QList<QRect> others;
            QList<int> hardNums;
            for (const Insert::Phrase &p : items) {
                if (c.waiting.contains(p.item.n)) {
                    hard << Clean::HardBox{p.item.bbox, p.item.kind == QLatin1String("sfx") || p.item.cls == QLatin1String("text_free"), false};
                    hardNums << p.item.n;
                } else {
                    others << p.item.bbox;
                }
            }
            QList<int> wantHard;
            for (const QJsonValue &v : g["hard"].toArray())
                wantHard << v.toInt();
            QCOMPARE(hardNums, wantHard);
            if (!hard.isEmpty()) {
                QElapsedTimer t;
                t.start();
                const CvLike::Gray hole = Clean::lamaHole(orig, hard);
                holeMs += t.nsecsElapsed() / 1e6;
                const QJsonArray hr = g["holeRect"].toArray();
                const int x0 = hr[0].toInt(), y0 = hr[1].toInt(), w = hr[2].toInt(), h = hr[3].toInt();
                const QByteArray hb = QByteArray::fromBase64(g["hole"].toString().toLatin1());
                int diff = 0;
                for (int y = 0; y < orig.h; ++y)
                    for (int x = 0; x < orig.w; ++x) {
                        bool want = false;
                        if (x >= x0 && x < x0 + w && y >= y0 && y < y0 + h) {
                            const int k = (y - y0) * w + (x - x0);
                            want = (uint8_t(hb[k / 8]) >> (7 - k % 8)) & 1;
                        }
                        diff += (hole.at(x, y) != 0) != want;
                        holePts += want;
                    }
                QVERIFY2(diff == 0, qPrintable(name + QString(": маска для LaMa — %1 точек не те").arg(diff)));
                // выход LaMa старого Transbik: оригинал, под маской — его заливка
                CvLike::Rgb net = orig;
                const QImage lw = QImage(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/lama/") + QFileInfo(name).completeBaseName() + ".png")
                                      .convertToFormat(QImage::Format_RGB888);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        if (hole.at(x0 + x, y0 + y))
                            std::copy_n(lw.constScanLine(y) + x * 3, 3, net.at(x0 + x, y0 + y));
                QCOMPARE(QString(QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(net.px.data()), qsizetype(net.px.size())),
                                                          QCryptographicHash::Sha256).toHex()), g["lamaSha"].toString());
                t.restart();
                const CvLike::Rgb before = out;
                const QList<QRect> eb = Clean::pasteRegions(orig, net, hard, out, others);
                pasteMs += t.nsecsElapsed() / 1e6;
                const QJsonArray we = g["eboxes"].toArray();
                QCOMPARE(eb.size(), int(we.size()));
                for (int k = 0; k < eb.size(); ++k) {
                    const QJsonArray r = we[k].toArray();
                    QCOMPARE(eb[k], QRect(r[0].toInt(), r[1].toInt(), r[2].toInt(), r[3].toInt()));
                }
                hardN += int(hard.size());
            }
            // чистая страница: вклейка с мягким краем (размытие Гаусса во float — на последнем знаке точка может
            // разойтись на 1). Ждём: точки, которые вклейка старого Transbik поменяла, — как у него
            // (tests/golden/lama/<имя>_clean.png), остальные — как до вклейки (у нас — после заливки простых пузырей)
            const QByteArray sha = QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(out.px.data()), qsizetype(out.px.size())),
                                                            QCryptographicHash::Sha256).toHex();
            if (sha != g["clean"].toString().toLatin1()) {
                QVERIFY2(g.contains("pasteRect"), qPrintable(name + ": вклейки у старого нет, а страница другая"));
                CvLike::Rgb want = c.clean;
                const QJsonArray pr = g["pasteRect"].toArray();
                const int px0 = pr[0].toInt(), py0 = pr[1].toInt(), pw = pr[2].toInt(), ph = pr[3].toInt();
                const QByteArray pb = QByteArray::fromBase64(g["paste"].toString().toLatin1());
                const QImage cw = QImage(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/lama/") + QFileInfo(name).completeBaseName() + "_clean.png")
                                      .convertToFormat(QImage::Format_RGB888);
                QCOMPARE(cw.size(), QSize(pw, ph));
                for (int y = 0; y < ph; ++y)
                    for (int x = 0; x < pw; ++x) {
                        const int k = y * pw + x;
                        if ((uint8_t(pb[k / 8]) >> (7 - k % 8)) & 1)
                            std::copy_n(cw.constScanLine(y) + x * 3, 3, want.at(px0 + x, py0 + y));
                    }
                long off = 0;
                for (size_t k = 0; k < out.px.size(); ++k) {
                    const int d = std::abs(int(out.px[k]) - int(want.px[k]));
                    blendMax = std::max<long>(blendMax, d);
                    off += d > 0;
                }
                QVERIFY2(blendMax <= 1, qPrintable(name + QString(": вклейка отличается от старой на %1").arg(blendMax)));
                blendDiff += off;
            }
            ++pages;
        }
        qInfo().noquote() << QString("чистка LaMa на %1 стр.: фраз для нейросети %2, точек маски %3 — маска и рамки стёртого совпали со старым Transbik; "
                                     "чистая страница: %4 значений отличаются, не больше чем на %5; маска %6 мс, вклейка %7 мс на страницу")
                                 .arg(pages).arg(hardN).arg(holePts).arg(blendDiff).arg(blendMax).arg(holeMs / pages, 0, 'f', 1).arg(pasteMs / pages, 0, 'f', 1);
    }
    // Тело пузыря: что программа узнаёт как пузырь по форме (Clean::bubbleBody)
    void bubbleBodyShape() {
        const int W = 400, H = 300;
        auto ellipse = [&](CvLike::Gray &m, double cx, double cy, double rx, double ry) {
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    if ((x - cx) * (x - cx) / (rx * rx) + (y - cy) * (y - cy) / (ry * ry) <= 1)
                        m.at(x, y) = 1;
        };
        auto count = [](const CvLike::Gray &m, int x0, int y0, int x1, int y1) {
            long n = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x)
                    n += m.at(x, y) != 0;
            return n;
        };
        // 1) обычный круглый пузырь — тело почти целиком весь пузырь
        CvLike::Gray one(W, H);
        ellipse(one, 200, 150, 120, 80);
        const auto b1 = Clean::bubbleBody(one, 200, 150, 140, 60);
        QVERIFY(b1.has_value());
        QVERIFY(count(*b1, 0, 0, W, H) >= 0.97 * count(one, 0, 0, W, H));
        // 2) пузырь, открытый в поле страницы: слева полоса во всю высоту — не пузырь
        CvLike::Gray edge(W, H);
        ellipse(edge, 170, 150, 120, 70);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < 45; ++x)
                edge.at(x, y) = 1;
        const auto b2 = Clean::bubbleBody(edge, 170, 150, 140, 60);
        QVERIFY(b2.has_value());
        QCOMPARE(count(*b2, 0, 0, 45, H), 0L);                         // полосы нет
        QVERIFY(count(*b2, 45, 0, W, H) >= 0.95 * count(edge, 45, 0, W, H)); // пузырь на месте
        // 3) сдвоенный пузырь: остаётся половинка с текстом
        CvLike::Gray two(W, H);
        ellipse(two, 120, 150, 90, 70);
        ellipse(two, 290, 150, 90, 70);
        const auto b3 = Clean::bubbleBody(two, 120, 150, 100, 50);
        QVERIFY(b3.has_value());
        QVERIFY(count(*b3, 0, 0, 180, H) >= 0.95 * count(two, 0, 0, 180, H));
        QCOMPARE(count(*b3, 240, 0, W, H), 0L);
        // 4) хвостик (узкий клин) не в счёт
        CvLike::Gray tail(W, H);
        ellipse(tail, 200, 120, 120, 70);
        for (int y = 190; y < 290; ++y)
            for (int x = 190 - (290 - y) / 10; x < 200 + (290 - y) / 10; ++x)
                tail.at(x, y) = 1;
        const auto b4 = Clean::bubbleBody(tail, 200, 120, 140, 50);
        QVERIFY(b4.has_value());
        QCOMPARE(count(*b4, 0, 220, W, H), 0L);
        // 6) белый пузырь и прилипший к нему кремовый фон (похожий цвет, место нашлось вместе): остаётся только пузырь
        {
            CvLike::Rgb page{W, H, std::vector<uint8_t>(size_t(W) * H * 3, 0)};
            CvLike::Gray loose(W, H);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const bool bubble = (x - 140.0) * (x - 140.0) / (110.0 * 110.0) + (y - 150.0) * (y - 150.0) / (80.0 * 80.0) <= 1;
                    const bool cream = x >= 200;
                    uint8_t *p = page.at(x, y);
                    if (bubble) { p[0] = p[1] = p[2] = 252; }
                    else if (cream) { p[0] = 250; p[1] = 240; p[2] = 215; }
                    else { p[0] = 60; p[1] = 80; p[2] = 120; }
                    loose.at(x, y) = bubble || cream;
                }
            const CvLike::Gray only = Clean::sameColor(page, loose, QRectF(80, 120, 120, 60), 20.0f);
            QCOMPARE(count(only, 260, 0, W, H), 0L);                       // крем не в счёт
            QVERIFY(count(only, 0, 0, 250, H) >= 0.97 * count(loose, 0, 0, 200, H));   // пузырь цел
        }
        // 5) место меньше текста — тело не находится, место остаётся как было
        CvLike::Gray small(W, H);
        ellipse(small, 200, 150, 30, 20);
        QVERIFY(!Clean::bubbleBody(small, 200, 150, 80, 50).has_value());
    }
    // «Старт» на странице (Insert): простые пузыри стираются заливкой, остальное ждёт нейросети, перевод встаёт
    // туда, где оригинал стёрт; страница записывается документом со слоями «Фраза» и читается обратно.
    // Страницы Pepper&Carrot (TRANSBIK_PC); готовые страницы — в TRANSBIK_PC/insert для проверки на глаз
    void insertPeppercarrot() {
        const QString dir = qEnvironmentVariable("TRANSBIK_PC");
        if (dir.isEmpty())
            QSKIP("нет страниц Pepper&Carrot (TRANSBIK_PC, tools/get_peppercarrot.py)");
        QFile pf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/pc_phrases.json")), gf(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/clean.json"));
        QVERIFY(pf.open(QIODevice::ReadOnly) && gf.open(QIODevice::ReadOnly));
        const QJsonObject phr = QJsonDocument::fromJson(pf.readAll()).object()["pages"].toObject();
        const QJsonObject gold = QJsonDocument::fromJson(gf.readAll()).object()["pages"].toObject();
        const Insert::Fonts fonts = Insert::defaultFonts();
        QVERIFY2(!fonts.dialog.isEmpty() && !fonts.sfx.isEmpty(), "нет стандартных шрифтов");
        // перевод — русский текст примерно той же длины, что оригинал
        const QStringList pool{QStringLiteral("ОЙ, Я ЗАСНУЛА С ОТКРЫТЫМ ОКНОМ, ОПЯТЬ..."), QStringLiteral("КАК ЖЕ ВЕТРЕНО!"),
                               QStringLiteral("ПОЧЕМУ Я ВИЖУ КОМОНУ ИЗ ОКНА?"), QStringLiteral("БУМ!"), QStringLiteral("ТЫ ГДЕ, ПЕППЕР?"),
                               QStringLiteral("ВОТ ЭТО ДА!"), QStringLiteral("СКОРЕЕ, У НАС МАЛО ВРЕМЕНИ!"), QStringLiteral("ХРУСТЬ")};
        QDir().mkpath(dir + "/insert");
        QTemporaryDir tmp;
        Project project;
        QVERIFY(project.open(tmp.path()));
        int pages = 0, erased = 0, waiting = 0, placed = 0, unfit = 0, warned = 0;
        double cleanMs = 0, placeMs = 0;
        for (auto pit = phr.begin(); pit != phr.end(); ++pit) {
            const QImage img(dir + "/en/" + pit.key());
            QVERIFY(!img.isNull());
            const CvLike::Rgb orig = CvLike::Rgb::from(img);
            QList<Insert::Phrase> items;
            int k = 0;
            for (const QJsonValue &v : pit.value().toArray()) {
                const QJsonObject o = v.toObject();
                const QJsonArray bb = o["bbox"].toArray();
                Insert::Phrase p;
                p.item.n = o["n"].toInt();
                p.item.bbox = QRect(bb[0].toInt(), bb[1].toInt(), bb[2].toInt(), bb[3].toInt());
                p.item.cls = o["cls"].toString();
                p.item.kind = o["kind"].toString();
                p.item.orient = o["orient"].toString();
                p.item.en = o["en"].toString();
                p.item.ru = pool[k++ % pool.size()];
                p.erase = p.insert = true;
                items << p;
            }
            QElapsedTimer t;
            t.start();
            const Insert::Cleaned c = Insert::clean(orig, items, true);
            cleanMs += t.nsecsElapsed() / 1e6;
            // стёрто заливкой ровно то же, что в эталоне чистки старого Transbik
            const QJsonArray want = gold[pit.key()].toArray();
            for (int i = 0; i < items.size(); ++i) {
                const QJsonObject w = want[i].toObject();
                const bool fast = w["fill"].toBool() && !w["missed"].toBool() && pit.value().toArray()[i].toObject()["simple"].toBool();
                QVERIFY2((items[i].item.cleaned == QLatin1String("fast")) == fast, qPrintable(QString("%1 № %2: чистка").arg(pit.key()).arg(items[i].item.n)));
                QCOMPARE(c.waiting.contains(items[i].item.n), !fast);
            }
            t.restart();
            const QList<Insert::Placed> out = Insert::place(orig, c.clean, items, fonts);
            placeMs += t.nsecsElapsed() / 1e6;
            QSet<int> seen;
            for (const Insert::Placed &p : out) {
                const QString where = QString("%1 № %2").arg(pit.key()).arg(p.n);
                QVERIFY2(!p.image.isNull() && !p.box.isEmpty(), qPrintable(where + ": перевод не нарисован"));
                QVERIFY2(QRect(0, 0, orig.w, orig.h).contains(p.box), qPrintable(where + ": перевод за краем страницы"));
                QVERIFY2(!p.lines.isEmpty() && p.size > 0, qPrintable(where + ": нет строк"));
                seen << p.n;
                unfit += !p.fits;
                warned += !p.warn.isEmpty();
            }
            for (const Insert::Phrase &p : items)   // перевод стоит ровно у стёртых фраз
                QCOMPARE(seen.contains(p.item.n), p.item.cleaned == QLatin1String("fast"));
            // документ страницы: оригинал, чистая, слои «Фраза» — записать и прочитать
            PageDoc::Doc doc;
            doc.size = QSize(orig.w, orig.h);
            Layer o0;
            o0.id = "original";
            o0.role = "original";
            o0.name = "Оригинал";
            doc.layers.push_back(o0);
            doc.layers.push_back(raster("clean", c.clean.toImage().convertToFormat(QImage::Format_RGBA8888)));
            doc.layers.back().role = "clean";
            for (const Insert::Placed &p : out) {
                Layer l = raster(QString("p%1").arg(p.n), p.image, p.pos);
                l.role = "phrase";
                l.phrase = p.n;
                doc.layers.push_back(l);
            }
            doc.info = QJsonObject{{"placed", int(out.size())}, {"waiting", int(c.waiting.size())}};
            const QString pid = QString::number(pages + 1);
            QVERIFY(PageDoc::save(project, pid, doc));
            PageDoc::Doc back;
            QVERIFY(PageDoc::load(project, pid, back));
            QCOMPARE(back.layers.size(), doc.layers.size());
            QCOMPARE(back.info, doc.info);
            for (size_t i = 2; i < doc.layers.size(); ++i) {
                QCOMPARE(back.layers[i].role, QStringLiteral("phrase"));
                QCOMPARE(back.layers[i].phrase, doc.layers[i].phrase);
                QCOMPARE(back.layers[i].pos, doc.layers[i].pos);
                QCOMPARE(back.layers[i].image, doc.layers[i].image);
            }
            std::vector<Layer> stack(back.layers.begin() + 1, back.layers.end());
            const QImage page = Compositor::flatten(stack, doc.size, Qt::white);
            QVERIFY(page.save(dir + "/insert/" + pit.key().replace(".jpg", ".png")));
            ++pages;
            erased += int(items.size() - c.waiting.size());
            waiting += int(c.waiting.size());
            placed += int(out.size());
        }
        qInfo().noquote() << QString("«Старт» на %1 стр.: стёрто заливкой %2 фраз, ждут нейросети %3, перевод вставлен %4 (не поместилось по правилам %5, "
                                     "с предупреждением %6); чистка %7 мс на страницу, разбор и вставка %8 мс на фразу")
                                 .arg(pages).arg(erased).arg(waiting).arg(placed).arg(unfit).arg(warned)
                                 .arg(cleanMs / std::max(1, pages), 0, 'f', 1).arg(placeMs / std::max(1, placed), 0, 'f', 1);
    }
    // Картинка «С номерами»: уменьшение до 1800 по длинной стороне, красные рамки, номера в плашках не за краем
    void numberedImage() {
        QFile ff(QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf"));
        QVERIFY(ff.open(QIODevice::ReadOnly));
        const QByteArray font = ff.readAll();
        QImage page(3000, 2000, QImage::Format_RGB32);
        page.fill(QColor(240, 240, 240));
        const QList<Numbered::Item> items{{7, 600, 400, 900, 300}, {123, 0, 0, 300, 200}, {9, 2700, 1800, 300, 200}};
        const QImage out = Numbered::render(page, items, font);
        QCOMPARE(out.size(), QSize(1800, 1200));
        const double s = 0.6;
        const int fs = std::max(16, int(1200 * 0.022)); // 26
        const int lw = std::max(2, fs / 9);             // 2
        auto red = [](QRgb c) { return qRed(c) > 230 && qGreen(c) < 30 && qBlue(c) > 40 && qBlue(c) < 80; };
        // рамка фразы 7: линия внутри рамки, на нижнем крае и правом крае
        QVERIFY(red(out.pixel(int(600 * s + 300), int((400 + 300) * s) - lw / 2 - 1)));
        QVERIFY(red(out.pixel(int((600 + 900) * s) - 1, int(400 * s + 100))));
        QVERIFY(!red(out.pixel(int((600 + 900) * s) + 2, int(400 * s + 100)))); // снаружи рамки — фон
        // плашки: белые цифры внутри красной плашки; у углов страницы плашка прижата и не обрезана
        int white = 0, redBox = 0;
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 80; ++x) {
                const QRgb c = out.pixel(x, y);
                white += qRed(c) > 245 && qGreen(c) > 245 && qBlue(c) > 245;
                redBox += red(c);
            }
        QVERIFY2(white > 60 && redBox > 300, qPrintable(QStringLiteral("белых %1, красных %2").arg(white).arg(redBox)));
        // у правого нижнего угла плашка номера 9 не выходит за край — справа внизу есть красное у самой рамки
        QVERIFY(red(out.pixel(1799 - lw / 2, 1199 - lw / 2)));
        // страница меньше 1800 — не увеличивается
        QCOMPARE(Numbered::render(QImage(1200, 1700, QImage::Format_RGB32), {}, font).size(), QSize(1200, 1700));
        // для сравнения со старым Transbik (только у разработчика): TRANSBIK_NUMBERED_CASES — JSON [{page, out, items:[[n,x,y,w,h]]}]
        const QString cases = qEnvironmentVariable("TRANSBIK_NUMBERED_CASES");
        if (!cases.isEmpty()) {
            QFile cf(cases);
            QVERIFY(cf.open(QIODevice::ReadOnly));
            for (const QJsonValue v : QJsonDocument::fromJson(cf.readAll()).array()) {
                const QJsonObject o = v.toObject();
                QList<Numbered::Item> its;
                for (const QJsonValue iv : o.value("items").toArray()) {
                    const QJsonArray a = iv.toArray();
                    its << Numbered::Item{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toInt()};
                }
                QVERIFY(Numbered::render(QImage(o.value("page").toString()), its, font).save(o.value("out").toString(), "JPG", Numbered::kJpegQuality));
            }
        }
    }

    // ---- Режимы наложения: числа, которые даёт Photoshop ----
    void blendChannels() {
        using Blend::channel;
        QVERIFY(feq(channel(Mode::Multiply, 0.5f, 0.5f), 0.25f));
        QVERIFY(feq(channel(Mode::Screen, 0.5f, 0.5f), 0.75f));
        QVERIFY(feq(channel(Mode::Darken, 0.2f, 0.7f), 0.2f));
        QVERIFY(feq(channel(Mode::Lighten, 0.2f, 0.7f), 0.7f));
        QVERIFY(feq(channel(Mode::LinearBurn, 0.6f, 0.7f), 0.3f));
        QVERIFY(feq(channel(Mode::LinearBurn, 0.2f, 0.3f), 0.0f));
        QVERIFY(feq(channel(Mode::LinearDodge, 0.6f, 0.7f), 1.0f));
        QVERIFY(feq(channel(Mode::LinearDodge, 0.2f, 0.3f), 0.5f));
        QVERIFY(feq(channel(Mode::ColorDodge, 0.25f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::ColorDodge, 0.0f, 1.0f), 0.0f));   // чёрное остаётся чёрным
        QVERIFY(feq(channel(Mode::ColorDodge, 0.3f, 1.0f), 1.0f));
        QVERIFY(feq(channel(Mode::ColorBurn, 0.75f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::ColorBurn, 1.0f, 0.0f), 1.0f));    // белое остаётся белым
        QVERIFY(feq(channel(Mode::ColorBurn, 0.6f, 0.0f), 0.0f));
        QVERIFY(feq(channel(Mode::Overlay, 0.25f, 0.5f), 0.25f));    // серый 50% сверху ничего не меняет
        QVERIFY(feq(channel(Mode::Overlay, 0.75f, 0.5f), 0.75f));
        QVERIFY(feq(channel(Mode::Overlay, 0.25f, 1.0f), 0.5f));
        QVERIFY(feq(channel(Mode::HardLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::HardLight, 0.5f, 0.25f), 0.25f));
        QVERIFY(feq(channel(Mode::SoftLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::SoftLight, 0.5f, 0.0f), 0.25f));
        QVERIFY(feq(channel(Mode::SoftLight, 0.25f, 1.0f), 0.5f));   // корень из 0,25
        QVERIFY(feq(channel(Mode::VividLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::LinearLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::LinearLight, 0.3f, 0.75f), 0.8f));
        QVERIFY(feq(channel(Mode::PinLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::PinLight, 0.8f, 0.2f), 0.4f));
        QVERIFY(feq(channel(Mode::PinLight, 0.2f, 0.8f), 0.6f));
        QVERIFY(feq(channel(Mode::HardMix, 0.4f, 0.5f), 0.0f));
        QVERIFY(feq(channel(Mode::HardMix, 0.6f, 0.5f), 1.0f));
        QVERIFY(feq(channel(Mode::Difference, 0.2f, 0.7f), 0.5f));
        QVERIFY(feq(channel(Mode::Exclusion, 0.5f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::Exclusion, 0.2f, 1.0f), 0.8f));
        QVERIFY(feq(channel(Mode::Subtract, 0.7f, 0.2f), 0.5f));
        QVERIFY(feq(channel(Mode::Subtract, 0.2f, 0.7f), 0.0f));
        QVERIFY(feq(channel(Mode::Divide, 0.25f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::Divide, 0.5f, 0.0f), 1.0f));
        QVERIFY(feq(channel(Mode::Normal, 0.2f, 0.7f), 0.7f));
        // Ни один режим не выходит за 0…1
        for (int m = 0; m < int(Mode::Count); ++m)
            for (float b = 0; b <= 1.0f; b += 0.125f)
                for (float s = 0; s <= 1.0f; s += 0.125f) {
                    const Blend::Rgb c = Blend::color(Mode(m), {b, 1 - b, b * 0.5f}, {s, s * 0.3f, 1 - s});
                    QVERIFY2(c.r >= -1e-4f && c.r <= 1.0001f && c.g >= -1e-4f && c.g <= 1.0001f && c.b >= -1e-4f && c.b <= 1.0001f,
                             qPrintable(Blend::name(Mode(m))));
                }
    }

    void blendColors() {
        using Blend::color; using Blend::lum; using Blend::sat; using Blend::Rgb;
        const Rgb cb{0.8f, 0.4f, 0.2f}, cs{0.1f, 0.3f, 0.9f};
        QVERIFY(feq(lum(color(Mode::Luminosity, cb, cs)), lum(cs)));  // яркость — от верхнего
        QVERIFY(feq(lum(color(Mode::Color, cb, cs)), lum(cb)));       // цветность: яркость — от нижнего
        QVERIFY(feq(lum(color(Mode::Hue, cb, cs)), lum(cb)));
        QVERIFY(feq(lum(color(Mode::Saturation, cb, cs)), lum(cb)));
        const Rgb gray{0.5f, 0.5f, 0.5f};
        const Rgb sg = color(Mode::Saturation, cb, gray);             // серый сверху обесцвечивает
        QVERIFY(feq(sat(sg), 0.0f));
        const Rgb hg = color(Mode::Hue, gray, cs);                    // у серого нет насыщенности — остаётся серым
        QVERIFY(feq(sat(hg), 0.0f));
        const Rgb dk = color(Mode::DarkerColor, cb, cs);
        QVERIFY(feq(dk.r, cs.r) && feq(dk.b, cs.b));                  // целиком более тёмный цвет
        const Rgb lt = color(Mode::LighterColor, cb, cs);
        QVERIFY(feq(lt.r, cb.r) && feq(lt.b, cb.b));
    }

    void blendNames() {
        QSet<QString> keys, names;
        QSet<QByteArray> psd;
        for (int m = 0; m < int(Mode::Count); ++m) {
            keys << Blend::key(Mode(m));
            names << Blend::name(Mode(m));
            psd << Blend::psdKey(Mode(m));
            QCOMPARE(Blend::psdKey(Mode(m)).size(), 4);
            QCOMPARE(Blend::fromKey(Blend::key(Mode(m))), Mode(m));
        }
        QCOMPARE(keys.size(), 27);    // все 27 режимов Photoshop, без повторов
        QCOMPARE(names.size(), 27);
        QCOMPARE(psd.size(), 27);
        QCOMPARE(Blend::fromKey("нет такого", Mode::Multiply), Mode::Multiply);
        QCOMPARE(Blend::name(Mode::Multiply), QString("Умножение"));
    }

    // ---- Сборка слоёв ----
    void normalAndAlpha() {
        const QSize page(4, 4);
        // Пустая страница прозрачна
        NEAR(at(Compositor::flatten({}, page), 1, 1), 0, 0, 0, 0);
        NEAR(at(Compositor::flatten({}, page, Qt::white), 1, 1), 255, 255, 255, 255);
        // Полупрозрачный красный на синем
        Layer red = raster("red", solid(4, 4, QColor(255, 0, 0, 128)));
        NEAR(at(Compositor::flatten({raster("blue", solid(4, 4, Qt::blue)), red}, page), 2, 2), 128, 0, 127, 255);
        // На прозрачном остаётся сам слой
        NEAR(at(Compositor::flatten({red}, page), 2, 2), 255, 0, 0, 128);
        // Непрозрачность слоя
        Layer half = raster("half", solid(4, 4, Qt::red));
        half.opacity = 0.5f;
        NEAR(at(Compositor::flatten({raster("blue", solid(4, 4, Qt::blue)), half}, page), 0, 0), 128, 0, 128, 255);
        // Два полупрозрачных слоя на прозрачном: 50% + 50% = 75%
        Layer a = raster("a", solid(4, 4, QColor(255, 0, 0, 128))), b = raster("b", solid(4, 4, QColor(0, 0, 255, 128)));
        const QColor c = at(Compositor::flatten({a, b}, page), 0, 0);
        NEAR(c, 85, 0, 170, 192);
        // Спрятанный слой не участвует
        half.visible = false;
        NEAR(at(Compositor::flatten({raster("blue", solid(4, 4, Qt::blue)), half}, page), 0, 0), 0, 0, 255, 255);
    }

    void positionAndBounds() {
        const QSize page(6, 6);
        // Картинка 2×2 в точке (4, 5): нижний ряд за краем страницы — не падает и не красит лишнего
        const QImage out = Compositor::flatten({raster("p", solid(2, 2, Qt::green), QPoint(4, 5))}, page, Qt::white);
        NEAR(at(out, 4, 5), 0, 255, 0, 255);
        NEAR(at(out, 5, 5), 0, 255, 0, 255);
        NEAR(at(out, 3, 5), 255, 255, 255, 255);
        NEAR(at(out, 4, 4), 255, 255, 255, 255);
        // Отрицательное место
        const QImage neg = Compositor::flatten({raster("n", solid(3, 3, Qt::green), QPoint(-2, -2))}, page, Qt::white);
        NEAR(at(neg, 0, 0), 0, 255, 0, 255);
        NEAR(at(neg, 1, 0), 255, 255, 255, 255);
        // Целиком за страницей
        NEAR(at(Compositor::flatten({raster("far", solid(3, 3, Qt::green), QPoint(100, 100))}, page, Qt::white), 5, 5), 255, 255, 255, 255);
    }

    void blendOnLayers() {
        const QSize page(2, 2);
        Layer top = raster("top", solid(2, 2, QColor(128, 128, 128)));
        top.blend = Mode::Multiply;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 100, 50, 25, 255);
        // Наложение на прозрачное: показывается сам слой (накладывать не на что)
        NEAR(at(Compositor::flatten({top}, page), 0, 0), 128, 128, 128, 255);
        // Умножение с непрозрачностью 50%: середина между «как было» и «умножено»
        top.opacity = 0.5f;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 150, 75, 38, 255);
        top.opacity = 1;
        top.blend = Mode::Screen;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 228, 178, 153, 255);
        top.blend = Mode::Difference;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 72, 28, 78, 255);
    }

    void masks() {
        const QSize page(4, 1);
        Layer top = raster("top", solid(4, 1, Qt::red));
        top.mask = QImage(2, 1, QImage::Format_Grayscale8);
        top.mask.scanLine(0)[0] = 255;
        top.mask.scanLine(0)[1] = 0;
        top.maskPos = QPoint(1, 0);
        top.maskOutside = 128;
        const std::vector<Layer> stack{raster("b", solid(4, 1, Qt::blue)), top};
        QImage out = Compositor::flatten(stack, page);
        NEAR(at(out, 0, 0), 128, 0, 127, 255);   // вне маски — её «остальное» (серое 50%)
        NEAR(at(out, 1, 0), 255, 0, 0, 255);     // белое показывает
        NEAR(at(out, 2, 0), 0, 0, 255, 255);     // чёрное прячет
        NEAR(at(out, 3, 0), 128, 0, 127, 255);
        // Выключенная маска не действует
        std::vector<Layer> off = stack;
        off[1].maskEnabled = false;
        NEAR(at(Compositor::flatten(off, page), 2, 0), 255, 0, 0, 255);
    }

    void clipping() {
        const QSize page(4, 1);
        // Нижний слой занимает только левую половину; красный слой с обтравкой красит только там
        Layer base = raster("base", solid(2, 1, Qt::white));
        Layer paint = raster("paint", solid(4, 1, Qt::red));
        paint.clip = true;
        QImage out = Compositor::flatten({raster("bg", solid(4, 1, Qt::blue)), base, paint}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 255);
        NEAR(at(out, 3, 0), 0, 0, 255, 255);
        // Полупрозрачный нижний: обтравка не делает его плотнее
        Layer soft = raster("soft", solid(4, 1, QColor(255, 255, 255, 128)));
        out = Compositor::flatten({soft, paint}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 128);
        // Спрятан нижний — спрятаны и слои с обтравкой
        base.visible = false;
        out = Compositor::flatten({raster("bg", solid(4, 1, Qt::blue)), base, paint}, page);
        NEAR(at(out, 0, 0), 0, 0, 255, 255);
        // Два слоя с обтравкой подряд, второй — умножением на первый
        base.visible = true;
        Layer shade = raster("shade", solid(4, 1, QColor(128, 128, 128)));
        shade.clip = true;
        shade.blend = Mode::Multiply;
        out = Compositor::flatten({raster("bg", solid(4, 1, Qt::blue)), base, paint, shade}, page);
        NEAR(at(out, 1, 0), 128, 0, 0, 255);
        NEAR(at(out, 2, 0), 0, 0, 255, 255);
        // Обтравка у самого нижнего слоя стопки — обычный слой
        Layer lonely = raster("lonely", solid(4, 1, Qt::green));
        lonely.clip = true;
        NEAR(at(Compositor::flatten({lonely}, page), 0, 0), 0, 255, 0, 255);
    }

    void groups() {
        const QSize page(2, 2);
        const Layer bg = raster("bg", solid(2, 2, QColor(200, 100, 50)));
        Layer mul = raster("mul", solid(2, 2, QColor(128, 128, 128)));
        mul.blend = Mode::Multiply;
        Layer g;
        g.kind = Layer::Kind::Group;
        g.id = "g";
        g.children = {mul};
        // Сквозная группа: умножение действует на то, что под группой
        g.passThrough = true;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 100, 50, 25, 255);
        // Обычная группа: внутри накладывать не на что, группа ложится как серая картинка
        g.passThrough = false;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 128, 128, 128, 255);
        // Непрозрачность сквозной группы: середина между «без группы» и «с группой»
        g.passThrough = true;
        g.opacity = 0.5f;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 150, 75, 38, 255);
        // Непрозрачность обычной группы
        g.passThrough = false;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 164, 114, 89, 255);
        // Спрятанная группа прячет всё внутри
        g.visible = false;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 200, 100, 50, 255);
        // Маска группы действует на всё внутри; сквозная группа на прозрачном
        g.visible = true;
        g.opacity = 1;
        g.passThrough = true;
        g.children = {raster("r", solid(2, 2, Qt::red))};
        g.mask = QImage(2, 2, QImage::Format_Grayscale8);
        g.mask.fill(0);
        g.mask.scanLine(0)[0] = 255;
        QImage out = Compositor::flatten({g}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 255);
        NEAR(at(out, 1, 1), 0, 0, 0, 0);
        // Группа в группе
        Layer outer;
        outer.kind = Layer::Kind::Group;
        outer.id = "outer";
        outer.children = {g};
        out = Compositor::flatten({bg, outer}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 255);
        NEAR(at(out, 1, 1), 200, 100, 50, 255);
        // Слой с обтравкой по группе
        Layer tint = raster("tint", solid(2, 2, Qt::green));
        tint.clip = true;
        out = Compositor::flatten({bg, g, tint}, page);
        NEAR(at(out, 0, 0), 0, 255, 0, 255);
        NEAR(at(out, 1, 1), 200, 100, 50, 255);
    }

    // ---- Страницы и слои в проекте главы ----
    void pageIds() {
        using P = Project::Page;
        const QByteArray h1("hash-1"), h2("hash-2"), h3("hash-3");
        const QList<P> known{{"1.png", 10, 100, h1, "pid-a"}, {"2.png", 20, 200, h2, "pid-b"}, {"3.png", 30, 300, h3, "pid-c"}};
        // Ничего не менялось: номера и отпечатки прежние (отпечаток заново считать не нужно)
        QList<P> r = Project::reconcile({{"1.png", 10, 100, {}, {}}, {"2.png", 20, 200, {}, {}}, {"3.png", 30, 300, {}, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-a"));
        QCOMPARE(r[2].pid, QString("pid-c"));
        QCOMPARE(r[1].hash, h2);
        // Файл переименовали и страницы переставили: страница узнаётся по содержимому
        r = Project::reconcile({{"b.png", 20, 999, h2, {}}, {"a.png", 10, 998, h1, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-b"));
        QCOMPARE(r[1].pid, QString("pid-a"));
        // Файл заменили другим с тем же именем (пересохранили): страница та же, отпечаток — новый (пустой до пересчёта)
        r = Project::reconcile({{"1.png", 11, 555, {}, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-a"));
        QVERIFY(r[0].hash.isEmpty());
        // Новая страница получает новый номер, старые его не теряют
        r = Project::reconcile({{"0.png", 5, 50, {}, {}}, {"1.png", 10, 100, {}, {}}}, known);
        QVERIFY(!r[0].pid.isEmpty() && r[0].pid != "pid-a" && r[0].pid != "pid-b" && r[0].pid != "pid-c");
        QCOMPARE(r[1].pid, QString("pid-a"));
        // Два одинаковых по содержимому файла не получают один номер
        r = Project::reconcile({{"x.png", 10, 1, h1, {}}, {"y.png", 10, 2, h1, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-a"));
        QVERIFY(r[1].pid != r[0].pid && !r[1].pid.isEmpty());
        // Проект без номеров (сделан прошлой версией): все страницы получают номера
        r = Project::reconcile({{"1.png", 10, 100, {}, {}}}, {{"1.png", 10, 100, h1, {}}});
        QVERIFY(!r[0].pid.isEmpty());
        QCOMPARE(r[0].hash, h1);
    }

    void oldProjectOpens() {
        // Проект прошлой версии (схема 1, без номеров страниц и без слоёв) открывается и дополняется на месте
        QTemporaryDir dir;
        const QString file = dir.filePath("project.sqlite");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "old");
            db.setDatabaseName(file);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("CREATE TABLE meta (key TEXT PRIMARY KEY, value)"));
            QVERIFY(q.exec("CREATE TABLE pages (idx INTEGER PRIMARY KEY, file TEXT NOT NULL, size INTEGER, mtime INTEGER, hash BLOB)"));
            QVERIFY(q.exec("INSERT INTO meta VALUES('schema', 1), ('page', 4)"));
            QVERIFY(q.exec("INSERT INTO pages VALUES(0, '1.png', 10, 100, x'aabb')"));
            db.close();
        }
        QSqlDatabase::removeDatabase("old");
        Project p;
        QString err;
        QVERIFY2(p.open(dir.path(), &err), qPrintable(err));
        QCOMPARE(p.meta("schema").toInt(), Project::kSchema);
        QCOMPARE(p.meta("page").toInt(), 4);                 // прежнее на месте
        QCOMPARE(p.pages().size(), 1);
        QCOMPARE(p.pages()[0].hash, QByteArray::fromHex("aabb"));
        QVERIFY(p.pages()[0].pid.isEmpty());
        QVERIFY(p.setDoc("pid", "{}"));                      // новые таблицы появились
    }

    void docRoundTrip() {
        QTemporaryDir dir;
        PageDoc::Doc doc;
        doc.size = QSize(40, 30);
        QImage pic(7, 5, QImage::Format_RGBA8888);           // ширина не кратна 4 — проверка построчной записи
        for (int y = 0; y < 5; ++y)
            for (int x = 0; x < 7; ++x)
                pic.setPixelColor(x, y, QColor(x * 30, y * 50, x * y, 255 - x * 20));
        Layer orig = raster("orig", solid(40, 30, Qt::white));
        orig.role = "original";
        orig.name = "Оригинал";
        Layer img = raster("img", pic, QPoint(-3, 12));
        img.role = "image";
        img.name = "Картинка 1";
        img.opacity = 0.35f;
        img.blend = Mode::SoftLight;
        img.clip = true;
        img.visible = false;
        img.mask = QImage(3, 3, QImage::Format_Grayscale8);
        img.mask.fill(77);
        img.maskPos = QPoint(2, -1);
        img.maskOutside = 0;
        img.maskEnabled = false;
        Layer g;
        g.kind = Layer::Kind::Group;
        g.id = "g";
        g.name = "Группа";
        g.role = "group";
        g.passThrough = false;
        g.children = {raster("twin", pic), img};
        doc.layers = {orig, g};
        QSet<QByteArray> used;
        {
            Project p;
            QVERIFY(p.open(dir.path()));
            QVERIFY(PageDoc::save(p, "page-1", doc, &used));
            QCOMPARE(used.size(), 2);                        // одна картинка на два слоя + маска; оригинал не хранится
            QVERIFY(PageDoc::save(p, "page-1", doc));        // повторное сохранение ничего не дублирует
        }
        Project p;
        QVERIFY(p.open(dir.path()));
        PageDoc::Doc back;
        QString err;
        QVERIFY2(PageDoc::load(p, "page-1", back, &err), qPrintable(err));
        QCOMPARE(back.size, QSize(40, 30));
        QCOMPARE(back.layers.size(), size_t(2));
        QCOMPARE(back.layers[0].role, QString("original"));
        QVERIFY(back.layers[0].image.isNull());              // оригинал берётся из папки главы
        const Layer &bg = back.layers[1];
        QCOMPARE(bg.kind, Layer::Kind::Group);
        QVERIFY(!bg.passThrough);
        QCOMPARE(bg.children.size(), size_t(2));
        const Layer &bi = bg.children[1];
        QCOMPARE(bi.name, QString("Картинка 1"));
        QCOMPARE(bi.image, pic);                             // точка в точку
        QCOMPARE(bi.pos, QPoint(-3, 12));
        QVERIFY(feq(bi.opacity, 0.35f));
        QCOMPARE(bi.blend, Mode::SoftLight);
        QVERIFY(bi.clip && !bi.visible && !bi.maskEnabled);
        QCOMPARE(bi.mask, img.mask);
        QCOMPARE(bi.maskPos, QPoint(2, -1));
        QCOMPARE(bi.maskOutside, quint8(0));
        QCOMPARE(PageDoc::usedBlobs(p, "page-1"), used);
        // Собранная картинка до и после записи одна и та же
        back.layers[0].image = orig.image;
        QCOMPARE(Compositor::flatten(back.layers, back.size), Compositor::flatten(doc.layers, doc.size));
        // Уборка: слой удалили — его картинка уходит, остальное остаётся
        back.layers[1].children.clear();
        QSet<QByteArray> now;
        QVERIFY(PageDoc::save(p, "page-1", back, &now));
        QCOMPARE(p.dropBlobsExcept(now), 2);
        QCOMPARE(p.dropBlobsExcept(now), 0);
        // Нет документа и испорченный документ — понятный отказ, без падения
        PageDoc::Doc none;
        QVERIFY(!PageDoc::load(p, "нет", none, &err));
        QVERIFY(p.setDoc("bad", "не json"));
        QVERIFY(!PageDoc::load(p, "bad", none, &err));
        QVERIFY(PageDoc::unpackImage("мусор").isNull());
    }

    void dissolve() {
        const QSize page(200, 200);
        Layer d = raster("d", solid(200, 200, Qt::red));
        d.blend = Mode::Dissolve;
        d.opacity = 0.3f;
        const QImage a = Compositor::flatten({raster("bg", solid(200, 200, Qt::blue)), d}, page);
        int red = 0;
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 200; ++x) {
                const QColor c = at(a, x, y);
                QVERIFY(c == QColor(Qt::red) || c == QColor(Qt::blue)); // только целые точки, без смешения
                red += c == QColor(Qt::red);
            }
        QVERIFY2(qAbs(red / 40000.0 - 0.3) < 0.02, qPrintable(QString::number(red / 40000.0)));
        // Узор один и тот же при каждом запуске
        QCOMPARE(Compositor::flatten({raster("bg", solid(200, 200, Qt::blue)), d}, page), a);
    }

    void threadsGiveSameResult() {
        const QSize page(301, 257);
        QImage grad(301, 257, QImage::Format_RGBA8888);
        for (int y = 0; y < 257; ++y)
            for (int x = 0; x < 301; ++x)
                grad.setPixelColor(x, y, QColor(x % 256, y % 256, (x * y) % 256, (x + y) % 256));
        Layer top = raster("top", grad.flipped(Qt::Horizontal | Qt::Vertical));
        top.blend = Mode::SoftLight;
        top.opacity = 0.7f;
        Layer dis = raster("dis", solid(100, 100, Qt::yellow), QPoint(50, 60));
        dis.blend = Mode::Dissolve;
        dis.opacity = 0.5f;
        const std::vector<Layer> stack{raster("g", grad), top, dis};
        const QImage one = Compositor::flatten(stack, page, Qt::white, 1);
        QCOMPARE(Compositor::flatten(stack, page, Qt::white, 8), one);
        QCOMPARE(Compositor::flatten(stack, page, Qt::white, 3), one);
    }

    void speed() {
        // Страница 1200 × 1800, десять слоёв с разными наложениями
        const QSize page(1200, 1800);
        std::vector<Layer> stack{raster("bg", solid(1200, 1800, QColor(230, 220, 200)))};
        const Mode modes[] = {Mode::Normal, Mode::Multiply, Mode::Screen, Mode::Overlay, Mode::SoftLight,
                              Mode::Color, Mode::Luminosity, Mode::Difference, Mode::LinearLight};
        for (int i = 0; i < 9; ++i) {
            Layer l = raster(QString::number(i), solid(1200, 1800, QColor(40 * i % 256, 200 - 20 * i, 30 + 25 * i, 160)));
            l.blend = modes[i];
            l.opacity = 0.8f;
            stack.push_back(l);
        }
        QElapsedTimer t;
        t.start();
        const QImage out = Compositor::flatten(stack, page);
        qInfo() << "Сборка страницы 1200×1800 из 10 слоёв:" << t.elapsed() << "мс";
        QCOMPARE(out.size(), page);
    }
    // ---- Запись готовых файлов ----
    void exportPng() {
        const QImage page = comicPage(600, 900);
        const QByteArray d = Export::encodePng(page, 6);
        QVERIFY(!d.isEmpty());
        QCOMPARE(decoded(d).convertToFormat(QImage::Format_RGB888), page); // без потерь, точка в точку
        QVERIFY(!decoded(d).hasAlphaChannel());                              // непрозрачная страница — без лишнего канала
        // прозрачность сохраняется
        QImage a = page.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < 100; ++y)
            for (int x = 0; x < 100; ++x)
                a.setPixelColor(x, y, QColor(255, 0, 0, 100));
        const QImage back = decoded(Export::encodePng(a, 6)).convertToFormat(QImage::Format_RGBA8888);
        QCOMPARE(back, a);
        // сильное сжатие не тяжелее обычного и тоже без потерь
        const QByteArray hard = Export::encodePng(page, 9);
        QVERIFY(hard.size() <= d.size());
        QCOMPARE(decoded(hard).convertToFormat(QImage::Format_RGB888), page);
    }

    // Свой PNG (libdeflate) против прежнего (Qt): точки, прозрачность, профиль, плотность — те же, вес не больше
    void exportPngLikeQt() {
        auto rgbOf = [](const QImage &i) { return i.convertToFormat(QImage::Format_RGBA8888); };
        QList<QImage> pics;
        pics << comicPage(600, 900) << comicPage(1200, 1800);
        QImage one(1, 1, QImage::Format_RGB888);
        one.fill(QColor(10, 20, 30));
        pics << one;
        QImage tall(1, 777, QImage::Format_RGB888), wide(999, 1, QImage::Format_RGB888);
        for (int y = 0; y < 777; ++y)
            tall.setPixelColor(0, y, QColor(y % 256, (y * 7) % 256, 255 - y % 256));
        for (int x = 0; x < 999; ++x)
            wide.setPixelColor(x, 0, QColor((x * 3) % 256, x % 256, 128));
        pics << tall << wide;
        QImage noise(300, 200, QImage::Format_RGB888);
        quint32 seed = 7;
        for (int y = 0; y < 200; ++y) {
            uchar *row = noise.scanLine(y);
            for (int x = 0; x < 900; ++x) {
                seed = seed * 1664525u + 1013904223u;
                row[x] = uchar(seed >> 24);
            }
        }
        pics << noise;
        QImage glass = comicPage(400, 300).convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < 300; ++y)
            for (int x = 0; x < 400; ++x)
                if ((x / 20 + y / 20) % 3 == 0)
                    glass.setPixelColor(x, y, QColor(x % 256, y % 256, 50, (x + y) % 256));
        pics << glass;
        QImage opaqueAlpha = comicPage(300, 200).convertToFormat(QImage::Format_ARGB32); // канал есть, но всё непрозрачно — пишется без канала
        pics << opaqueAlpha << comicPage(200, 100).convertToFormat(QImage::Format_Grayscale8);
        Export::Meta m;
        m.colorSpace = QColorSpace(QColorSpace::AdobeRgb);
        m.dotsPerMeterX = m.dotsPerMeterY = 11811;
        qint64 mine = 0, qt = 0;
        for (int i = 0; i < pics.size(); ++i)
            for (int level : {6, 9})
                for (bool withMeta : {false, true}) {
                    const QImage &pic = pics[i];
                    const QByteArray a = Export::encodePng(pic, level, withMeta ? m : Export::Meta{}), b = Export::encodePngQt(pic, level, withMeta ? m : Export::Meta{});
                    QVERIFY(a.startsWith("\x89PNG\r\n\x1a\n"));
                    const QImage da = decoded(a), db = decoded(b);
                    const QString what = QString("картинка %1, сила %2%3").arg(i).arg(level).arg(withMeta ? ", с профилем" : "");
                    QVERIFY2(!da.isNull(), qPrintable(what));
                    QVERIFY2(rgbOf(da) == rgbOf(db), qPrintable(what));
                    QCOMPARE(da.hasAlphaChannel(), db.hasAlphaChannel());
                    QCOMPARE(da.dotsPerMeterX(), db.dotsPerMeterX());
                    QCOMPARE(da.dotsPerMeterY(), db.dotsPerMeterY());
                    QCOMPARE(da.colorSpace(), db.colorSpace());
                    if (withMeta)
                        QCOMPARE(da.colorSpace().description(), QString("Adobe RGB"));
                    if (i != 5) { // шум не сжимается ни тем, ни другим
                        mine += a.size();
                        qt += b.size();
                    }
                    QVERIFY2(a.size() <= b.size() * 1.02 + 200, qPrintable(QString("%1: %2 против %3 байт").arg(what).arg(a.size()).arg(b.size())));
                }
        qInfo().noquote() << QString("вес своего PNG к Qt: %1").arg(double(mine) / qt, 0, 'f', 3);
        QVERIFY(mine <= qt);
        // строгая проверка файла сторонней читалкой не нужна: Qt (libpng) проверяет контрольные суммы всех блоков
    }

    // Фильтры строк PNG по 16 байт сразу — байт в байт как простым способом
    void pngFilterSimd() {
        quint32 seed = 99;
        auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 24; };
        int checked = 0;
        for (int bpp : {3, 4})
            for (int w : {1, 2, 3, 5, 6, 7, 11, 16, 17, 31, 64, 101, 257}) {
                QImage img(w, 9, bpp == 4 ? QImage::Format_RGBA8888 : QImage::Format_RGB888);
                for (int y = 0; y < 9; ++y) {
                    uchar *row = img.scanLine(y);
                    for (int x = 0; x < w * bpp; ++x)
                        row[x] = y < 3 ? uchar(rnd()) : y < 6 ? uchar((x * 37 + y * 11) % 256) : uchar(x % 2 ? 0 : 255);
                }
                QCOMPARE(Export::detail::pngFilteredRows(img, bpp, true), Export::detail::pngFilteredRows(img, bpp, false));
                ++checked;
            }
        const QImage page = comicPage(1200, 1800).convertToFormat(QImage::Format_RGB888);
        QCOMPARE(Export::detail::pngFilteredRows(page, 3, true), Export::detail::pngFilteredRows(page, 3, false));
        // все тройки a, b, c — Paeth без ошибки на краях чисел
        QImage all(256 * 3, 3, QImage::Format_RGB888);
        for (int c = 0; c < 256; c += 5) {
            for (int x = 0; x < 256 * 3; ++x) {
                all.scanLine(0)[x] = uchar(c);
                all.scanLine(1)[x] = uchar(x / 3);
                all.scanLine(2)[x] = uchar((x / 3 * 7 + c) % 256);
            }
            QCOMPARE(Export::detail::pngFilteredRows(all, 3, true), Export::detail::pngFilteredRows(all, 3, false));
        }
        qInfo().noquote() << QString("сверено картинок: %1").arg(checked + 1 + 52);
    }

    void exportJpg() {
        const QImage page = comicPage(600, 900);
        const QByteArray hi = Export::encodeJpg(page, 90), lo = Export::encodeJpg(page, 50), top = Export::encodeJpg(page, 100);
        QVERIFY(!hi.isEmpty() && !lo.isEmpty() && !top.isEmpty());
        QCOMPARE(decoded(hi).size(), page.size());
        // цветность как в Photoshop: от 51 полная, ниже половинная; файл прогрессивный
        QCOMPARE(jpgInfo(hi).h, 1);
        QCOMPARE(jpgInfo(hi).v, 1);
        QCOMPARE(jpgInfo(Export::encodeJpg(page, 51)).h, 1);
        QCOMPARE(jpgInfo(lo).h, 2);
        QCOMPARE(jpgInfo(lo).v, 2);
        QVERIFY(jpgInfo(hi).progressive);
        // выше качество — тяжелее файл и ближе к странице
        QVERIFY(lo.size() < hi.size() && hi.size() < top.size());
        const double pLo = Export::psnr(page, decoded(lo)), pHi = Export::psnr(page, decoded(hi)), pTop = Export::psnr(page, decoded(top));
        QVERIFY2(pLo < pHi && pHi < pTop, qPrintable(QString("%1 %2 %3").arg(pLo).arg(pHi).arg(pTop)));
        QVERIFY2(pHi > 33, qPrintable(QString::number(pHi)));
        QVERIFY2(pTop > 45, qPrintable(QString::number(pTop)));
        // цветные буквы и линии на 90 не расплываются: заметно ближе к странице, чем у готового модуля Qt
        // (тот до 95 всегда пишет половинную цветность)
        QBuffer qtBuf;
        qtBuf.open(QIODevice::WriteOnly);
        QImageWriter qtWriter(&qtBuf, "jpg");
        qtWriter.setQuality(90);
        QVERIFY(qtWriter.write(page));
        const double pQt = Export::psnr(page, decoded(qtBuf.data()));
        QVERIFY2(pHi > pQt + 3, qPrintable(QString("наш %1, Qt %2").arg(pHi).arg(pQt)));
        // прозрачность кладётся на белое
        QImage a(64, 64, QImage::Format_RGBA8888);
        a.fill(QColor(0, 0, 0, 0));
        const QColor c = decoded(Export::encodeJpg(a, 95)).pixelColor(32, 32);
        QVERIFY(c.red() > 250 && c.green() > 250 && c.blue() > 250);
    }

    void exportWebp() {
        const QImage page = comicPage(600, 900);
        const QByteArray exact = Export::encodeWebp(page, 100, true);
        QVERIFY(!exact.isEmpty());
        QCOMPARE(decoded(exact).convertToFormat(QImage::Format_RGB888), page); // без потерь — точка в точку
        const QByteArray hi = Export::encodeWebp(page, 90, false), lo = Export::encodeWebp(page, 40, false);
        QVERIFY(!hi.isEmpty() && lo.size() < hi.size());
        QVERIFY(Export::psnr(page, decoded(lo)) < Export::psnr(page, decoded(hi)));
        // WebP с потерями всегда хранит цвет в половинном размере — на резких цветных краях он слабее JPG
        // (поэтому порог здесь — на картинке без букв: буквы на разных системах рисуются разными шрифтами)
        QImage smooth(400, 400, QImage::Format_RGB888);
        for (int y = 0; y < 400; ++y)
            for (int x = 0; x < 400; ++x)
                smooth.setPixelColor(x, y, QColor(x * 255 / 399, y * 255 / 399, (x + y) * 255 / 798));
        const double pSmooth = Export::psnr(smooth, decoded(Export::encodeWebp(smooth, 90, false)));
        QVERIFY2(pSmooth > 40, qPrintable(QString::number(pSmooth)));
        // прозрачность сохраняется
        QImage a = page.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < 100; ++y)
            for (int x = 0; x < 100; ++x)
                a.setPixelColor(x, y, QColor(255, 0, 0, 100));
        QCOMPARE(decoded(Export::encodeWebp(a, 100, true)).convertToFormat(QImage::Format_RGBA8888).pixelColor(50, 50).alpha(), 100);
    }

    void exportWeightLimit() {
        const QImage page = comicPage(600, 900);
        for (Export::Format f : {Export::Format::Jpg, Export::Format::Webp}) {
            Export::Options o;
            o.format = f;
            o.quality = 92;
            const Export::Result free = Export::encode(page, o);
            QVERIFY(free.ok && free.fits);
            QCOMPARE(free.quality, 92);
            QCOMPARE(free.tries, 1);
            QCOMPARE(free.loss, Export::Loss::None);
            // предел больше файла — ничего не меняется
            o.maxBytes = free.data.size() + 10;
            QCOMPARE(Export::encode(page, o).data, free.data);
            // предел вдвое меньше: влезает, качество — самое высокое из влезающих
            o.maxBytes = free.data.size() / 2;
            const Export::Result half = Export::encode(page, o);
            QVERIFY(half.ok && half.fits);
            QVERIFY(half.data.size() <= o.maxBytes);
            QVERIFY(half.quality < 92 && half.quality >= 1);
            const QByteArray next = f == Export::Format::Jpg ? Export::encodeJpg(page, half.quality + 1) : Export::encodeWebp(page, half.quality + 1, false);
            QVERIFY2(next.size() > o.maxBytes, "качество на ступень выше тоже влезало — подбор недобрал");
            QVERIFY(half.psnr > 0 && half.psnr < 100);
            QCOMPARE(half.loss, Export::lossOf(half.psnr));
            QVERIFY(half.tries <= 9); // деление пополам: не больше 7–8 сжатий
            // невозможный предел: отдаём самый лёгкий файл и честно говорим, что не влез
            o.maxBytes = 500;
            const Export::Result tiny = Export::encode(page, o);
            QVERIFY(tiny.ok && !tiny.fits);
            QCOMPARE(tiny.quality, 1);
            QCOMPARE(tiny.loss, Export::Loss::Strong);
        }
        // WebP без потерь не влез — остаётся без потерь, файл тот же, пометка красная
        Export::Options w;
        w.format = Export::Format::Webp;
        w.lossless = true;
        const Export::Result exact = Export::encode(page, w);
        QVERIFY(exact.ok && exact.lossless);
        w.maxBytes = exact.data.size() / 3;
        const Export::Result squeezed = Export::encode(page, w);
        QVERIFY(squeezed.ok && !squeezed.fits && squeezed.lossless);
        QCOMPARE(squeezed.data, exact.data);
        QCOMPARE(squeezed.loss, Export::Loss::Strong);
        QCOMPARE(squeezed.tries, 1);
        // PNG: без потерь всегда; не влез — честно fits = false
        Export::Options p;
        p.maxBytes = 1000;
        const Export::Result png = Export::encode(page, p);
        QVERIFY(png.ok && !png.fits && png.lossless);
        QCOMPARE(decoded(png.data).convertToFormat(QImage::Format_RGB888), page);
        QCOMPARE(png.tries, 2);
        QCOMPARE(png.loss, Export::Loss::Strong); // не влез — красный, число цветов не уменьшается
        // пороги пометки
        QCOMPARE(Export::lossOf(45), Export::Loss::None);
        QCOMPARE(Export::lossOf(36), Export::Loss::Slight);
        QCOMPARE(Export::lossOf(30), Export::Loss::Strong);
        QCOMPARE(Export::psnr(page, page), 100.0);
    }

    void exportMeta() {
        // цветовой профиль и плотность едут в файл: цвета не сдвигаются
        const QImage page = comicPage(200, 300);
        Export::Meta m;
        m.colorSpace = QColorSpace(QColorSpace::DisplayP3);
        m.dotsPerMeterX = m.dotsPerMeterY = 11811; // 300 точек на дюйм
        const QImage png = decoded(Export::encodePng(page, 6, m));
        QCOMPARE(png.colorSpace().primaries(), QColorSpace::Primaries::DciP3D65);
        QCOMPARE(png.dotsPerMeterX(), 11811);
        const QByteArray jpgData = Export::encodeJpg(page, 90, m);
        QVERIFY(jpgInfo(jpgData).icc);
        QCOMPARE(decoded(jpgData).colorSpace().primaries(), QColorSpace::Primaries::DciP3D65);
        QVERIFY(qAbs(decoded(jpgData).dotsPerMeterX() - 11811) <= 100);
        const QByteArray webpData = Export::encodeWebp(page, 90, false, m);
        QVERIFY(webpData.contains("ICCP"));
        QCOMPARE(decoded(webpData).size(), page.size());
        // без профиля блока нет
        QVERIFY(!jpgInfo(Export::encodeJpg(page, 90)).icc);
        QVERIFY(!Export::encodeWebp(page, 90, false).contains("ICCP"));
    }

    void exportWriteFile() {
        QTemporaryDir dir;
        const QString path = dir.filePath("1.png");
        QVERIFY(Export::writeFile(path, "первый"));
        QVERIFY(Export::writeFile(path, "второй"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("второй"));
        QString err;
        QVERIFY(!Export::writeFile(dir.filePath("нет такой папки/1.png"), "x", &err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1); // временных файлов не осталось
        QCOMPARE(Export::extension(Export::Format::Jpg), QString("jpg"));
    }

    void exportSpeed() {
        const QImage page = comicPage();
        auto run = [&](const char *name, Export::Options o) {
            QElapsedTimer t;
            t.start();
            const Export::Result r = Export::encode(page, o);
            qInfo().noquote() << QString("Запись 1200×1800 %1: %2 мс, %3 КБ, сжатий %4, качество %5").arg(name).arg(t.elapsed()).arg(r.data.size() / 1024).arg(r.tries).arg(r.quality);
            QVERIFY(r.ok);
        };
        Export::Options o;
        run("PNG", o);
        o.format = Export::Format::Jpg;
        run("JPG 90", o);
        o.maxBytes = 300 * 1024;
        run("JPG с пределом 300 КБ", o);
        o = {};
        o.format = Export::Format::Webp;
        run("WebP 90", o);
        o.lossless = true;
        run("WebP без потерь", o);
        o.lossless = false;
        o.maxBytes = 200 * 1024;
        run("WebP с пределом 200 КБ", o);
    }
    // ---- Запись главы: кнопка «Релиз» ----
    void releaseChapter() {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("Transbik/Готово"));
        // у каждой страницы свой цвет — по нему видно, чей файл
        QHash<QString, QColor> colors{{"a", Qt::red}, {"b", Qt::green}, {"c", Qt::blue}, {"d", Qt::yellow}};
        QSet<QString> broken;
        QAtomicInt renders;
        auto render = [&](const QString &pid, Export::Meta *) {
            renders.ref();
            if (broken.contains(pid))
                return QImage();
            QImage img(40, 60, QImage::Format_RGB888);
            img.fill(colors.value(pid));
            return img;
        };
        auto colorOf = [&](const QString &file) {
            QImage img(QDir(dir).filePath(file));
            return img.isNull() ? QColor() : img.pixelColor(5, 5);
        };
        auto files = [&] { return QDir(dir).entryList(QDir::Files, QDir::Name); };
        auto closeTo = [](QColor a, QColor b) { return qAbs(a.red() - b.red()) < 12 && qAbs(a.green() - b.green()) < 12 && qAbs(a.blue() - b.blue()) < 12; };
        Export::Options png;
        Export::Options jpg;
        jpg.format = Export::Format::Jpg;
        QList<Release::Record> rec;
        auto run = [&](const QList<Release::Page> &pages, const QList<Export::Options> &formats) {
            const Release::Plan p = Release::plan(pages, formats, rec, files());
            const Release::Outcome o = Release::apply(dir, p, rec, render, 3);
            rec = o.records;
            return std::make_pair(p, o);
        };
        QList<Release::Page> pages{{"a", "1"}, {"b", "1"}, {"c", "1"}};

        // первая запись: папка создаётся, страницы 1, 2, 3
        auto [p1, o1] = run(pages, {png});
        QCOMPARE(p1.pagesToWrite, 3);
        QVERIFY(o1.ok());
        QCOMPARE(o1.written, 3);
        QCOMPARE(files(), QStringList({"1.png", "2.png", "3.png"}));
        QCOMPARE(colorOf("2.png"), QColor(Qt::green));
        QCOMPARE(rec.size(), 3);
        // ничего не менялось — делать нечего, страницы даже не собираются
        renders = 0;
        auto [p2, o2] = run(pages, {png});
        QVERIFY(p2.empty());
        QCOMPARE(int(renders), 0);
        QCOMPARE(rec.size(), 3);

        // изменилась одна страница — пишется только она
        const QDateTime before = QFileInfo(QDir(dir).filePath("1.png")).lastModified();
        pages[1].stamp = "2";
        colors["b"] = Qt::cyan;
        auto [p3, o3] = run(pages, {png});
        QCOMPARE(p3.pagesToWrite, 1);
        QCOMPARE(o3.written, 1);
        QCOMPARE(colorOf("2.png"), QColor(Qt::cyan));
        QCOMPARE(QFileInfo(QDir(dir).filePath("1.png")).lastModified(), before);

        // в начало добавили страницу: готовые переименовываются, пишется только новая
        pages.prepend({"d", "1"});
        auto [p4, o4] = run(pages, {png});
        QCOMPARE(p4.writes.size(), 1);
        QCOMPARE(p4.renames.size(), 3);
        QVERIFY(o4.ok());
        QCOMPARE(files(), QStringList({"1.png", "2.png", "3.png", "4.png"}));
        QCOMPARE(colorOf("1.png"), QColor(Qt::yellow));
        QCOMPARE(colorOf("2.png"), QColor(Qt::red));
        QCOMPARE(colorOf("3.png"), QColor(Qt::cyan));
        QCOMPARE(colorOf("4.png"), QColor(Qt::blue));
        QVERIFY(Release::plan(pages, {png}, rec, files()).empty());

        // две страницы поменяли местами: только переименования, без записи
        pages.swapItemsAt(0, 1);
        renders = 0;
        auto [p5, o5] = run(pages, {png});
        QCOMPARE(p5.writes.size(), 0);
        QCOMPARE(o5.renamed, 2);
        QCOMPARE(int(renders), 0);
        QCOMPARE(colorOf("1.png"), QColor(Qt::red));
        QCOMPARE(colorOf("2.png"), QColor(Qt::yellow));
        QVERIFY(Release::plan(pages, {png}, rec, files()).empty());

        // чужие файлы в папке не трогаются никогда
        QVERIFY(Export::writeFile(QDir(dir).filePath("заметки.txt"), "мои"));
        QVERIFY(Export::writeFile(QDir(dir).filePath("9.png"), "чужой"));

        // включили ещё JPG: дописываются JPG всех страниц, PNG не трогаются
        auto [p6, o6] = run(pages, {png, jpg});
        QCOMPARE(p6.writes.size(), 4);
        QCOMPARE(p6.pagesToWrite, 4);
        QVERIFY(o6.ok());
        QVERIFY(files().contains("3.jpg") && files().contains("3.png"));
        QVERIFY(closeTo(colorOf("1.jpg"), Qt::red));

        // сменили качество JPG — JPG пишутся заново, PNG нет
        jpg.quality = 70;
        auto [p7, o7] = run(pages, {png, jpg});
        QCOMPARE(p7.writes.size(), 4);
        for (const Release::Write &w : std::as_const(p7.writes))
            QVERIFY(w.options.format == Export::Format::Jpg);

        // выключили PNG: свои PNG удаляются, чужой 9.png остаётся
        auto [p8, o8] = run(pages, {jpg});
        QCOMPARE(p8.deletes.size(), 4);
        QVERIFY(o8.ok());
        QCOMPARE(files(), QStringList({"1.jpg", "2.jpg", "3.jpg", "4.jpg", "9.png", "заметки.txt"}));

        // убрали первую страницу: её файл исчезает, остальные сдвигаются
        pages.removeFirst(); // теперь d, b, c
        auto [p9, o9] = run(pages, {jpg});
        QVERIFY(o9.ok());
        QCOMPARE(p9.writes.size(), 0);
        QCOMPARE(files(), QStringList({"1.jpg", "2.jpg", "3.jpg", "9.png", "заметки.txt"}));
        QVERIFY(closeTo(colorOf("1.jpg"), Qt::yellow));
        QVERIFY(closeTo(colorOf("3.jpg"), Qt::blue));
        QCOMPARE(rec.size(), 3);

        // готовый файл удалили руками — он пишется заново
        QVERIFY(QFile::remove(QDir(dir).filePath("2.jpg")));
        auto [p10, o10] = run(pages, {jpg});
        QCOMPARE(p10.writes.size(), 1);
        QCOMPARE(p10.writes[0].file, QString("2.jpg"));
        QVERIFY(files().contains("2.jpg"));

        // страницу не удалось собрать: остальные записаны, ошибка названа, следующий «Релиз» её допишет
        for (Release::Page &pg : pages)
            pg.stamp = "3";
        broken << "b";
        auto [p11, o11] = run(pages, {jpg});
        QCOMPARE(p11.pagesToWrite, 3);
        QCOMPARE(o11.written, 2);
        QCOMPARE(o11.errors.size(), 1);
        QVERIFY(o11.errors[0].contains("Страница 2"));
        broken.clear();
        auto [p12, o12] = run(pages, {jpg});
        QCOMPARE(p12.pagesToWrite, 1);
        QCOMPARE(p12.writes[0].pid, QString("b"));
        QVERIFY(o12.ok());
        QVERIFY(Release::plan(pages, {jpg}, rec, files()).empty());
        QVERIFY(files().contains("9.png") && files().contains("заметки.txt"));
        // временных файлов не осталось
        for (const QString &f : files())
            QVERIFY2(!f.startsWith(".tb-"), qPrintable(f));
    }

    void releaseLimitAndStamp() {
        // предел веса и пометка доходят до результата по каждому файлу
        QTemporaryDir tmp;
        const QImage page = comicPage(300, 450);
        Export::Options png;
        png.maxBytes = 100;
        Export::Options jpg;
        jpg.format = Export::Format::Jpg;
        jpg.maxBytes = Export::encodeJpg(page, 90).size() / 2;
        const Release::Plan p = Release::plan({{"a", "1"}}, {png, jpg}, {}, {});
        const Release::Outcome o = Release::apply(tmp.path(), p, {}, [&](const QString &, Export::Meta *) { return page; });
        QVERIFY(o.ok());
        QCOMPARE(o.files.size(), 2);
        QCOMPARE(o.files[0].format, Export::Format::Png);
        QVERIFY(!o.files[0].fits);
        QCOMPARE(o.files[0].loss, Export::Loss::Strong);
        QVERIFY(o.files[1].fits && o.files[1].quality < 90 && o.files[1].bytes <= jpg.maxBytes);
        // отметка: качество не влияет на PNG и WebP без потерь, предел — влияет на всё
        Export::Options a, b;
        b.quality = 10;
        QCOMPARE(Release::stampFor("x", a), Release::stampFor("x", b));
        b.maxBytes = 5;
        QVERIFY(Release::stampFor("x", a) != Release::stampFor("x", b));
        QVERIFY(Release::stampFor("x", a) != Release::stampFor("y", a));
        a.format = b.format = Export::Format::Jpg;
        b.maxBytes = 0;
        QVERIFY(Release::stampFor("x", a) != Release::stampFor("x", b));
        QCOMPARE(Release::fileName(12, Export::Format::Webp), QString("12.webp"));
    }

    void exportedInProject() {
        QTemporaryDir tmp;
        {
            Project p;
            QVERIFY(p.open(tmp.path()));
            QVERIFY(p.exported().isEmpty());
            QVERIFY(p.setExported({{"a", "png", "1.png", "s1"}, {"a", "jpg", "1.jpg", "s2"}, {"b", "png", "2.png", "s3"}}));
        }
        Project p;
        QVERIFY(p.open(tmp.path()));
        const QList<Project::Exported> e = p.exported();
        QCOMPARE(e.size(), 3);
        QCOMPARE(e[1].file, QString("1.jpg"));
        QCOMPARE(e[2].stamp, QString("s3"));
        QVERIFY(p.setExported({}));
        QVERIFY(p.exported().isEmpty());
        QCOMPARE(p.meta("schema").toInt(), Project::kSchema);
    }
    // ---- PSD ----
    void psdWrite() {
        const QSize page(620, 400);
        std::vector<Layer> stack = psdStack(page);
        {
            // слой с эффектами и картинка с обтравкой по нему: в PSD — группа обычных слоёв
            QImage star(90, 70, QImage::Format_RGBA8888);
            star.fill(Qt::transparent);
            QPainter p(&star);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(250, 200, 30));
            p.drawEllipse(QRectF(8, 6, 70, 55));
            p.end();
            Layer fx = raster("fx", star, QPoint(480, 290));
            fx.name = QStringLiteral("С эффектами");
            fx.opacity = 0.9f;
            Effects::Effect stroke, stroke2, shadow, glow;
            stroke.type = stroke2.type = Effects::Effect::Type::Stroke;
            stroke.size = 4;
            stroke.color = QColor(40, 10, 0);
            stroke2.second = true;
            stroke2.size = 3;
            stroke2.color = Qt::white;
            shadow.type = Effects::Effect::Type::DropShadow;
            shadow.dx = 5;
            shadow.dy = 6;
            shadow.size = 6;
            shadow.opacity = 0.6;
            shadow.blend = Blend::Mode::Multiply;
            glow.type = Effects::Effect::Type::InnerGlow;
            glow.size = 8;
            glow.color = QColor(255, 255, 200);
            glow.blend = Blend::Mode::Screen;
            fx.effects.effects << glow << stroke << stroke2 << shadow;
            Layer tex = raster("fx-tex", solid(40, 70, QColor(0, 120, 220, 180)), QPoint(500, 290));
            tex.name = QStringLiteral("По слою с эффектами");
            tex.clip = true;
            stack.push_back(fx);
            stack.push_back(tex);
        }
        for (const Layer &a : adjustSamples()) // корректирующие слои всех видов: в PSD — настоящими корректирующими слоями Photoshop
            stack.push_back(a);
        const QImage composite = Compositor::flatten(stack, page);
        Export::Meta meta;
        meta.dotsPerMeterX = meta.dotsPerMeterY = 11811;
        QString err;
        const QByteArray psd = Psd::write(stack, page, composite, meta, &err);
        QVERIFY2(!psd.isEmpty(), qPrintable(err));
        QCOMPARE(psd.left(4), QByteArray("8BPS"));
        // размер страницы в заголовке
        auto u32 = [&](int at) { return (quint32(uchar(psd[at])) << 24) | (quint32(uchar(psd[at + 1])) << 16) | (quint32(uchar(psd[at + 2])) << 8) | uchar(psd[at + 3]); };
        QCOMPARE(u32(14), quint32(400));
        QCOMPARE(u32(18), quint32(620));
        // разделы сходятся по длине: заголовок 26, палитра, сведения, слои, дальше — готовая картинка
        int at = 26;
        at += 4 + int(u32(at));
        at += 4 + int(u32(at));
        const int layersLen = int(u32(at));
        QVERIFY(layersLen > 0 && at + 4 + layersLen < psd.size());
        at += 4 + layersLen;
        QCOMPARE(int(uchar(psd[at])) * 256 + uchar(psd[at + 1]), 1); // готовая картинка сжата PackBits
        // все режимы наложения названы в файле своими четырьмя буквами
        for (int m = 0; m < 27; ++m)
            QVERIFY2(psd.contains(QByteArray("8BIM") + Blend::psdKey(Blend::Mode(m))), Blend::psdKey(Blend::Mode(m)).constData());
        QVERIFY(psd.contains("8BIMpass") && psd.contains("lsct") && psd.contains("luni"));
        // блоки корректирующих слоёв — все семь видов
        for (const char *key : {"8BIMlevl", "8BIMcurv", "8BIMhue2", "8BIMblnc", "8BIMblwh", "8BIMnvrt", "8BIMbrit", "8BIMCgEd"})
            QVERIFY2(psd.contains(key), key);
        // слой с эффектами записан группой: её имя и имена слоёв внутри есть в файле (имена — в UTF-16)
        auto utf16 = [](const QString &t) {
            QByteArray b;
            for (const QChar c : t) {
                b.append(char(c.unicode() >> 8));
                b.append(char(c.unicode() & 255));
            }
            return b;
        };
        for (const QString &name : {QStringLiteral("С эффектами"), QStringLiteral("Обводка 2"), QStringLiteral("Тень"), QStringLiteral("Слой")})
            QVERIFY2(psd.contains(utf16(name)), qPrintable(name));
        // ошибки
        QVERIFY(Psd::write(stack, QSize(40000, 10), QImage(40000, 10, QImage::Format_RGB888), {}, &err).isEmpty());
        QVERIFY(err.contains("30000"));
        QVERIFY(Psd::write(stack, page, QImage(10, 10, QImage::Format_RGB888), {}, &err).isEmpty());
        // Для сверки сторонней программой (tools/psd_check.py): PSD, готовая картинка и слои отдельными файлами
        const QString dump = qEnvironmentVariable("TRANSBIK_PSD_DUMP");
        if (!dump.isEmpty()) {
            QDir().mkpath(dump);
            QVERIFY(Export::writeFile(dump + "/test.psd", psd));
            QVERIFY(composite.save(dump + "/composite.png"));
            QJsonArray list;
            std::function<void(const std::vector<Layer> &, QJsonArray &)> walk = [&](const std::vector<Layer> &ls, QJsonArray &into) {
                for (const Layer &l : ls) {
                    QJsonObject o{{"id", l.id}, {"name", l.name}, {"group", l.kind == Layer::Kind::Group}, {"visible", l.visible},
                                  {"opacity", int(std::lround(l.opacity * 255))}, {"blend", QString::fromLatin1(Blend::psdKey(l.blend))},
                                  {"clip", l.clip}, {"pass", l.passThrough}, {"x", l.pos.x()}, {"y", l.pos.y()},
                                  {"w", l.image.width()}, {"h", l.image.height()}, {"mask", !l.mask.isNull()},
                                  {"maskX", l.maskPos.x()}, {"maskY", l.maskPos.y()}, {"maskOutside", l.maskOutside}};
                    if (!l.image.isNull())
                        l.image.save(dump + "/" + l.id + ".png");
                    if (!l.mask.isNull())
                        l.mask.save(dump + "/" + l.id + ".mask.png");
                    if (l.kind == Layer::Kind::Adjustment) {
                        const Adjust::Params &p = l.adjust;
                        static const char *types[] = {"levels", "curves", "huesaturation", "colorbalance", "blackandwhite", "invert", "brightnesscontrast"};
                        QJsonArray levels, curves, balance;
                        for (const auto &lv : p.levels)
                            levels << QJsonArray{lv.inBlack, lv.inWhite, lv.outBlack, lv.outWhite, int(std::lround(lv.gamma * 100))};
                        for (const auto &c : p.curves) {
                            QJsonArray pts;
                            for (const QPointF &pt : c)
                                pts << QJsonArray{int(std::lround(pt.y())), int(std::lround(pt.x()))}; // в файле: выход, вход
                            curves << pts;
                        }
                        for (const auto &range : p.balance)
                            balance << QJsonArray{range[0], range[1], range[2]};
                        o["adjust"] = QJsonObject{{"type", types[int(p.type)]}, {"levels", levels}, {"curves", curves}, {"hue", p.hue}, {"saturation", p.saturation},
                                                  {"lightness", p.lightness}, {"colorize", p.colorize}, {"balance", balance}, {"preserve", p.preserveLuminosity},
                                                  {"bw", QJsonArray{p.bwReds, p.bwYellows, p.bwGreens, p.bwCyans, p.bwBlues, p.bwMagentas}},
                                                  {"brightness", p.brightness}, {"contrast", p.contrast}};
                    }
                    QJsonArray kids;
                    walk(l.children, kids);
                    o["children"] = kids;
                    into.append(o);
                }
            };
            walk(Effects::expandAll(stack), list); // в файле — уже разложенные слои
            QVERIFY(Export::writeFile(dump + "/layers.json", QJsonDocument(list).toJson()));
        }
    }

    // Пробный PSD для сверки корректирующих слоёв в настоящем Photoshop (только у разработчика): картинка «все цвета»,
    // над ней восемь корректирующих слоёв; рядом — наши ожидаемые картинки: все слои как есть и каждый слой в одиночку.
    void psdAdjustSample() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_PSD_ADJ");
        if (!outDir.isEmpty())
            QDir().mkpath(outDir);
        const QImage src = QImage(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_adjust/none.png")).convertToFormat(QImage::Format_RGBA8888);
        QVERIFY(!src.isNull());
        const QSize page = src.size();
        Layer bg = raster("bg", src);
        bg.name = QStringLiteral("Все цвета");
        std::vector<Layer> adjust = adjustSamples();
        // маска кривых рассчитана на большую страницу — здесь ставим её на левую половину
        for (Layer &a : adjust)
            if (!a.mask.isNull()) {
                a.mask = QImage(128, 144, QImage::Format_Grayscale8);
                for (int y = 0; y < 144; ++y)
                    for (int x = 0; x < 128; ++x)
                        a.mask.scanLine(y)[x] = uchar(x * 2);
                a.maskPos = QPoint(0, 0);
                a.maskOutside = 0;
            }
        std::vector<Layer> stack{bg};
        stack.insert(stack.end(), adjust.begin(), adjust.end());
        const QImage full = Compositor::flatten(stack, page);
        QString err;
        const QByteArray psd = Psd::write(stack, page, full, {}, &err);
        QVERIFY2(!psd.isEmpty(), qPrintable(err));
        auto onlyOne = [&](size_t i) {
            std::vector<Layer> one{bg};
            for (size_t k = 0; k < adjust.size(); ++k) {
                Layer a = adjust[k];
                a.visible = k == i;
                one.push_back(a);
            }
            return one;
        };
        if (!outDir.isEmpty()) {
            // файлы для нового прогона в Photoshop (tools/photoshop_adj_open.jsx)
            QVERIFY(Export::writeFile(outDir + "/adjust.psd", psd));
            QVERIFY(full.save(outDir + "/want_full.png"));
            for (size_t i = 0; i < adjust.size(); ++i)
                QVERIFY(Compositor::flatten(onlyOne(i), page).save(QString("%1/want_only_%2.png").arg(outDir).arg(i)));
            // по одному корректирующему слою в файле и файл без них — чтобы найти, какой блок Photoshop не принимает
            QVERIFY(Export::writeFile(outDir + "/part_none.psd", Psd::write({bg}, page, src, {}, &err)));
            for (size_t i = 0; i < adjust.size(); ++i) {
                Layer a = adjust[i];
                a.visible = true;
                const std::vector<Layer> two{bg, a};
                QVERIFY(Export::writeFile(QString("%1/part_%2.psd").arg(outDir).arg(i), Psd::write(two, page, Compositor::flatten(two, page), {}, &err)));
            }
        }
        // Сверка с тем, что показал Photoshop 2020, открыв этот самый PSD (tests/golden/photoshop_adjust_psd):
        // каждый корректирующий слой в одиночку — со своей маской, непрозрачностью и наложением — и все вместе
        const QString gold = QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_adjust_psd/");
        auto worst = [](const QImage &ours, const QImage &theirs) {
            int w = 0;
            const QImage b = theirs.convertToFormat(QImage::Format_RGBA8888);
            for (int y = 0; y < ours.height(); ++y)
                for (int x = 0; x < ours.width() * 4; ++x)
                    if (x % 4 != 3)
                        w = std::max(w, std::abs(int(ours.constScanLine(y)[x]) - int(b.constScanLine(y)[x])));
            return w;
        };
        QStringList report;
        for (size_t i = 0; i < adjust.size(); ++i) {
            const QImage ps(gold + QString("ps_only_%1.png").arg(i));
            QVERIFY(ps.size() == page);
            const int w = worst(Compositor::flatten(onlyOne(i), page), ps);
            report << QString("%1 — %2").arg(adjust[i].name).arg(w);
            QVERIFY2(w <= (i == 3 ? 2 : 1), qPrintable(QString("%1: отличие от Photoshop %2").arg(adjust[i].name).arg(w)));
        }
        const int all = worst(full, QImage(gold + "ps_full.png"));
        qInfo().noquote() << "PSD в Photoshop 2020, отличие из 255: " + report.join("; ") + QString("; все слои вместе — %1").arg(all);
        QVERIFY2(all <= 5, qPrintable(QString::number(all)));
    }

    // PSD со слоями с эффектами — сверка с тем, что показал Photoshop 2020, открыв этот файл (tests/golden/photoshop_fx_psd).
    // С переменной TRANSBIK_PSD_FX файл и наша картинка пишутся в папку — для нового прогона в Photoshop.
    void psdEffectsSample() {
        using E = Effects::Effect;
        const QSize page(360, 240);
        QImage back(page, QImage::Format_RGBA8888);
        for (int y = 0; y < page.height(); ++y)
            for (int x = 0; x < page.width(); ++x)
                back.setPixelColor(x, y, QColor((x * 2) % 256, (y * 3 + x) % 256, (x + y * 2) % 256));
        Layer bg = raster("bg", back);
        bg.name = QStringLiteral("Фон");
        auto shape = [](QSize size, const QColor &color, bool ring) {
            QImage img(size, QImage::Format_RGBA8888);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawRoundedRect(QRectF(4, 4, size.width() - 8, size.height() - 8), 18, 18);
            if (ring) {
                p.setCompositionMode(QPainter::CompositionMode_Clear);
                p.drawEllipse(QPointF(size.width() / 2.0, size.height() / 2.0), size.width() / 5.0, size.height() / 5.0);
            }
            return img;
        };
        auto make = [](E::Type type, double size, const QColor &color) {
            E e;
            e.type = type;
            e.size = size;
            e.color = color;
            return e;
        };
        // 1: две обводки, тень «умножением», свечение «экраном»; слой чуть прозрачный
        Layer a = raster("fx-a", shape(QSize(120, 80), QColor(250, 200, 30), true), QPoint(30, 25));
        a.name = QStringLiteral("Обводки, тень, свечение");
        a.opacity = 0.9f;
        E s1 = make(E::Type::Stroke, 4, QColor(40, 10, 0)), s2 = make(E::Type::Stroke, 3, Qt::white), sh = make(E::Type::DropShadow, 6, Qt::black),
          gl = make(E::Type::OuterGlow, 9, QColor(255, 250, 120));
        s2.second = true;
        sh.dx = 6;
        sh.dy = 7;
        sh.opacity = 0.6;
        sh.blend = Mode::Multiply;
        gl.blend = Mode::Screen;
        gl.opacity = 0.8;
        a.effects.effects << s1 << s2 << sh << gl;
        // 2: эффекты на самих буквах (градиент, внутренняя тень, тиснение) и обводка внутрь; наложение слоя — «Перекрытие»
        Layer b = raster("fx-b", shape(QSize(130, 90), QColor(60, 140, 230), false), QPoint(200, 20));
        b.name = QStringLiteral("Градиент, внутренняя тень, тиснение");
        b.blend = Mode::Overlay;
        E gr = make(E::Type::GradientOverlay, 0, Qt::black), is = make(E::Type::InnerShadow, 6, Qt::black), bv = make(E::Type::Bevel, 6, Qt::white),
          in = make(E::Type::Stroke, 5, QColor(20, 30, 90));
        gr.gradient.stops = {{0.0, QColor(255, 240, 90)}, {1.0, QColor(230, 60, 40)}};
        gr.opacity = 0.7;
        is.dx = is.dy = 3;
        is.opacity = 0.5;
        is.blend = Mode::Multiply;
        bv.blend = Mode::Screen;
        in.position = E::Position::Inside;
        b.effects.effects << gr << is << bv << in;
        // 3: обводка и тень; по слою обтравлена картинка
        Layer c = raster("fx-c", shape(QSize(140, 80), QColor(200, 40, 120), true), QPoint(40, 140));
        c.name = QStringLiteral("С обтравкой");
        E cs = make(E::Type::Stroke, 5, QColor(10, 60, 20)), csh = make(E::Type::DropShadow, 4, QColor(0, 0, 60));
        csh.dx = 8;
        csh.dy = 5;
        csh.opacity = 0.7;
        c.effects.effects << cs << csh;
        QImage stripes(360, 240, QImage::Format_RGBA8888);
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 360; ++x)
                stripes.setPixelColor(x, y, ((x + y) / 10) % 2 ? QColor(255, 255, 255, 230) : QColor(0, 160, 255, 140));
        Layer tex = raster("fx-tex", stripes);
        tex.name = QStringLiteral("Полосы по слою");
        tex.clip = true;
        // 4: «Заливка» 0 — самих букв нет, видны только обводка и тень
        Layer d = raster("fx-d", shape(QSize(110, 70), QColor(255, 255, 255), false), QPoint(220, 150));
        d.name = QStringLiteral("Только тень и обводка");
        d.effects.fillOpacity = 0.0;
        E ds = make(E::Type::Stroke, 3, QColor(250, 250, 250)), dsh = make(E::Type::DropShadow, 8, Qt::black);
        dsh.dx = dsh.dy = 5;
        dsh.opacity = 0.75;
        dsh.blend = Mode::Multiply;
        d.effects.effects << ds << dsh;
        const std::vector<Layer> stack{bg, a, b, c, tex, d};
        const QImage full = Compositor::flatten(stack, page);
        QString err;
        const QByteArray psd = Psd::write(stack, page, full, {}, &err);
        QVERIFY2(!psd.isEmpty(), qPrintable(err));
        const QString outDir = qEnvironmentVariable("TRANSBIK_PSD_FX");
        if (!outDir.isEmpty()) {
            QDir().mkpath(outDir);
            QVERIFY(Export::writeFile(outDir + "/fx.psd", psd));
            QVERIFY(full.save(outDir + "/want_fx.png"));
        }
        const QImage ps = QImage(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_fx_psd/ps_fx.png")).convertToFormat(QImage::Format_RGBA8888);
        if (ps.isNull())
            QSKIP("картинки из Photoshop ещё нет");
        QCOMPARE(ps.size(), page);
        int worst = 0;
        qint64 over1 = 0, sum = 0;
        for (int y = 0; y < page.height(); ++y)
            for (int x = 0; x < page.width(); ++x)
                for (int k = 0; k < 3; ++k) {
                    const int dlt = std::abs(int(full.constScanLine(y)[x * 4 + k]) - int(ps.constScanLine(y)[x * 4 + k]));
                    worst = std::max(worst, dlt);
                    over1 += dlt > 1;
                    sum += dlt;
                }
        qInfo().noquote() << QString("PSD с эффектами в Photoshop 2020: отличие до %1 из 255, в среднем %2, значений с отличием больше 1 — %3").arg(worst).arg(double(sum) / (page.width() * page.height() * 3), 0, 'f', 3).arg(over1);
        QVERIFY2(worst <= kFxPsdTolerance, qPrintable(QString::number(worst)));
    }

    void psdSpeed() {
        const QSize page(1200, 1800);
        std::vector<Layer> stack;
        const QImage pageImg = comicPage().convertToFormat(QImage::Format_RGBA8888);
        for (int i = 0; i < 10; ++i) {
            Layer l = raster(QString::number(i), i == 0 ? pageImg : pageImg.copy(100 * i, 100, 400, 300), i == 0 ? QPoint() : QPoint(60 * i, 150 * i));
            l.name = QString("Слой %1").arg(i);
            stack.push_back(l);
        }
        const QImage composite = Compositor::flatten(stack, page);
        QElapsedTimer t;
        t.start();
        const QByteArray psd = Psd::write(stack, page, composite);
        qInfo().noquote() << QString("Запись PSD 1200×1800, 10 слоёв: %1 мс, %2 КБ").arg(t.elapsed()).arg(psd.size() / 1024);
        QVERIFY(!psd.isEmpty());
    }
    void releasePsd() {
        QTemporaryDir tmp;
        const QString dir = tmp.path();
        auto files = [&] { return QDir(dir).entryList(QDir::Files, QDir::Name); };
        const QSize size(80, 60);
        auto render = [&](const QString &, Export::Meta *) {
            QImage img(size, QImage::Format_RGB888);
            img.fill(Qt::gray);
            return img;
        };
        QStringList psdAsked;
        QMutex m;
        auto renderPsd = [&](const QString &pid, QString *why) {
            QMutexLocker lock(&m);
            psdAsked << pid;
            if (pid == "bad") {
                *why = "проба сбоя";
                return QByteArray();
            }
            std::vector<Layer> stack{raster("l", solid(80, 60, Qt::red))};
            return Psd::write(stack, size, Compositor::flatten(stack, size));
        };
        QList<Release::Record> rec;
        auto run = [&](const QList<Release::Page> &pages, bool psd, const QString &psdStamp = {}) {
            const Release::Plan p = Release::plan(pages, {Export::Options()}, rec, files(), psd, psdStamp);
            const Release::Outcome o = Release::apply(dir, p, rec, render, 2, {}, renderPsd);
            rec = o.records;
            return std::make_pair(p, o);
        };
        // PSD только у страниц со слоями: у второй (без текста) — только картинка
        QList<Release::Page> pages{{"a", "1", true}, {"b", "1", false}, {"c", "1", true}};
        auto [p1, o1] = run(pages, true);
        QVERIFY(o1.ok());
        QCOMPARE(files(), QStringList({"1.png", "1.psd", "2.png", "3.png", "3.psd"}));
        QCOMPARE(p1.pagesToWrite, 3);
        QVERIFY(QFile(dir + "/1.psd").size() > 100);
        QVERIFY(run(pages, true).first.empty());
        // у страницы пропал текст — её старый PSD удаляется, картинка остаётся
        pages[2].layered = false;
        auto [p2, o2] = run(pages, true);
        QCOMPARE(p2.deletes, QStringList({"3.psd"}));
        QVERIFY(p2.writes.isEmpty());
        QCOMPARE(files(), QStringList({"1.png", "1.psd", "2.png", "3.png"}));
        // сменилась настройка PSD — PSD пишутся заново, PNG нет
        psdAsked.clear();
        auto [p3, o3] = run(pages, true, "оригинал скрытым слоем");
        QCOMPARE(p3.writes.size(), 1);
        QVERIFY(p3.writes[0].psd);
        QCOMPARE(psdAsked, QStringList({"a"}));
        // страницы поменялись местами — PSD переименовываются вместе с картинками
        pages.swapItemsAt(0, 1); // b, a, c
        auto [p4, o4] = run(pages, true, "оригинал скрытым слоем");
        QVERIFY(p4.writes.isEmpty());
        QVERIFY(o4.ok());
        QCOMPARE(files(), QStringList({"1.png", "2.png", "2.psd", "3.png"}));
        // PSD не собрался — ошибка названа, картинка той же страницы записана
        pages << Release::Page{"bad", "1", true};
        auto [p5, o5] = run(pages, true, "оригинал скрытым слоем");
        QCOMPARE(o5.errors.size(), 1);
        QVERIFY(o5.errors[0].contains("проба сбоя"));
        QVERIFY(files().contains("4.png") && !files().contains("4.psd"));
        // выключили PSD — свои PSD удаляются
        pages.removeLast();
        auto [p6, o6] = run(pages, false);
        QVERIFY(o6.ok());
        QCOMPARE(files(), QStringList({"1.png", "2.png", "3.png"}));
    }
    // ---- Вёрстка текста: замер букв как у старого Transbik (Pillow, «basic») ----
    // Шрифты в проект не кладутся (чужие файлы): папка задаётся переменной TRANSBIK_TEST_FONTS.
    void fontMetricsLikePillow() {
        // Шрифт Inter лежит в самом проекте — на нём сверка идёт всегда, в том числе на сборке для Windows.
        const QString fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        QFile f(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/metrics.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonArray rows = QJsonDocument::fromJson(f.readAll()).array();
        QVERIFY(rows.size() > 10);
        int checked = 0, bad = 0, skipped = 0;
        double worst = 0;
        QString worstWhat;
        for (const QJsonValue &rv : rows) {
            const QJsonObject row = rv.toObject();
            const QString path = row["own"].toBool() ? QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/") + row["font"].toString()
                                                     : fonts + "/" + row["font"].toString();
            if (!QFile::exists(path)) {
                ++skipped;
                continue;
            }
            const auto font = fontAt(path, row["size"].toInt());
            QVERIFY2(font, qPrintable(path));
            const QJsonObject lens = row["len"].toObject();
            for (auto it = lens.begin(); it != lens.end(); ++it) {
                const double got = font->length(it.key()), want = it.value().toDouble();
                ++checked;
                if (qAbs(got - want) > worst) {
                    worst = qAbs(got - want);
                    worstWhat = QString("%1 %2 «%3»: %4, у Pillow %5").arg(row["font"].toString()).arg(row["size"].toInt()).arg(it.key()).arg(got).arg(want);
                }
                bad += qAbs(got - want) > 1e-6;
            }
            const QJsonObject boxes = row["bbox"].toObject();
            for (auto it = boxes.begin(); it != boxes.end(); ++it) {
                const QJsonArray b = it.value().toArray();
                const QRect got = font->bbox(it.key());
                ++checked;
                if (got.left() != b[0].toInt() || got.top() != b[1].toInt() || got.left() + got.width() != b[2].toInt() || got.top() + got.height() != b[3].toInt()) {
                    ++bad;
                    if (worstWhat.isEmpty() || worst < 1e-6)
                        worstWhat = QString("%1 %2 рамка «%3»: %4 %5 %6 %7").arg(row["font"].toString()).arg(row["size"].toInt()).arg(it.key()).arg(got.left()).arg(got.top()).arg(got.left() + got.width()).arg(got.top() + got.height());
                }
            }
        }
        qInfo().noquote() << QString("Замер букв: сверено %1 чисел, не совпало %2, наибольшее отличие %3 точки, шрифтов нет: %4").arg(checked).arg(bad).arg(worst).arg(skipped);
        QVERIFY2(checked > 0, "ни одного шрифта из набора не найдено");
        QVERIFY2(bad == 0, qPrintable(worstWhat));
    }
    // Раскладка как у старого Transbik: случаи на шрифте Inter из проекта (идут всегда, и на сборке для Windows)
    void layoutLikeOldTransbik() {
        const GoldenResult r = runGolden(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/layout"), QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts"));
        qInfo().noquote() << QString("Раскладка (Inter): сверено %1, не совпало %2, пропущено %3").arg(r.checked).arg(r.bad).arg(r.skipped);
        QVERIFY2(r.bad == 0, qPrintable(r.notes.join("\n")));
        QVERIFY(r.checked > 200 && r.skipped == 0);
    }
    // То же на шрифтах Дмитрия и на настоящих случаях из его главы — данные лежат только у разработчика
    // (чужие шрифты и тексты в проект не кладутся): TRANSBIK_GOLDEN_LOCAL — папки через «;», TRANSBIK_TEST_FONTS — шрифты
    void layoutLikeOldTransbikLocal() {
        const QString dirs = qEnvironmentVariable("TRANSBIK_GOLDEN_LOCAL"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (dirs.isEmpty() || fonts.isEmpty())
            QSKIP("нет местных эталонов (TRANSBIK_GOLDEN_LOCAL, TRANSBIK_TEST_FONTS)");
        for (const QString &dir : dirs.split(';', Qt::SkipEmptyParts)) {
            const GoldenResult r = runGolden(dir, fonts);
            qInfo().noquote() << QString("Раскладка (%1): сверено %2, не совпало %3, пропущено %4").arg(QFileInfo(dir).fileName()).arg(r.checked).arg(r.bad).arg(r.skipped);
            QVERIFY2(r.bad == 0, qPrintable(r.notes.join("\n")));
        }
    }
    void textPrepareLikeOldTransbik() {
        const QString own = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts");
        const GoldenResult r = runTextGolden(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/text.json"), own, own);
        qInfo().noquote() << QString("Подготовка текста и пометки (Inter): сверено %1, не совпало %2, пропущено %3").arg(r.checked).arg(r.bad).arg(r.skipped);
        QVERIFY2(r.bad == 0, qPrintable(r.notes.join("\n")));
        QVERIFY(r.checked > 100 && r.skipped == 0);
        const QString dirs = qEnvironmentVariable("TRANSBIK_GOLDEN_LOCAL"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        for (const QString &dir : dirs.split(';', Qt::SkipEmptyParts)) {
            if (fonts.isEmpty() || !QFile::exists(dir + "/text.json"))
                continue;
            const GoldenResult l = runTextGolden(dir + "/text.json", fonts, own);
            qInfo().noquote() << QString("Подготовка текста и пометки (%1): сверено %2, не совпало %3, пропущено %4").arg(QFileInfo(dir).fileName()).arg(l.checked).arg(l.bad).arg(l.skipped);
            QVERIFY2(l.bad == 0, qPrintable(l.notes.join("\n")));
        }
    }
    void drawTextLikePillow() {
        const QString own = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts");
        const GoldenResult r = runDrawGolden(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/draw.json"), own, own, qEnvironmentVariable("TRANSBIK_DRAW_DUMP"));
        qInfo().noquote() << QString("Рисование строки (Inter): сверено картинок %1, не совпало %2, пропущено %3").arg(r.checked).arg(r.bad).arg(r.skipped);
        QVERIFY2(r.bad == 0, qPrintable(r.notes.join("\n")));
        QVERIFY(r.checked > 100 && r.skipped == 0);
        const QString dirs = qEnvironmentVariable("TRANSBIK_GOLDEN_LOCAL"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        for (const QString &dir : dirs.split(';', Qt::SkipEmptyParts)) {
            if (fonts.isEmpty() || !QFile::exists(dir + "/draw.json"))
                continue;
            const GoldenResult l = runDrawGolden(dir + "/draw.json", fonts, own, qEnvironmentVariable("TRANSBIK_DRAW_DUMP"));
            qInfo().noquote() << QString("Рисование строки (%1): сверено картинок %2, не совпало %3, пропущено %4").arg(QFileInfo(dir).fileName()).arg(l.checked).arg(l.bad).arg(l.skipped);
            QVERIFY2(l.bad == 0, qPrintable(l.notes.join("\n")));
        }
    }
    void renderLikeOldTransbik() {
        const QString own = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts");
        const RenderGolden r = runRenderGolden(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/render"), own, own, qEnvironmentVariable("TRANSBIK_DRAW_DUMP"));
        qInfo().noquote() << QString("Слой фразы (Inter): сверено %1, точка в точку %2, с волнистой чертой (место то же) %3, не совпало %4").arg(r.checked).arg(r.exact).arg(r.approx).arg(r.bad);
        QVERIFY2(r.bad == 0, qPrintable(r.notes.join("\n")));
        QVERIFY(r.checked > 100 && r.skipped == 0);
        const QString dirs = qEnvironmentVariable("TRANSBIK_GOLDEN_LOCAL"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        for (const QString &dir : dirs.split(';', Qt::SkipEmptyParts)) {
            if (fonts.isEmpty() || !QFile::exists(dir + "/render/cases.json"))
                continue;
            const RenderGolden l = runRenderGolden(dir + "/render", fonts, own, qEnvironmentVariable("TRANSBIK_DRAW_DUMP"));
            qInfo().noquote() << QString("Слой фразы (%1): сверено %2, точка в точку %3, с волнистой чертой (место то же) %4, не совпало %5").arg(QFileInfo(dir).fileName()).arg(l.checked).arg(l.exact).arg(l.approx).arg(l.bad);
            QVERIFY2(l.bad == 0, qPrintable(l.notes.join("\n")));
        }
    }
    // ---- Новая раскладка в пузыре: проверка правил ----
    void bubbleLayoutRules() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        const std::vector<Typeset::Mask> masks = readMasks(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/layout/masks.bin"));
        QVERIFY(masks.size() > 50);
        int done = 0, none = 0, unfit = 0, outside = 0, tight = 0, lonely = 0, prepEnd = 0, multi = 0, hyph = 0;
        QCryptographicHash print(QCryptographicHash::Sha1); // отпечаток всех раскладок: одинаковый — значит, ничего не поменялось
        double worstAir = 1e9;
        qint64 layoutNs = 0, slowest = 0;
        QElapsedTimer timer;
        timer.start();
        for (size_t mi = 0; mi < masks.size(); mi += 2) {
            const Typeset::Mask &m = masks[mi];
            const QString text = kBubbleTexts[int(mi / 2) % kBubbleTexts.size()];
            QElapsedTimer one;
            one.start();
            const auto lay = Typeset::layoutBubble(text, font, m);
            layoutNs += one.nsecsElapsed();
            slowest = qMax(slowest, one.nsecsElapsed());
            if (!lay) {
                ++none;
                continue;
            }
            ++done;
            if (qEnvironmentVariableIsSet("TB_DUMP"))
                fprintf(stderr, "DUMP %zu %s|%d|%.2f|%.2f\n", mi, qPrintable(lay->layout.lines.join('/')), lay->layout.font->size(), lay->layout.center->x(), lay->layout.center->y());
            print.addData(QString("%1|%2|%3|%4;").arg(lay->layout.lines.join('/')).arg(lay->layout.font->size()).arg(lay->layout.center->x(), 0, 'f', 2).arg(lay->layout.center->y(), 0, 'f', 2).toUtf8());
            // одна и та же фраза всегда ложится одинаково
            const auto again = Typeset::layoutBubble(text, font, m);
            QVERIFY(again && again->layout.lines == lay->layout.lines && again->layout.font->size() == lay->layout.font->size());
            // строки собираются обратно в ту же фразу (ничего не потеряно и не добавлено, кроме дефисов переноса)
            QString joined = lay->layout.lines.join(' ');
            if (lay->layout.hyph == 0)
                QCOMPARE(QString(joined).remove(' '), QString(text).remove(' '));
            hyph += lay->layout.hyph;
            // рисуем и смотрим: все закрашенные точки внутри пузыря и не ближе к краю, чем положено
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
            const std::vector<float> dt = Typeset::edgeDistance(m);
            double minAir = 1e9;
            bool out = false;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x) {
                    if (r.layer.constScanLine(y)[x * 4 + 3] < 128)
                        continue;
                    const int px = x + r.left, py = y + r.top;
                    if (px < 0 || py < 0 || px >= m.w || py >= m.h || !m.at(px, py)) {
                        out = true;
                        continue;
                    }
                    minAir = qMin(minAir, double(dt[size_t(py) * m.w + px]));
                }
            if (!lay->fits) { // фраза не помещается по правилам: программа это помечает, правила воздуха тут не проверяются
                ++unfit;
                continue;
            }
            outside += out;
            if (!out) {
                worstAir = qMin(worstAir, minAir / lay->letter);
                tight += minAir < 0.85 * lay->letter; // допуск на округление до точек
            }
            if (lay->layout.lines.size() > 1) {
                ++multi;
                for (int k = 0; k < lay->layout.lines.size(); ++k) {
                    const QString l = lay->layout.lines[k];
                    int letters = 0;
                    for (QChar c : l)
                        letters += c.isLetter();
                    lonely += !l.contains(' ') && letters <= 2;
                    const QString lastWord = l.section(' ', -1);
                    if (k + 1 < lay->layout.lines.size() && l.contains(' ') && QStringList{"И", "А", "В", "НА", "НЕ", "ЧТО", "С", "К", "У", "ДО", "Я"}.contains(lastWord))
                        ++prepEnd;
                }
            }
        }
        qInfo().noquote() << QString("Новая раскладка: пузырей %1 (нет раскладки %2, помечено «не помещается» %11), за краем %3, воздуха меньше ширины буквы %4, наименьший воздух %5 ширины буквы, "
                                     "одиноких коротких слов %6, предлогов в конце строки %7 (многострочных %8), переносов по слогам %9, %10 мс на пузырь")
                                 .arg(done).arg(none).arg(outside).arg(tight).arg(worstAir, 0, 'f', 2).arg(lonely).arg(prepEnd).arg(multi).arg(hyph).arg(layoutNs / 1e6 / qMax(1, done + none), 0, 'f', 1).arg(unfit) << "самый долгий, мс:" << slowest / 1e6 << "весь тест, мс:" << timer.elapsed();
        qInfo().noquote() << "отпечаток раскладок:" << print.result().toHex().left(12);
        QVERIFY(done > 40);
        QCOMPARE(none, 0);
        QVERIFY(unfit <= 6);
        QCOMPARE(outside, 0);
        QCOMPARE(tight, 0);
    }
    // ---- Жирный настоящим шрифтом: поиск жирного файла той же семьи ----
    void fontSiblings() {
        const QString dir = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/");
        const FaceInfo regular = faceInfo(dir + "Inter-Regular.ttf"), bold = faceInfo(dir + "Inter-Bold.ttf");
        QVERIFY(regular.ok && bold.ok);
        qInfo().noquote() << "Inter:" << regular.family << regular.weight << regular.bold << "/" << bold.family << bold.weight << bold.bold;
        QVERIFY(!regular.bold && bold.bold);
        QCOMPARE(QFileInfo(styleSibling(dir + "Inter-Regular.ttf", true, false)).fileName(), QString("Inter-Bold.ttf"));
        QVERIFY(styleSibling(dir + "Inter-Bold.ttf", true, false).isEmpty());   // уже жирный
        QVERIFY(styleSibling(dir + "Inter-Regular.ttf", false, true).isEmpty()); // наклонного Inter в папке нет
        const QString mine = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (!mine.isEmpty()) {
            for (const QString &f : {QString("comic.ttf"), QString("TransbikDialog-Regular.ttf"), QString("TwilyComic.ttf"), QString("arialbd.ttf")})
                qInfo().noquote() << f << "→ жирный:" << QFileInfo(styleSibling(mine + "/" + f, true, false)).fileName()
                                  << "| семья" << faceInfo(mine + "/" + f).family << faceInfo(mine + "/" + f).weight;
        }
    }

    // ---- Жирный в новой раскладке: меряется и рисуется жирным файлом ----
    void bubbleBold() {
        const QString dir = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/");
        QImage img(360, 240, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(180, 120), 165, 105);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        const QString plainText = "ЭТО БЫЛО ОЧЕНЬ ВАЖНО ДЛЯ НАС";
        const QString marked = QString("ЭТО БЫЛО ") + QChar(Typeset::kBoldOn) + "ОЧЕНЬ ВАЖНО" + QChar(Typeset::kBoldOff) + " ДЛЯ НАС";
        // пометки туда и обратно
        const Typeset::StyledText st = Typeset::decodeStyled(marked);
        QCOMPARE(st.text, plainText);
        QCOMPARE(Typeset::encodeStyled(st.text, st.style), marked);
        const std::vector<float> dt = Typeset::edgeDistance(m);
        auto check = [&](const QString &font, bool wantFile, int *size) {
            const auto lay = Typeset::layoutBubble(marked, font, m);
            QVERIFY(lay && lay->fits);
            QCOMPARE(!lay->boldPath.isEmpty(), wantFile);
            // жирные куски — ровно «ОЧЕНЬ ВАЖНО», остальное обычное
            QString bold, all;
            for (const auto &row : lay->runs)
                for (const auto &r : row) {
                    all += r.text;
                    if (r.style & Typeset::kStyleBold)
                        bold += r.text;
                }
            QCOMPARE(QString(bold).remove(' ').remove('-'), QString("ОЧЕНЬВАЖНО"));
            QCOMPARE(QString(all).remove(' ').remove('-'), QString(plainText).remove(' '));
            // нарисованное — внутри пузыря, с воздухом
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
            double air = 1e9;
            qint64 ink = 0;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x)
                    if (r.layer.constScanLine(y)[x * 4 + 3] >= 128) {
                        const int px = x + r.left, py = y + r.top;
                        QVERIFY(px >= 0 && py >= 0 && px < m.w && py < m.h && m.at(px, py));
                        air = qMin(air, double(dt[size_t(py) * m.w + px]));
                        ++ink;
                    }
            QVERIFY2(air >= 0.85 * lay->letter, qPrintable(QString("воздух %1 при ширине буквы %2").arg(air).arg(lay->letter)));
            // та же раскладка без жирного: краски меньше
            Typeset::BubbleLayout thin = *lay;
            for (auto &row : thin.runs)
                for (auto &run : row)
                    run.style = 0;
            const Typeset::Rendered r0 = Typeset::renderBubble(thin, font, Typeset::Style());
            qint64 ink0 = 0;
            for (int y = 0; y < r0.layer.height(); ++y)
                for (int x = 0; x < r0.layer.width(); ++x)
                    ink0 += r0.layer.constScanLine(y)[x * 4 + 3] >= 128;
            QVERIFY(ink > ink0);
            *size = lay->layout.font->size();
        };
        int withFile = 0, thickened = 0;
        check(dir + "Inter-Regular.ttf", true, &withFile); // рядом лежит Inter-Bold
        check(dir + "Inter-Bold.ttf", false, &thickened);  // у жирного «ещё более жирного» файла нет — утолщение
        QVERIFY(withFile > 0 && thickened > 0);
        qInfo() << "жирный файлом: размер" << withFile << "; утолщением: размер" << thickened;
        // вся фраза жирная
        Typeset::BubbleOptions o;
        o.boldAll = true;
        const auto all = Typeset::layoutBubble(plainText, dir + "Inter-Regular.ttf", m, o);
        QVERIFY(all && all->runs.size() == all->layout.lines.size());
        for (const auto &row : all->runs)
            for (const auto &r : row)
                QVERIFY(r.style & Typeset::kStyleBold);
    }

    // ---- Наклонный текст: буквы рисуются сразу повёрнутыми, раскладка — вдоль наклона ----
    void bubbleTilt() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        auto maskOf = [](double turn) {
            QImage img(420, 420, QImage::Format_Grayscale8);
            img.fill(0);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.translate(210, 210);
            p.rotate(-turn); // у Qt поворот по часовой стрелке; нам нужен против
            p.drawEllipse(QPointF(0, 0), 190, 85);
            p.end();
            Typeset::Mask m;
            m.w = img.width();
            m.h = img.height();
            m.bits.resize(size_t(m.w) * m.h);
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
            return m;
        };
        const QString text = "ЭТО БЫЛО НЕВЕРОЯТНО! ДАВАЙ ЕЩЁ РАЗ.";
        const Typeset::Mask flat = maskOf(0);
        const auto base = Typeset::layoutBubble(text, font, flat);
        QVERIFY(base && base->fits);
        for (double angle : {25.0, -40.0, 90.0}) {
            // пузырь наклонён так же, как текст: раскладка должна выйти как в ровном пузыре (тот же размер ±1, те же строки)
            const Typeset::Mask m = maskOf(angle);
            Typeset::BubbleOptions o;
            o.angle = angle;
            const auto lay = Typeset::layoutBubble(text, font, m, o);
            QVERIFY(lay && lay->fits);
            QVERIFY2(std::abs(lay->layout.font->size() - base->layout.font->size()) <= 1,
                     qPrintable(QString("угол %1: размер %2 против %3").arg(angle).arg(lay->layout.font->size()).arg(base->layout.font->size())));
            {
                // место блока — то же, что в ровном пузыре, только повёрнутое вместе с пузырём
                const double rad = angle * 3.14159265358979323846 / 180.0, bx = base->layout.center->x() - 209.5, by = base->layout.center->y() - 209.5;
                const double ex = 209.5 + bx * std::cos(rad) + by * std::sin(rad), ey = 209.5 - bx * std::sin(rad) + by * std::cos(rad);
                QVERIFY2(std::hypot(lay->layout.center->x() - ex, lay->layout.center->y() - ey) < 8,
                         qPrintable(QString("угол %1: центр %2,%3, ждали %4,%5").arg(angle).arg(lay->layout.center->x()).arg(lay->layout.center->y()).arg(ex).arg(ey)));
            }
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
            const std::vector<float> dt = Typeset::edgeDistance(m);
            double air = 1e9;
            qint64 ink = 0, soft = 0;
            int x0 = 1 << 30, x1 = -1, y0 = 1 << 30, y1 = -1;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x) {
                    const int a = r.layer.constScanLine(y)[x * 4 + 3];
                    soft += a > 0 && a < 255;
                    if (a < 128)
                        continue;
                    ++ink;
                    const int px = x + r.left, py = y + r.top;
                    QVERIFY(px >= 0 && py >= 0 && px < m.w && py < m.h && m.at(px, py));
                    air = qMin(air, double(dt[size_t(py) * m.w + px]));
                    x0 = qMin(x0, px);
                    x1 = qMax(x1, px);
                    y0 = qMin(y0, py);
                    y1 = qMax(y1, py);
                }
            QVERIFY2(air >= 0.8 * lay->letter, qPrintable(QString("угол %1: воздух %2 при ширине буквы %3").arg(angle).arg(air).arg(lay->letter)));
            if (angle == 90.0)
                QVERIFY(y1 - y0 > x1 - x0); // текст идёт снизу вверх
            // чёткость: тот же блок, нарисованный прямо и повёрнутый картинкой (как раньше), даёт больше «полутонов» по краям букв
            Typeset::BubbleLayout straight = *lay;
            straight.angle = 0;
            const Typeset::Rendered up = Typeset::renderBubble(straight, font, Typeset::Style());
            const QImage turned = Typeset::rotateLikePillow(up.layer, angle);
            qint64 softOld = 0, inkOld = 0;
            for (int y = 0; y < turned.height(); ++y)
                for (int x = 0; x < turned.width(); ++x) {
                    const int a = turned.constScanLine(y)[x * 4 + 3];
                    softOld += a > 0 && a < 255;
                    inkOld += a >= 128;
                }
            qInfo().noquote() << QString("угол %1: размер %2, полутонов по краям — буквами %3, картинкой %4; краски %5 и %6")
                                     .arg(angle).arg(lay->layout.font->size()).arg(soft).arg(softOld).arg(ink).arg(inkOld);
            QVERIFY(std::abs(double(ink) - double(inkOld)) < 0.06 * inkOld); // букв столько же
            if (angle != 90.0)
                QVERIFY(soft < softOld);
            else
                QVERIFY(soft <= softOld); // четверть оборота — без потерь
        }
        // без наклона новый способ рисует то же, что обычный
        const Typeset::Rendered a0 = Typeset::renderBubble(*base, font, Typeset::Style());
        QVERIFY(!a0.layer.isNull());
    }

    // ---- Волнистая черта («Ах~»): линия-волна со сглаженными краями, входит в ширину строки ----
    void bubbleWave() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        QImage img(360, 260, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(180, 130), 165, 115);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        const std::vector<float> dt = Typeset::edgeDistance(m);
        for (double angle : {0.0, 20.0}) {
            Typeset::BubbleOptions o;
            o.waveAlways = true; // в Inter знак «~» есть; проверяем рисование волной
            o.angle = angle;
            const auto lay = Typeset::layoutBubble("НУ ЛАДНО~~", font, m, o);
            QVERIFY(lay && lay->fits);
            // последний кусок последней строки — волна из двух знаков
            QVERIFY(!lay->runs.isEmpty() && !lay->runs.last().isEmpty());
            const Typeset::BubbleLayout::Run tail = lay->runs.last().last();
            QVERIFY(tail.style & Typeset::kStyleWave);
            QCOMPARE(tail.text, QString("~~"));
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
            // то же без волны: краски меньше, и волна — справа от букв
            Typeset::BubbleLayout bare = *lay;
            bare.runs.last().last().text = "  ";
            bare.runs.last().last().style = 0;
            const Typeset::Rendered r0 = Typeset::renderBubble(bare, font, Typeset::Style());
            qint64 ink = 0, ink0 = 0, soft = 0;
            double air = 1e9;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x) {
                    const int a = r.layer.constScanLine(y)[x * 4 + 3];
                    if (a >= 128) {
                        ++ink;
                        const int px = x + r.left, py = y + r.top;
                        QVERIFY(px >= 0 && py >= 0 && px < m.w && py < m.h && m.at(px, py));
                        air = qMin(air, double(dt[size_t(py) * m.w + px]));
                    }
                }
            for (int y = 0; y < r0.layer.height(); ++y)
                for (int x = 0; x < r0.layer.width(); ++x)
                    ink0 += r0.layer.constScanLine(y)[x * 4 + 3] >= 128;
            // сглаженность: с волной полутонов по краям больше, чем без неё (у «лесенки» их не было бы вовсе)
            qint64 softAll = 0, softBare = 0;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x) {
                    const int a = r.layer.constScanLine(y)[x * 4 + 3];
                    softAll += a > 0 && a < 255;
                }
            for (int y = 0; y < r0.layer.height(); ++y)
                for (int x = 0; x < r0.layer.width(); ++x) {
                    const int a = r0.layer.constScanLine(y)[x * 4 + 3];
                    softBare += a > 0 && a < 255;
                }
            soft = softAll - softBare;
            qInfo().noquote() << QString("волна, угол %1: размер %2, краски с волной %3, без %4, полутонов у волны %5, воздух %6 при букве %7")
                                     .arg(angle).arg(lay->layout.font->size()).arg(ink).arg(ink0).arg(soft).arg(air, 0, 'f', 1).arg(lay->letter, 0, 'f', 1);
            QVERIFY(ink > ink0 + 30);
            QVERIFY(soft > 10);
            QVERIFY(air >= 0.8 * lay->letter);
        }
        // если знак есть в шрифте и волну не просили — обычный знак, кусков-волн нет
        const auto plain = Typeset::layoutBubble("НУ ЛАДНО~~", font, m);
        QVERIFY(plain);
        for (const auto &row : plain->runs)
            for (const auto &r : row)
                QVERIFY(!(r.style & Typeset::kStyleWave));
    }

    // ---- Курсив, подчёркивание, зачёркивание и свой цвет слов в новой раскладке ----
    void bubbleStyles() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Regular.ttf");
        QImage img(420, 280, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(210, 140), 200, 130);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        const std::vector<float> dt = Typeset::edgeDistance(m);
        const Typeset::Marked mk = Typeset::markStyles("ЭТО //ОЧЕНЬ// __ВАЖНО__ И {s}НЕ{/s} {#ff3300}ОПАСНО{/} **СОВСЕМ**");
        QCOMPARE(mk.colors, QStringList{"#ff3300"});
        const Typeset::StyledText st = Typeset::decodeStyled(mk.text);
        QCOMPARE(st.text, QString("ЭТО ОЧЕНЬ ВАЖНО И НЕ ОПАСНО СОВСЕМ"));
        QCOMPARE(Typeset::encodeStyled(st.text, st.style, st.color), mk.text); // пометки туда и обратно
        Typeset::Style style;
        style.wordColors = mk.colors;
        for (double angle : {0.0, 15.0}) {
            Typeset::BubbleOptions o;
            o.angle = angle;
            const auto lay = Typeset::layoutBubble(mk.text, font, m, o);
            QVERIFY(lay && lay->fits);
            // каждый кусок оформлен как в тексте
            QHash<QString, quint8> seen;
            QString red;
            for (const auto &row : lay->runs)
                for (const auto &r : row) {
                    for (const QString &w : r.text.split(' ', Qt::SkipEmptyParts))
                        seen[w] |= r.style;
                    if (r.color == 0)
                        red += r.text;
                }
            QVERIFY(seen.value("ОЧЕНЬ") & Typeset::kStyleItalic);
            QVERIFY(seen.value("ВАЖНО") & Typeset::kStyleUnder);
            QVERIFY(seen.value("НЕ") & Typeset::kStyleStrike);
            QVERIFY(seen.value("СОВСЕМ") & Typeset::kStyleBold);
            QCOMPARE(int(seen.value("ЭТО")), 0);
            QCOMPARE(red.trimmed(), QString("ОПАСНО"));
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, style);
            auto count = [&](const Typeset::Rendered &rr, qint64 *redInk) {
                qint64 ink = 0;
                for (int y = 0; y < rr.layer.height(); ++y)
                    for (int x = 0; x < rr.layer.width(); ++x) {
                        const uchar *px = rr.layer.constScanLine(y) + x * 4;
                        if (px[3] < 128)
                            continue;
                        ++ink;
                        if (redInk && px[0] > 200 && px[1] < 110 && px[2] < 60)
                            ++*redInk;
                    }
                return ink;
            };
            qint64 redInk = 0;
            const qint64 ink = count(r, &redInk);
            QVERIFY(redInk > 40);
            double air = 1e9;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x)
                    if (r.layer.constScanLine(y)[x * 4 + 3] >= 128) {
                        const int px = x + r.left, py = y + r.top;
                        QVERIFY(px >= 0 && py >= 0 && px < m.w && py < m.h && m.at(px, py));
                        air = qMin(air, double(dt[size_t(py) * m.w + px]));
                    }
            QVERIFY2(air >= 0.8 * lay->letter, qPrintable(QString("угол %1: воздух %2 при букве %3").arg(angle).arg(air).arg(lay->letter)));
            // без подчёркивания и зачёркивания краски меньше; без курсива картинка другая
            auto without = [&](quint8 bit) {
                Typeset::BubbleLayout b = *lay;
                for (auto &row : b.runs)
                    for (auto &run : row)
                        run.style &= ~bit;
                return Typeset::renderBubble(b, font, style);
            };
            const qint64 noUnder = count(without(Typeset::kStyleUnder), nullptr), noStrike = count(without(Typeset::kStyleStrike), nullptr);
            QVERIFY(ink > noUnder + 15);
            QVERIFY(ink > noStrike + 5);
            QVERIFY(without(Typeset::kStyleItalic).layer != r.layer);
            qInfo().noquote() << QString("оформление, угол %1: размер %2, краски %3 (без подчёркивания %4, без зачёркивания %5), красных точек %6")
                                     .arg(angle).arg(lay->layout.font->size()).arg(ink).arg(noUnder).arg(noStrike).arg(redInk);
        }
        // в сдвоенном пузыре оформление и цвет не теряются при делении фразы
        QImage two(420, 300, QImage::Format_Grayscale8);
        two.fill(0);
        {
            QPainter p(&two);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(120, 110), 95, 90);
            p.drawEllipse(QPointF(280, 190), 100, 95);
        }
        Typeset::Mask m2;
        m2.w = two.width();
        m2.h = two.height();
        m2.bits.resize(size_t(m2.w) * m2.h);
        for (int y = 0; y < m2.h; ++y)
            for (int x = 0; x < m2.w; ++x)
                m2.bits[size_t(y) * m2.w + x] = two.constScanLine(y)[x] > 127;
        const Typeset::Marked mk2 = Typeset::markStyles("ТЫ ЭТО ВИДЕЛ? ВОТ {#ff3300}ЭТО{/} //ДА!//");
        const QList<Typeset::BubblePart> parts = Typeset::layoutBubbleParts(mk2.text, font, m2);
        QCOMPARE(int(parts.size()), 2);
        const Typeset::StyledText second = Typeset::decodeStyled(parts[1].text);
        QCOMPARE(second.text, QString("ВОТ ЭТО ДА!"));
        QCOMPARE(int(second.color[4]), 0);
        QVERIFY(second.style[8] & Typeset::kStyleItalic);
    }

    // ---- Надпись поверх рисунка: внутри рамки оригинального текста, выравнивание как в оригинале ----
    void frameLayout() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        const QString text = "ПЯТЬ ЛЕТ СПУСТЯ, ГДЕ-ТО НА ОКРАИНЕ ГОРОДА...";
        const QPointF center(300, 220);
        const QSizeF size(260, 120);
        for (double angle : {0.0, -12.0})
            for (int align : {0, -1, 1}) {
                Typeset::BubbleOptions o;
                o.angle = angle;
                const auto lay = Typeset::layoutFrame(text, font, center, size, align, o);
                QVERIFY(lay && lay->fits);
                const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
                // краска — внутри рамки (в системе рамки), с запасом в одну точку на сглаживание
                const double rad = angle * 3.14159265358979323846 / 180.0, co = std::cos(rad), si = std::sin(rad);
                double minU = 1e9, maxU = -1e9, minV = 1e9, maxV = -1e9;
                QList<double> rowLeft, rowRight;
                for (int y = 0; y < r.layer.height(); ++y)
                    for (int x = 0; x < r.layer.width(); ++x) {
                        if (r.layer.constScanLine(y)[x * 4 + 3] < 128)
                            continue;
                        const double px = x + r.left - center.x(), py = y + r.top - center.y();
                        const double u = px * co - py * si, v = px * si + py * co; // обратно в систему рамки
                        minU = qMin(minU, u);
                        maxU = qMax(maxU, u);
                        minV = qMin(minV, v);
                        maxV = qMax(maxV, v);
                    }
                QVERIFY2(minU >= -size.width() / 2 - 1.5 && maxU <= size.width() / 2 + 1.5 && minV >= -size.height() / 2 - 1.5 && maxV <= size.height() / 2 + 1.5,
                         qPrintable(QString("угол %1, выравнивание %2: краска %3..%4 × %5..%6").arg(angle).arg(align).arg(minU).arg(maxU).arg(minV).arg(maxV)));
                // прижато к своему краю рамки (буквы начинаются не дальше трёх точек от него)
                if (align < 0)
                    QVERIFY2(minU <= -size.width() / 2 + 4, qPrintable(QString("слева зазор %1").arg(minU + size.width() / 2)));
                if (align > 0)
                    QVERIFY2(maxU >= size.width() / 2 - 4, qPrintable(QString("справа зазор %1").arg(size.width() / 2 - maxU)));
                // буквы крупные: блок занимает заметную часть рамки
                QVERIFY((maxU - minU) > 0.75 * size.width() || (maxV - minV) > 0.75 * size.height());
                if (angle == 0.0 && align == 0)
                    qInfo().noquote() << "надпись в рамке 260×120: размер" << lay->layout.font->size() << lay->layout.lines.join(" / ");
            }
    }

    // ---- Правка отдельных букв: размер от базовой линии, смещение базовой линии, поворот куска и каждой буквы ----
    void bubbleLetters() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        // запись: три числа как раньше, четвёртое — поворот всего куска
        QVERIFY(Typeset::markStyles("{=150%,-8°,4px}А{/=}").letters == (QList<Typeset::LetterFix>{Typeset::LetterFix{150, -8, 4, 0}}));
        QVERIFY(Typeset::markStyles("{=100%,0°,0px,20°}А{/=}").letters == (QList<Typeset::LetterFix>{Typeset::LetterFix{100, 0, 0, 20}}));
        // рамка краски куска: где на странице нарисованы буквы с правкой (остальной текст — обычный)
        struct Box { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; qint64 ink = 0; };
        auto inkBox = [](const Typeset::Rendered &r, int fromX, int toX) {
            Box b;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x) {
                    const int px = x + r.left;
                    if (px < fromX || px >= toX || r.layer.constScanLine(y)[x * 4 + 3] < 128)
                        continue;
                    b.x0 = qMin(b.x0, px);
                    b.x1 = qMax(b.x1, px);
                    b.y0 = qMin(b.y0, y + r.top);
                    b.y1 = qMax(b.y1, y + r.top);
                    ++b.ink;
                }
            return b;
        };
        auto lay = [&](const QString &src, Typeset::Rendered *out, Typeset::BubbleLayout *layout = nullptr) {
            const Typeset::Marked mk = Typeset::markStyles(src);
            Typeset::BubbleOptions o;
            o.letterAdj = mk.letters;
            o.maxSize = 40; // чтобы размер букв в сравнениях был один и тот же
            const auto l = Typeset::layoutFrame(mk.text, font, QPointF(400, 300), QSizeF(700, 500), 0, o);
            if (!l)
                return false;
            if (layout)
                *layout = *l;
            *out = Typeset::renderBubble(*l, font, Typeset::Style());
            return true;
        };
        Typeset::Rendered plain, big, up, down;
        Typeset::BubbleLayout lp, lb;
        QVERIFY(lay("НН", &plain, &lp));
        QVERIFY(lay("Н{=200%}Н{/=}", &big, &lb));
        QCOMPARE(lp.layout.font->size(), 40);
        QCOMPARE(lb.layout.font->size(), 40);
        // размер от базовой линии: низ большой буквы на той же строке, что у обычной, а сама она вдвое выше
        const int split = int(lb.layout.center->x()) - 12; // левее — обычная буква, правее — большая
        const Box small = inkBox(big, 0, split), large = inkBox(big, split, 10000);
        QVERIFY2(std::abs(small.y1 - large.y1) <= 1, qPrintable(QString("низ обычной %1, большой %2").arg(small.y1).arg(large.y1)));
        const double ratio = double(large.y1 - large.y0 + 1) / double(small.y1 - small.y0 + 1);
        QVERIFY2(ratio > 1.9 && ratio < 2.1, qPrintable(QString("высота большой к обычной %1").arg(ratio)));
        // смещение базовой линии: плюс — вверх, минус — вниз, ровно на столько точек
        QVERIFY(lay("Н{=100%,0°,9px}Н{/=}", &up));
        QVERIFY(lay("Н{=100%,0°,-9px}Н{/=}", &down));
        const Box base = inkBox(plain, 400, 10000), raised = inkBox(up, 400, 10000), lowered = inkBox(down, 400, 10000);
        QCOMPARE(base.y1 - raised.y1, 9);
        QCOMPARE(lowered.y1 - base.y1, 9);
        // поворот каждой буквы на 90°: слово остаётся строкой (шире, чем выше); поворот всего куска на 90°: слово встаёт столбом
        Typeset::Rendered each, whole, word;
        QVERIFY(lay("НОМЕР", &word));
        QVERIFY(lay("{=100%,90°}НОМЕР{/=}", &each));
        QVERIFY(lay("{=100%,0°,0px,90°}НОМЕР{/=}", &whole));
        const Box bw = inkBox(word, 0, 10000), be = inkBox(each, 0, 10000), bwh = inkBox(whole, 0, 10000);
        QVERIFY((be.x1 - be.x0) > 2 * (be.y1 - be.y0));
        QVERIFY((bwh.y1 - bwh.y0) > 2 * (bwh.x1 - bwh.x0));
        QVERIFY2(std::abs((bwh.y1 - bwh.y0) - (bw.x1 - bw.x0)) <= 3, qPrintable(QString("строка %1, столб %2").arg(bw.x1 - bw.x0).arg(bwh.y1 - bwh.y0))); // столб такой же длины, как была строка
        QVERIFY(each.layer != word.layer);
        qInfo().noquote() << QString("правка букв: высота большой к обычной %1; строка %2×%3, буквы на боку %4×%5, кусок столбом %6×%7")
                                 .arg(ratio, 0, 'f', 2).arg(bw.x1 - bw.x0 + 1).arg(bw.y1 - bw.y0 + 1).arg(be.x1 - be.x0 + 1).arg(be.y1 - be.y0 + 1)
                                 .arg(bwh.x1 - bwh.x0 + 1).arg(bwh.y1 - bwh.y0 + 1);
        // в пузыре: увеличенное слово шире и выше — текст всё равно внутри пузыря с воздухом, пометки не теряются
        QImage img(420, 280, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(210, 140), 200, 130);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        const std::vector<float> dt = Typeset::edgeDistance(m);
        const Typeset::Marked mk = Typeset::markStyles("ЭТО БЫЛО {=160%,-10°,0px,6°}ОЧЕНЬ{/=} ГРОМКО, ПРАВДА?");
        const Typeset::StyledText st = Typeset::decodeStyled(mk.text);
        QCOMPARE(Typeset::encodeStyled(st.text, st.style, st.color, st.fix), mk.text);
        Typeset::BubbleOptions o;
        o.letterAdj = mk.letters;
        const auto l = Typeset::layoutBubble(mk.text, font, m, o);
        QVERIFY(l && l->fits);
        const Typeset::Rendered r = Typeset::renderBubble(*l, font, Typeset::Style());
        double air = 1e9;
        for (int y = 0; y < r.layer.height(); ++y)
            for (int x = 0; x < r.layer.width(); ++x)
                if (r.layer.constScanLine(y)[x * 4 + 3] >= 128) {
                    const int px = x + r.left, py = y + r.top;
                    QVERIFY(px >= 0 && py >= 0 && px < m.w && py < m.h && m.at(px, py));
                    air = qMin(air, double(dt[size_t(py) * m.w + px]));
                }
        QVERIFY2(air >= 0.7 * l->letter, qPrintable(QString("воздух %1 при букве %2").arg(air).arg(l->letter)));
        // без правки те же буквы ложатся крупнее: увеличенное слово занимает место
        const auto l0 = Typeset::layoutBubble("ЭТО БЫЛО ОЧЕНЬ ГРОМКО, ПРАВДА?", font, m);
        QVERIFY(l0 && l0->layout.font->size() >= l->layout.font->size());
        // шаг строк разный: больше места только там, где крупное слово, а не между всеми строками
        QVERIFY(l->tops.size() == l->layout.lines.size() && l->tops.size() >= 3);
        double minGap = 1e9, maxGap = 0;
        QStringList gaps;
        for (int i = 1; i < l->tops.size(); ++i) {
            const double g = l->tops[i] - l->tops[i - 1];
            minGap = qMin(minGap, g);
            maxGap = qMax(maxGap, g);
            gaps << QString::number(g, 'f', 1);
        }
        qInfo().noquote() << "строки:" << l->layout.lines.join(" / ") << "; шаги:" << gaps.join(", ") << "; высота буквы" << l->layout.cap;
        QVERIFY(maxGap > minGap + 2);
        QVERIFY(minGap >= l->layout.cap * 1.1);
        qInfo() << "в пузыре: размер с правкой" << l->layout.font->size() << ", без неё" << l0->layout.font->size() << ", воздух" << air << "при букве" << l->letter;
    }

    // ---- Эффекты слоя, шаг 1: обводка, вторая обводка, тень, свечение, наложение цвета, «Заливка» ----
    void effectsBasics() {
        // круг радиусом 40 в картинке 120×120 и квадрат 60×60 — формы, у которых ответ известен заранее
        auto disc = [](double r) {
            QImage img(120, 120, QImage::Format_RGBA8888);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(40, 90, 200));
            p.drawEllipse(QPointF(60, 60), r, r);
            return img;
        };
        const QImage circle = disc(40);
        auto pieceOf = [](const QList<Effects::Piece> &ps, const QString &what) {
            for (const Effects::Piece &p : ps)
                if (p.what == what)
                    return p;
            return Effects::Piece();
        };
        auto mass = [](const QImage &img) {
            double sum = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    sum += img.constScanLine(y)[x * 4 + 3] / 255.0;
            return sum;
        };
        // непрозрачность куска в точке страницы
        auto alphaAt = [](const Effects::Piece &p, int x, int y) {
            const QPoint q = QPoint(x, y) - p.pos;
            return q.x() < 0 || q.y() < 0 || q.x() >= p.image.width() || q.y() >= p.image.height() ? 0 : int(p.image.constScanLine(q.y())[q.x() * 4 + 3]);
        };
        const double pi = 3.14159265358979323846;
        // расстояние до края круга: в центре −40, на 10 точек снаружи +10
        {
            std::vector<float> a(120 * 120);
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 120; ++x)
                    a[size_t(y) * 120 + x] = circle.constScanLine(y)[x * 4 + 3] / 255.0f;
            const std::vector<float> sd = Effects::signedDistance(a, 120, 120);
            double worst = 0;
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 120; ++x) {
                    const double truth = std::hypot(x + 0.5 - 60, y + 0.5 - 60) - 40;
                    if (truth > -30 && truth < 18) // у самого края картинки расстояние не с чем сравнить
                        worst = qMax(worst, std::abs(sd[size_t(y) * 120 + x] - truth));
                }
            qInfo().noquote() << QString("расстояние до края круга: наибольшая ошибка %1 точки").arg(worst, 0, 'f', 2);
            QVERIFY(worst < 0.45);
        }
        // обводка 6 точек: снаружи, внутри, по центру — площадь кольца как по формуле
        struct Ring { Effects::Effect::Position pos; double r0, r1; };
        for (const Ring &ring : {Ring{Effects::Effect::Position::Outside, 40, 46}, Ring{Effects::Effect::Position::Inside, 34, 40}, Ring{Effects::Effect::Position::Center, 37, 43}}) {
            Effects::Style st;
            Effects::Effect e;
            e.type = Effects::Effect::Type::Stroke;
            e.size = 6;
            e.position = ring.pos;
            e.color = QColor(255, 255, 255);
            st.effects << e;
            const Effects::Piece s = pieceOf(Effects::render(circle, QPoint(100, 50), st), "stroke");
            QVERIFY(!s.image.isNull());
            const double want = pi * (ring.r1 * ring.r1 - ring.r0 * ring.r0), got = mass(s.image);
            QVERIFY2(std::abs(got - want) < 0.012 * want, qPrintable(QString("кольцо %1–%2: площадь %3, по формуле %4").arg(ring.r0).arg(ring.r1).arg(got).arg(want)));
            // середина кольца закрашена целиком, в полутора точках за краями — пусто (центр круга на странице — 160, 110)
            const int mid = int(std::lround((ring.r0 + ring.r1) / 2));
            QCOMPARE(alphaAt(s, 160 + mid, 110), 255);
            QCOMPARE(alphaAt(s, 160, 110 - mid), 255);
            QCOMPARE(alphaAt(s, 160 + int(ring.r1) + 2, 110), 0);
            QCOMPARE(alphaAt(s, 160 + int(ring.r0) - 3, 110), 0);
        }
        // у квадрата обводка снаружи скруглена на углах: по диагонали от угла она кончается на расстоянии толщины
        {
            QImage sq(100, 100, QImage::Format_RGBA8888);
            sq.fill(Qt::transparent);
            QPainter p(&sq);
            p.fillRect(20, 20, 60, 60, QColor(200, 30, 30));
            p.end();
            Effects::Style st;
            Effects::Effect e;
            e.type = Effects::Effect::Type::Stroke;
            e.size = 8;
            st.effects << e;
            const Effects::Piece s = pieceOf(Effects::render(sq, QPoint(0, 0), st), "stroke");
            QCOMPARE(alphaAt(s, 80 + 4, 80 + 4), 255);  // 5,7 точки от угла — внутри обводки
            QCOMPARE(alphaAt(s, 80 + 7, 80 + 7), 0);    // 9,9 точки — уже снаружи (у острого угла было бы закрашено)
            QCOMPARE(alphaAt(s, 80 + 6, 50), 255);      // сбоку — ровно 8 точек
            QCOMPARE(alphaAt(s, 80 + 9, 50), 0);
            QCOMPARE(alphaAt(s, 50, 50), 0);            // под самим квадратом обводки снаружи нет
        }
        // вторая обводка — кольцо сразу за первой
        {
            Effects::Style st;
            Effects::Effect a, b;
            a.type = b.type = Effects::Effect::Type::Stroke;
            a.size = 5;
            b.size = 7;
            b.second = true;
            st.effects << a << b;
            const QList<Effects::Piece> ps = Effects::render(circle, QPoint(0, 0), st);
            const double want = pi * (52.0 * 52 - 45.0 * 45), got = mass(pieceOf(ps, "stroke2").image);
            QVERIFY2(std::abs(got - want) < 0.012 * want, qPrintable(QString("вторая обводка: площадь %1, по формуле %2").arg(got).arg(want)));
            // порядок кусков снизу вверх: вторая обводка, буквы, первая обводка
            QCOMPARE(ps.size(), 3);
            QCOMPARE(ps[0].what, QString("stroke2"));
            QCOMPARE(ps[1].what, QString("fill"));
            QCOMPARE(ps[2].what, QString("stroke"));
        }
        // тень: без размытия — та же форма со сдвигом; с размытием — та же «масса», но мягкий край; «размах» 100% — форма шире на размер
        {
            Effects::Style st;
            Effects::Effect e;
            e.type = Effects::Effect::Type::DropShadow;
            e.dx = 9;
            e.dy = 5;
            e.knockout = false;
            st.effects << e;
            const Effects::Piece hard = pieceOf(Effects::render(circle, QPoint(0, 0), st), "shadow");
            for (const QPoint &q : {QPoint(60, 60), QPoint(30, 40), QPoint(99, 60), QPoint(101, 60), QPoint(15, 15)})
                QCOMPARE(alphaAt(hard, q.x() + 9, q.y() + 5), int(circle.constScanLine(q.y())[q.x() * 4 + 3]));
            st.effects[0].size = 14;
            const Effects::Piece soft = pieceOf(Effects::render(circle, QPoint(0, 0), st), "shadow");
            QVERIFY2(std::abs(mass(soft.image) - mass(circle)) < 0.01 * mass(circle), qPrintable(QString("масса тени %1, формы %2").arg(mass(soft.image)).arg(mass(circle))));
            QVERIFY(alphaAt(soft, 60 + 9 + 40, 60 + 5) > 90 && alphaAt(soft, 60 + 9 + 40, 60 + 5) < 165); // на самом краю — примерно половина
            QVERIFY(alphaAt(soft, 60 + 9 + 55, 60 + 5) < 12);
            st.effects[0].spread = 1.0;
            const Effects::Piece wide = pieceOf(Effects::render(circle, QPoint(0, 0), st), "shadow");
            const double want = pi * 54.0 * 54;
            QVERIFY2(std::abs(mass(wide.image) - want) < 0.012 * want, qPrintable(QString("размах 100%: площадь %1, по формуле %2").arg(mass(wide.image)).arg(want)));
            // «слой выбивает тень»: под самой формой тени нет
            st.effects[0].knockout = true;
            st.effects[0].spread = 0;
            const Effects::Piece cut = pieceOf(Effects::render(circle, QPoint(0, 0), st), "shadow");
            QCOMPARE(alphaAt(cut, 60, 60), 0);
            QVERIFY(alphaAt(cut, 60 + 46, 60 + 5) > 40);
        }
        // свечение: ровное во все стороны, под формой его нет; порядок в списке = порядок на картинке (выше в списке — поверх)
        {
            Effects::Style st;
            Effects::Effect glow, shadow;
            glow.type = Effects::Effect::Type::OuterGlow;
            glow.size = 12;
            glow.color = QColor(255, 220, 0);
            shadow.type = Effects::Effect::Type::DropShadow;
            shadow.size = 6;
            shadow.dx = shadow.dy = 4;
            st.effects << glow << shadow; // свечение над тенью
            const QList<Effects::Piece> ps = Effects::render(circle, QPoint(0, 0), st);
            QCOMPARE(ps.size(), 3);
            QCOMPARE(ps[0].what, QString("shadow"));
            QCOMPARE(ps[1].what, QString("glow"));
            const Effects::Piece g = ps[1];
            QCOMPARE(alphaAt(g, 60, 60), 0);
            const int right = alphaAt(g, 60 + 44, 60), left = alphaAt(g, 60 - 45, 60), top = alphaAt(g, 60, 60 - 45), bottom = alphaAt(g, 60, 60 + 44);
            QVERIFY(right > 30 && std::abs(right - left) <= 3 && std::abs(top - bottom) <= 3 && std::abs(right - top) <= 3);
        }
        // вместе, через общий сборщик страницы: «Заливка» 0% прячет буквы, обводка остаётся; наложение цвета перекрашивает буквы;
        // прозрачность слоя действует на всё
        {
            Layer bg = raster("bg", QImage(200, 200, QImage::Format_RGBA8888));
            bg.image.fill(QColor(255, 255, 255));
            Layer l = raster("c", circle, QPoint(40, 40));
            Effects::Style st;
            Effects::Effect s, o;
            s.type = Effects::Effect::Type::Stroke;
            s.size = 6;
            s.color = QColor(0, 0, 0);
            o.type = Effects::Effect::Type::ColorOverlay;
            o.color = QColor(255, 0, 0);
            st.effects << s << o;
            QImage page = Compositor::flatten({bg, Effects::expand(l, st)}, QSize(200, 200));
            QCOMPARE(page.pixelColor(100, 100), QColor(255, 0, 0));       // буквы перекрашены
            QCOMPARE(page.pixelColor(100 + 43, 100), QColor(0, 0, 0));    // обводка
            QCOMPARE(page.pixelColor(100 + 50, 100), QColor(255, 255, 255));
            // «Заливка» 0%: самих букв не видно, а всё, что нарисовано эффектами, остаётся — и обводка, и цвет на буквах
            st.fillOpacity = 0;
            page = Compositor::flatten({bg, Effects::expand(l, st)}, QSize(200, 200));
            QCOMPARE(page.pixelColor(100, 100), QColor(255, 0, 0));
            QCOMPARE(page.pixelColor(100 + 43, 100), QColor(0, 0, 0));
            st.effects[1].on = false; // без наложения цвета
            page = Compositor::flatten({bg, Effects::expand(l, st)}, QSize(200, 200));
            QCOMPARE(page.pixelColor(100, 100), QColor(255, 255, 255));   // букв не видно
            QCOMPARE(page.pixelColor(100 + 43, 100), QColor(0, 0, 0));    // обводка осталась
            // «Заливка» 50% и наложение цвета 50%: под цветом буквы видны наполовину
            st.effects[1].on = true;
            st.effects[1].opacity = 0.5;
            st.fillOpacity = 0.5;
            page = Compositor::flatten({bg, Effects::expand(l, st)}, QSize(200, 200));
            {
                // в точке закрашено 0,5 + 0,5·0,5 = 0,75: красный наложения и цвет круга (40, 90, 200) в долях 0,5 : 0,25, остальное — белый лист
                const QColor c = page.pixelColor(100, 100);
                QVERIFY2(std::abs(c.red() - 201) <= 2 && std::abs(c.green() - 86) <= 2 && std::abs(c.blue() - 114) <= 2, qPrintable(c.name()));
            }
            st.effects[1].opacity = 1.0;
            st.fillOpacity = 0;
            st.effects[1].on = false;
            l.opacity = 0.5f;
            page = Compositor::flatten({bg, Effects::expand(l, st)}, QSize(200, 200));
            const QColor half = page.pixelColor(100 + 43, 100);
            QVERIFY(std::abs(half.red() - 128) <= 1 && std::abs(half.green() - 128) <= 1);
            // без эффектов слой остаётся как был
            QCOMPARE(int(Effects::expand(l, Effects::Style()).kind), int(Layer::Kind::Raster));
        }
        // скорость: слой фразы 400×200 с обводкой, тенью и свечением
        {
            QImage big(400, 200, QImage::Format_RGBA8888);
            big.fill(Qt::transparent);
            QPainter p(&big);
            p.setRenderHint(QPainter::Antialiasing);
            QFont f;
            f.setPixelSize(90);
            f.setBold(true);
            p.setFont(f);
            p.setPen(Qt::black);
            p.drawText(big.rect(), Qt::AlignCenter, "AB");
            p.end();
            Effects::Style st;
            Effects::Effect s, sh, g;
            s.type = Effects::Effect::Type::Stroke;
            s.size = 5;
            sh.type = Effects::Effect::Type::DropShadow;
            sh.size = 10;
            sh.dx = sh.dy = 6;
            g.type = Effects::Effect::Type::OuterGlow;
            g.size = 14;
            st.effects << s << g << sh;
            QElapsedTimer t;
            t.start();
            for (int k = 0; k < 5; ++k)
                Effects::render(big, QPoint(0, 0), st);
            qInfo().noquote() << QString("эффекты слоя 400×200 (обводка, свечение, тень): %1 мс").arg(t.nsecsElapsed() / 5e6, 0, 'f', 1);
        }
    }

    // ---- Эффекты слоя, шаг 2: градиент букв и обводки, наложение узора ----
    void effectsGradient() {
        using E = Effects::Effect;
        using G = Effects::Gradient;
        // серый прямоугольник 100×40 с прозрачными полями по 10 точек: рамка перехода — сам прямоугольник
        QImage img(120, 60, QImage::Format_RGBA8888);
        img.fill(Qt::transparent);
        {
            QPainter p(&img);
            p.fillRect(10, 10, 100, 40, QColor(128, 128, 128));
        }
        auto fillOf = [&](const E &e) {
            Effects::Style st;
            st.effects << e;
            for (const Effects::Piece &p : Effects::render(img, QPoint(0, 0), st))
                if (p.what == "fill")
                    return onCanvas(p, img.size());
            return QImage();
        };
        auto grad = [](G::Kind kind, double angle) {
            E e;
            e.type = E::Type::GradientOverlay;
            e.gradient.kind = kind;
            e.gradient.angle = angle;
            return e;
        };
        auto gray = [](const QImage &f, int x, int y) { return int(f.constScanLine(y)[x * 4]); };
        // линейный, 0°: слева чёрный, справа белый, ровно по ширине прямоугольника; форма букв не меняется
        {
            const QImage f = fillOf(grad(G::Kind::Linear, 0));
            for (int x : {10, 35, 60, 85, 109})
                QVERIFY2(std::abs(gray(f, x, 30) - int(std::lround(255.0 * (x - 10 + 0.5) / 100.0))) <= 1, qPrintable(QString("x=%1: %2").arg(x).arg(gray(f, x, 30))));
            QCOMPARE(gray(f, 60, 12), gray(f, 60, 48)); // поперёк перехода цвет один
            QCOMPARE(int(f.constScanLine(5)[5 * 4 + 3]), 0);
            QCOMPARE(int(f.constScanLine(30)[60 * 4 + 3]), 255);
        }
        // 90°: снизу чёрный, сверху белый; 180°: справа налево; «обратный» — наоборот
        {
            const QImage up = fillOf(grad(G::Kind::Linear, 90));
            QVERIFY(gray(up, 60, 10) > 245 && gray(up, 60, 49) < 12);
            const QImage back = fillOf(grad(G::Kind::Linear, 180));
            QVERIFY(gray(back, 12, 30) > 245 && gray(back, 107, 30) < 12);
            E e = grad(G::Kind::Linear, 0);
            e.gradient.reverse = true;
            const QImage rev = fillOf(e);
            QVERIFY(gray(rev, 12, 30) > 245 && gray(rev, 107, 30) < 12);
        }
        // масштаб 50%: переход вдвое короче, по краям — крайние цвета
        {
            E e = grad(G::Kind::Linear, 0);
            e.gradient.scale = 0.5;
            const QImage f = fillOf(e);
            QCOMPARE(gray(f, 20, 30), 0);
            QCOMPARE(gray(f, 100, 30), 255);
            QVERIFY(std::abs(gray(f, 60, 30) - 130) <= 4);
        }
        // радиальный: в середине первый цвет, к краям по ширине — последний; зеркальный: одинаково влево и вправо от середины
        {
            const QImage rad = fillOf(grad(G::Kind::Radial, 0));
            QVERIFY(gray(rad, 60, 30) < 6);
            QVERIFY(gray(rad, 108, 30) > 240);
            QVERIFY(std::abs(gray(rad, 60, 12) - int(255 * 17.5 / 50)) <= 3); // вверх от середины на 17,5 точки из 50
            const QImage ref = fillOf(grad(G::Kind::Reflected, 0));
            QCOMPARE(gray(ref, 40, 30), gray(ref, 79, 30));
            QVERIFY(gray(ref, 59, 30) < 6 && gray(ref, 11, 30) > 245);
            // ромб: по диагонали темнее к середине и светлее, чем у радиального на том же месте
            const QImage dia = fillOf(grad(G::Kind::Diamond, 0));
            QVERIFY(gray(dia, 60, 30) < 8);
            QVERIFY(gray(dia, 80, 45) > gray(rad, 80, 45));
            // угловой: вокруг середины — весь переход; направо от середины — начало, сразу под этой линией — конец
            const QImage ang = fillOf(grad(G::Kind::Angle, 0));
            QVERIFY(gray(ang, 100, 29) < 8);
            QVERIFY(gray(ang, 100, 31) > 247);
            QVERIFY(std::abs(gray(ang, 20, 30) - 128) <= 6); // налево — середина перехода
        }
        // три точки цвета и полупрозрачность: красный → зелёный → синий, наложение на 50%
        {
            E e = grad(G::Kind::Linear, 0);
            e.gradient.stops = {{0.0, QColor(255, 0, 0)}, {0.5, QColor(0, 255, 0)}, {1.0, QColor(0, 0, 255)}};
            QImage f = fillOf(e);
            QVERIFY(f.pixelColor(11, 30).red() > 245 && f.pixelColor(60, 30).green() > 245 && f.pixelColor(108, 30).blue() > 245);
            QVERIFY(std::abs(f.pixelColor(35, 30).red() - 128) <= 4 && std::abs(f.pixelColor(35, 30).green() - 128) <= 4);
            e.opacity = 0.5;
            f = fillOf(e);
            QVERIFY(std::abs(f.pixelColor(60, 30).green() - 192) <= 2 && std::abs(f.pixelColor(60, 30).red() - 64) <= 2); // пополам с серым 128
        }
        // цвет поверх градиента, градиент поверх узора (как в Photoshop)
        {
            Effects::Style st;
            E color, g = grad(G::Kind::Linear, 0), pat;
            color.type = E::Type::ColorOverlay;
            color.color = QColor(10, 200, 30);
            pat.type = E::Type::PatternOverlay;
            pat.pattern = QImage(2, 2, QImage::Format_RGBA8888);
            pat.pattern.fill(QColor(255, 0, 255));
            st.effects << pat << g << color;
            QCOMPARE(onCanvas(Effects::render(img, QPoint(0, 0), st)[0], img.size()).pixelColor(60, 30), QColor(10, 200, 30));
            st.effects[2].on = false;
            QVERIFY(std::abs(onCanvas(Effects::render(img, QPoint(0, 0), st)[0], img.size()).pixelColor(60, 30).red() - 128) <= 3); // виден градиент
            st.effects[1].on = false;
            QCOMPARE(onCanvas(Effects::render(img, QPoint(0, 0), st)[0], img.size()).pixelColor(60, 30), QColor(255, 0, 255));       // виден узор
        }
        // узор: плитка 2×2 «шахматка» повторяется от левого верхнего угла букв; масштаб 3 — клетки по 3 точки
        {
            E pat;
            pat.type = E::Type::PatternOverlay;
            pat.pattern = QImage(2, 2, QImage::Format_RGBA8888);
            pat.pattern.setPixelColor(0, 0, Qt::black);
            pat.pattern.setPixelColor(1, 1, Qt::black);
            pat.pattern.setPixelColor(1, 0, Qt::white);
            pat.pattern.setPixelColor(0, 1, Qt::white);
            QImage f = fillOf(pat);
            QCOMPARE(gray(f, 10, 10), 0);
            QCOMPARE(gray(f, 11, 10), 255);
            QCOMPARE(gray(f, 10, 11), 255);
            QCOMPARE(gray(f, 11, 11), 0);
            QCOMPARE(gray(f, 50, 30), 0);
            pat.patternScale = 3;
            f = fillOf(pat);
            QCOMPARE(gray(f, 11, 11), 0);   // середина первой клетки 3×3
            QCOMPARE(gray(f, 14, 11), 255); // середина второй
            QCOMPARE(gray(f, 14, 14), 0);
        }
        // обводка с переходом цвета: слева один цвет, справа другой, форма кольца та же, что у обычной
        {
            Effects::Style plain, graded;
            E s;
            s.type = E::Type::Stroke;
            s.size = 6;
            s.color = Qt::black;
            plain.effects << s;
            s.useGradient = true;
            s.gradient.angle = 0;
            s.gradient.stops = {{0.0, QColor(255, 0, 0)}, {1.0, QColor(0, 0, 255)}};
            graded.effects << s;
            const Effects::Piece a = Effects::render(img, QPoint(0, 0), plain).last(), b = Effects::render(img, QPoint(0, 0), graded).last();
            QCOMPARE(a.what, QString("stroke"));
            QCOMPARE(a.image.size(), b.image.size());
            for (int y = 0; y < a.image.height(); ++y)
                for (int x = 0; x < a.image.width(); ++x)
                    QCOMPARE(int(a.image.constScanLine(y)[x * 4 + 3]), int(b.image.constScanLine(y)[x * 4 + 3]));
            const QPoint off = -b.pos; // место куска на странице → точка картинки куска
            QVERIFY(b.image.pixelColor(QPoint(6, 30) + off).red() > 235 && b.image.pixelColor(QPoint(113, 30) + off).blue() > 235);
            const QColor mid = b.image.pixelColor(QPoint(60, 6) + off);
            QVERIFY(std::abs(mid.red() - 128) <= 6 && std::abs(mid.blue() - 128) <= 6);
        }
    }

    // ---- Эффекты слоя, шаг 3: внутренняя тень, свечение внутри, глянец ----
    void effectsInner() {
        using E = Effects::Effect;
        // белый круг радиусом 40 с серединой в (60, 60); чёрный эффект обычным наложением: насколько потемнело — такая сила эффекта
        QImage img(120, 120, QImage::Format_RGBA8888);
        img.fill(Qt::transparent);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(60, 60), 40, 40);
        }
        auto fillOf = [&](E e) {
            e.color = Qt::black;
            Effects::Style st;
            st.effects << e;
            for (const Effects::Piece &p : Effects::render(img, QPoint(0, 0), st))
                if (p.what == "fill")
                    return onCanvas(p, img.size());
            return QImage();
        };
        auto force = [](const QImage &f, int x, int y) { return 1.0 - f.constScanLine(y)[x * 4] / 255.0; };
        auto sameShape = [&](const QImage &f) {
            for (int y = 0; y < f.height(); ++y)
                for (int x = 0; x < f.width(); ++x)
                    if (f.constScanLine(y)[x * 4 + 3] != img.constScanLine(y)[x * 4 + 3])
                        return false;
            return true;
        };
        // внутренняя тень без размытия, сдвиг на 8 вправо: слева у края — тень полосой в 8 точек, справа и в середине — нет
        {
            E e;
            e.type = E::Type::InnerShadow;
            e.dx = 8;
            const QImage f = fillOf(e);
            QVERIFY(sameShape(f)); // форма букв не меняется
            QVERIFY(force(f, 60 - 40 + 3, 60) > 0.98);
            QVERIFY(force(f, 60 - 40 + 7, 60) > 0.5);
            QVERIFY(force(f, 60 - 40 + 10, 60) < 0.02);
            QVERIFY(force(f, 60, 60) < 0.01);
            QVERIFY(force(f, 60 + 40 - 3, 60) < 0.01);
        }
        // внутренняя тень с размытием 12 без сдвига: у самого края около половины, в 14 точках от края почти ничего;
        // «стягивание» 100% — ровная плотная полоса шириной в размер
        {
            E e;
            e.type = E::Type::InnerShadow;
            e.size = 12;
            QImage f = fillOf(e);
            const double edge = force(f, 60 + 39, 60), deep = force(f, 60 + 40 - 14, 60);
            QVERIFY2(edge > 0.33 && edge < 0.6, qPrintable(QString("у края %1").arg(edge)));
            QVERIFY2(deep < 0.03, qPrintable(QString("в глубине %1").arg(deep)));
            QVERIFY(std::abs(force(f, 60, 60 - 38) - force(f, 60 + 37, 60)) < 0.02); // во все стороны одинаково (обе точки в 37,5 от середины)
            e.spread = 1.0;
            f = fillOf(e);
            QVERIFY(force(f, 60 + 40 - 6, 60) > 0.98);
            QVERIFY(force(f, 60 + 40 - 11, 60) > 0.6);
            QVERIFY(force(f, 60 + 40 - 14, 60) < 0.02);
        }
        // свечение внутри: от края — как тень без сдвига; от середины — наоборот (в середине сильно, у края слабо)
        {
            E e;
            e.type = E::Type::InnerGlow;
            e.size = 12;
            const QImage edge = fillOf(e);
            e.fromCenter = true;
            const QImage centre = fillOf(e);
            QVERIFY(force(edge, 60 + 38, 60) > 0.3 && force(edge, 60, 60) < 0.01);
            QVERIFY(force(centre, 60, 60) > 0.99 && force(centre, 60 + 38, 60) < 0.7);
            QVERIFY(std::abs(force(edge, 60 + 34, 60) + force(centre, 60 + 34, 60) - 1.0) < 0.02); // вместе дают целое
        }
        // глянец: в глубине большой формы копии совпадают — без «инвертировать» там ничего, с ним — в полную силу;
        // у края вдоль сдвига копии расходятся — там наоборот
        {
            E e;
            e.type = E::Type::Satin;
            e.size = 8;
            e.dx = 10;
            e.dy = 0;
            e.invert = false;
            const QImage plain = fillOf(e);
            e.invert = true;
            const QImage inv = fillOf(e);
            QVERIFY(sameShape(plain));
            QVERIFY(force(plain, 60, 60) < 0.01 && force(inv, 60, 60) > 0.99);
            QVERIFY(force(plain, 60 + 36, 60) > 0.6);
            QVERIFY(force(plain, 60, 60 + 36) < 0.25); // поперёк сдвига расхождение маленькое
            QVERIFY(std::abs(force(plain, 60 + 30, 60) + force(inv, 60 + 30, 60) - 1.0) < 0.01);
        }
        // порядок на буквах: внутренняя тень поверх свечения, свечение поверх глянца, глянец поверх цвета
        {
            Effects::Style st;
            E shadow, glow, satin, color;
            shadow.type = E::Type::InnerShadow;
            shadow.spread = 1;
            shadow.size = 8;
            shadow.color = QColor(255, 0, 0);
            glow.type = E::Type::InnerGlow;
            glow.spread = 1;
            glow.size = 16;
            glow.color = QColor(0, 255, 0);
            color.type = E::Type::ColorOverlay;
            color.color = QColor(0, 0, 255);
            st.effects << color << glow << shadow; // порядок в списке на это не влияет
            const QImage f = onCanvas(Effects::render(img, QPoint(0, 0), st)[0], img.size());
            QCOMPARE(f.pixelColor(60 + 36, 60), QColor(255, 0, 0)); // 4 точки от края: тень
            QCOMPARE(f.pixelColor(60 + 28, 60), QColor(0, 255, 0)); // 12 точек: свечение
            QCOMPARE(f.pixelColor(60, 60), QColor(0, 0, 255));      // середина: цвет
        }
    }

    // ---- Эффекты слоя, шаг 4: тиснение, объём, потёртость ----
    void effectsRelief() {
        using E = Effects::Effect;
        // серый квадрат 80×80 (от 20 до 100) в картинке 120×120
        QImage img(120, 120, QImage::Format_RGBA8888);
        img.fill(Qt::transparent);
        {
            QPainter p(&img);
            p.fillRect(20, 20, 80, 80, QColor(128, 128, 128));
        }
        auto piecesOf = [&](const E &e) {
            Effects::Style st;
            st.effects << e;
            return Effects::render(img, QPoint(0, 0), st);
        };
        auto fillOf = [&](const E &e) {
            for (const Effects::Piece &p : piecesOf(e))
                if (p.what == "fill")
                    return onCanvas(p, img.size());
            return QImage();
        };
        auto gray = [](const QImage &f, int x, int y) { return int(f.constScanLine(y)[x * 4]); };
        // тиснение, свет сверху слева (120°): верхняя и левая грани светлее, нижняя и правая темнее, середина не тронута; форма та же
        {
            E e;
            e.type = E::Type::Bevel;
            e.size = 10;
            e.color = Qt::white;
            e.blend = Blend::Mode::Normal;
            e.opacity = 1;
            e.color2 = Qt::black;
            e.blend2 = Blend::Mode::Normal;
            e.opacity2 = 1;
            const QImage f = fillOf(e);
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 120; ++x)
                    QCOMPARE(int(f.constScanLine(y)[x * 4 + 3]), int(img.constScanLine(y)[x * 4 + 3]));
            QCOMPARE(gray(f, 60, 60), 128);
            const int top = gray(f, 60, 24), left = gray(f, 24, 60), bottom = gray(f, 60, 95), right = gray(f, 95, 60);
            qInfo().noquote() << QString("тиснение: сверху %1, слева %2, снизу %3, справа %4 (ровное место 128)").arg(top).arg(left).arg(bottom).arg(right);
            QVERIFY(top > 150 && left > 135 && bottom < 105 && right < 120);
            QVERIFY(top > left);     // свет больше сверху, чем сбоку (120° — ближе к «сверху»)
            QVERIFY(bottom < right);
            // свет с другой стороны — грани меняются местами
            e.angle = -60;
            const QImage g = fillOf(e);
            QVERIFY(gray(g, 60, 24) < 105 && gray(g, 60, 95) > 150);
            QVERIFY(std::abs(gray(g, 60, 95) - top) <= 3);
            // глубина больше — грани контрастнее; свет прямо сверху (высота 90°) — грани не светлее ровного места
            e.angle = 120;
            e.depth = 2;
            QVERIFY(gray(fillOf(e), 60, 24) > top + 10);
            QVERIFY(gray(fillOf(e), 60, 95) < bottom);
            e.depth = 1;
            e.altitude = 90;
            QVERIFY(gray(fillOf(e), 60, 24) <= 128);
        }
        // объём: бока тянутся в сторону от света (свет 135° — сверху слева, бока вправо вниз), на глубину; лежат под буквами
        {
            E e;
            e.type = E::Type::Volume;
            e.depth = 12;
            e.angle = 135;
            e.color = QColor(200, 0, 0);
            const QList<Effects::Piece> ps = piecesOf(e);
            QCOMPARE(ps.size(), 2);
            QCOMPARE(ps[0].what, QString("volume"));
            QCOMPARE(ps[1].what, QString("fill"));
            auto alphaAt = [&](int x, int y) {
                const QPoint q = QPoint(x, y) - ps[0].pos;
                return q.x() < 0 || q.y() < 0 || q.x() >= ps[0].image.width() || q.y() >= ps[0].image.height() ? 0 : int(ps[0].image.constScanLine(q.y())[q.x() * 4 + 3]);
            };
            QCOMPARE(alphaAt(104, 104), 255); // правый нижний угол сдвинут на 8,5 по каждой оси
            QCOMPARE(alphaAt(110, 110), 0);
            QCOMPARE(alphaAt(104, 60), 255);  // правый бок
            QCOMPARE(alphaAt(60, 104), 255);  // нижний бок
            QCOMPARE(alphaAt(16, 60), 0);     // слева и сверху боков нет
            QCOMPARE(alphaAt(60, 16), 0);
            QCOMPARE(alphaAt(106, 22), 0);    // срез угла: над правым боком пусто
            double area = 0;
            for (int y = 0; y < ps[0].image.height(); ++y)
                for (int x = 0; x < ps[0].image.width(); ++x)
                    area += ps[0].image.constScanLine(y)[x * 4 + 3] / 255.0;
            const double d = 12 / std::sqrt(2.0), want = 80.0 * 80 + 2 * 80 * d;
            QVERIFY2(std::abs(area - want) < 0.01 * want, qPrintable(QString("площадь боков с буквами %1, по формуле %2").arg(area).arg(want)));
        }
        // потёртость: тот же номер — тот же рисунок; другой номер — другой; сила 0 — ничего не стёрто; чем сильнее, тем больше стёрто
        for (E::WearKind kind : {E::WearKind::Spots, E::WearKind::Grain, E::WearKind::Scratches}) {
            E e;
            e.type = E::Type::Wear;
            e.wearKind = kind;
            e.seed = 7;
            auto left = [&](double strength, quint32 seed) {
                e.strength = strength;
                e.seed = seed;
                const QImage f = fillOf(e);
                double sum = 0;
                for (int y = 20; y < 100; ++y)
                    for (int x = 20; x < 100; ++x) {
                        if (f.isNull())
                            continue;
                        sum += f.constScanLine(y)[x * 4 + 3] / 255.0;
                    }
                return sum / 6400.0;
            };
            e.strength = 0.5;
            const QImage one = fillOf(e), again = fillOf(e);
            QVERIFY(one == again);
            e.seed = 8;
            QVERIFY(fillOf(e) != one);
            const double none = left(0, 7), weak = left(0.25, 7), mid = left(0.5, 7), strong = left(1.0, 7);
            qInfo().noquote() << QString("потёртость %1: осталось краски при силе 0 / 25 / 50 / 100% — %2 / %3 / %4 / %5")
                                     .arg(int(kind)).arg(none, 0, 'f', 2).arg(weak, 0, 'f', 2).arg(mid, 0, 'f', 2).arg(strong, 0, 'f', 2);
            QCOMPARE(none, 1.0);
            QVERIFY(weak < 1.0 && weak > mid && mid > strong);
            QVERIFY(weak > 0.6);    // слабая потёртость оставляет буквы читаемыми
            QVERIFY(strong > 0.15); // и самая сильная не стирает всё
            // стирается только краска: непрозрачность нигде не больше, чем была, и за буквами ничего не появляется
            e.strength = 0.5;
            e.seed = 7;
            const QImage f = fillOf(e);
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 120; ++x)
                    QVERIFY(f.constScanLine(y)[x * 4 + 3] <= img.constScanLine(y)[x * 4 + 3]);
        }
        // потёртость стирает и первую обводку — тем же рисунком, без шва; вторая обводка, тень и свечение остаются целыми
        {
            E wear, s1, s2, shadow;
            wear.type = E::Type::Wear;
            wear.wearKind = E::WearKind::Spots;
            wear.strength = 0.6;
            wear.seed = 7;
            s1.type = s2.type = E::Type::Stroke;
            s1.size = 6;
            s2.size = 5;
            s2.second = true;
            shadow.type = E::Type::DropShadow;
            shadow.size = 4;
            shadow.dx = shadow.dy = 5;
            Effects::Style with, without;
            with.effects << wear << s1 << s2 << shadow;
            without.effects << s1 << s2 << shadow;
            auto find = [](const QList<Effects::Piece> &ps, const QString &what) {
                for (const Effects::Piece &p : ps)
                    if (p.what == what)
                        return p;
                return Effects::Piece();
            };
            const QList<Effects::Piece> worn = Effects::render(img, QPoint(0, 0), with), whole = Effects::render(img, QPoint(0, 0), without);
            auto mass = [](const QImage &i) {
                double sum = 0;
                for (int y = 0; y < i.height(); ++y)
                    for (int x = 0; x < i.width(); ++x)
                        sum += i.constScanLine(y)[x * 4 + 3] / 255.0;
                return sum;
            };
            const double strokeLeft = mass(find(worn, "stroke").image) / mass(find(whole, "stroke").image);
            const double fillLeft = mass(find(worn, "fill").image) / mass(find(whole, "fill").image);
            qInfo().noquote() << QString("потёртость с обводкой: краски осталось — буквы %1, обводка %2").arg(fillLeft, 0, 'f', 2).arg(strokeLeft, 0, 'f', 2);
            QVERIFY(strokeLeft < 0.95 && strokeLeft > 0.2);
            QVERIFY(std::abs(strokeLeft - fillLeft) < 0.25); // стёрто примерно поровну
            QVERIFY(find(worn, "stroke2").image == find(whole, "stroke2").image);
            QVERIFY(find(worn, "shadow").image == find(whole, "shadow").image);
            // рисунок на буквах тот же, что и без обводки: обводка его не сдвигает
            Effects::Style alone;
            alone.effects << wear;
            QVERIFY(find(Effects::render(img, QPoint(0, 0), alone), "fill").image == find(worn, "fill").image);
        }
    }

    // Картинка «эффекты, шаг 4» для показа (только у разработчика)
    void reliefDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilySFX.ttf";
        using E = Effects::Effect;
        auto stroke = [](double size, QColor c) {
            E e;
            e.type = E::Type::Stroke;
            e.size = size;
            e.color = c;
            return e;
        };
        E bevel;
        bevel.type = E::Type::Bevel;
        bevel.size = 7;
        bevel.depth = 1.5;
        bevel.soften = 1.5;
        bevel.color = Qt::white;
        bevel.blend = Blend::Mode::Screen;
        bevel.opacity = 0.8;
        bevel.color2 = Qt::black;
        bevel.blend2 = Blend::Mode::Multiply;
        bevel.opacity2 = 0.6;
        E volume;
        volume.type = E::Type::Volume;
        volume.depth = 10;
        volume.angle = 135;
        volume.color = QColor("#7a1400");
        auto wear = [](E::WearKind kind, double strength) {
            E e;
            e.type = E::Type::Wear;
            e.wearKind = kind;
            e.strength = strength;
            e.seed = 3;
            return e;
        };
        struct Case { QString fill; QList<E> fx; };
        const QList<Case> cases{{"#ffb21f", {bevel, stroke(3, QColor("#2a0a00"))}},
                                {"#ff5a1f", {stroke(3, QColor("#2a0a00")), volume}},
                                {"#ffd21f", {bevel, stroke(3, QColor("#2a0a00")), volume}},
                                {"#e8e2d0", {wear(E::WearKind::Spots, 0.45)}},
                                {"#e8e2d0", {wear(E::WearKind::Grain, 0.45)}},
                                {"#e8e2d0", {wear(E::WearKind::Scratches, 0.6)}},
                                {"#ffd21f", {wear(E::WearKind::Spots, 0.45), stroke(4, QColor("#2a0a00"))}},
                                {"#ffd21f", {wear(E::WearKind::Grain, 0.4), stroke(4, QColor("#2a0a00"))}}};
        for (int n = 0; n < cases.size(); ++n) {
            QImage back(400, 190, QImage::Format_RGBA8888);
            for (int y = 0; y < back.height(); ++y)
                for (int x = 0; x < back.width(); ++x)
                    back.setPixelColor(x, y, n >= 3 ? (((x + y) / 16) % 2 ? QColor(70, 52, 44) : QColor(84, 62, 52)) : (((x + y) / 16) % 2 ? QColor(96, 142, 190) : QColor(120, 164, 208)));
            const auto lay = Typeset::layoutFrame("БА-БАХ!", font, QPointF(200, 95), QSizeF(330, 120));
            QVERIFY(lay);
            Typeset::Style ts;
            ts.fill = cases[n].fill;
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, ts);
            Effects::Style st;
            st.effects = cases[n].fx;
            Compositor::flatten({raster("bg", back), Effects::expand(raster("t", r.layer, QPoint(r.left, r.top)), st)}, back.size()).save(QString("%1/re_%2.png").arg(outDir).arg(n));
        }
    }

    // ---- Сглаживание букв: Резкий, Чёткий, Жирный, Плавный ----
    void textSmoothing() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Regular.ttf");
        const auto lay = Typeset::layoutFrame("Проверка Абвгд", font, QPointF(300, 100), QSizeF(520, 120));
        QVERIFY(lay);
        struct Stat { double ink = 0; qint64 soft = 0; QImage img; };
        auto draw = [&](Smoothing sm) {
            Typeset::Style st;
            st.smoothing = sm;
            Stat r;
            r.img = Typeset::renderBubble(*lay, font, st).layer;
            for (int y = 0; y < r.img.height(); ++y)
                for (int x = 0; x < r.img.width(); ++x) {
                    const int a = r.img.constScanLine(y)[x * 4 + 3];
                    r.ink += a / 255.0;
                    r.soft += a > 0 && a < 255;
                }
            return r;
        };
        const Stat sharp = draw(Smoothing::Sharp), crisp = draw(Smoothing::Crisp), strong = draw(Smoothing::Strong), smooth = draw(Smoothing::Smooth);
        qInfo().noquote() << QString("сглаживание, краска / полутонов: Резкий %1 / %2, Чёткий %3 / %4, Жирный %5 / %6, Плавный %7 / %8")
                                 .arg(sharp.ink, 0, 'f', 0).arg(sharp.soft).arg(crisp.ink, 0, 'f', 0).arg(crisp.soft).arg(strong.ink, 0, 'f', 0).arg(strong.soft)
                                 .arg(smooth.ink, 0, 'f', 0).arg(smooth.soft);
        // по умолчанию — «Резкий»: то же, что рисовалось до появления режимов
        QVERIFY(Typeset::renderBubble(*lay, font, Typeset::Style()).layer == sharp.img);
        // «Жирный» плотнее всех без подгонки; «Плавный» и «Чёткий» — легче его на несколько процентов (в Photoshop — на 4–6%)
        QVERIFY(strong.ink > smooth.ink * 1.03 && strong.ink < smooth.ink * 1.12);
        QVERIFY(strong.ink > crisp.ink * 1.03 && strong.ink < crisp.ink * 1.12);
        QVERIFY(std::abs(crisp.ink - smooth.ink) < smooth.ink * 0.02);
        // у «Чёткого» край смягчён сильнее, чем у «Плавного»: полутонов больше
        QVERIFY(crisp.soft > smooth.soft);
        // все четыре — разные картинки, а буквы стоят на тех же местах (рамка краски отличается не больше чем на точку)
        QVERIFY(sharp.img != strong.img && strong.img != smooth.img && smooth.img != crisp.img);
        auto box = [](const QImage &i) {
            int x0 = 1 << 30, x1 = -1, y0 = 1 << 30, y1 = -1;
            for (int y = 0; y < i.height(); ++y)
                for (int x = 0; x < i.width(); ++x)
                    if (i.constScanLine(y)[x * 4 + 3] >= 128) {
                        x0 = qMin(x0, x);
                        x1 = qMax(x1, x);
                        y0 = qMin(y0, y);
                        y1 = qMax(y1, y);
                    }
            return QRect(QPoint(x0, y0), QPoint(x1, y1));
        };
        const QRect a = box(sharp.img), b = box(strong.img), c = box(smooth.img);
        QVERIFY2(std::abs(a.left() - b.left()) <= 1 && std::abs(a.top() - b.top()) <= 1 && std::abs(a.right() - b.right()) <= 2 && std::abs(a.bottom() - b.bottom()) <= 1,
                 qPrintable(QString("%1,%2 %3×%4 против %5,%6 %7×%8").arg(a.left()).arg(a.top()).arg(a.width()).arg(a.height()).arg(b.left()).arg(b.top()).arg(b.width()).arg(b.height())));
        QVERIFY(std::abs(b.left() - c.left()) <= 1 && std::abs(b.top() - c.top()) <= 1 && std::abs(b.bottom() - c.bottom()) <= 1);
    }

    // Картинка «сглаживание: Photoshop и Transbik 2» для показа (только у разработчика; образцы из Photoshop лежат отдельно)
    void smoothingDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/comic.ttf";
        const QList<std::pair<QString, Smoothing>> modes{{"rezkiy", Smoothing::Sharp}, {"chetkiy", Smoothing::Crisp}, {"zhirniy", Smoothing::Strong}, {"plavniy", Smoothing::Smooth}};
        for (const auto &m : modes) {
            QImage page(800, 140, QImage::Format_RGBA8888);
            page.fill(Qt::white);
            // размер шрифта 48 — как в образце; строка начинается в 60 точках от левого края, базовая линия на 110 − 50
            const auto face = fontAt(font, 48);
            QVERIFY(face);
            drawText(page, QPointF(60, 60), QString::fromUtf8("Проверка Абвгд"), *face, Qt::black, "ls", 0, 0, 0, m.second);
            const auto small = fontAt(font, 20);
            drawText(page, QPointF(60, 115), QString::fromUtf8("Мелкий текст для проверки, 123!"), *small, Qt::black, "ls", 0, 0, 0, m.second);
            page.save(outDir + "/sm_" + m.first + ".png");
        }
    }

    // ---- Эффекты как свойство слоя: сборка страницы, хранение в проекте, обтравка, память готовых эффектов ----
    void effectsOnLayer() {
        using E = Effects::Effect;
        const QSize page(160, 120);
        QImage back(page, QImage::Format_RGBA8888);
        for (int y = 0; y < page.height(); ++y)
            for (int x = 0; x < page.width(); ++x)
                back.setPixelColor(x, y, QColor(40 + x, 200 - y, (x * 3 + y * 5) % 256));
        // форма: кольцо с полупрозрачным краем, не по центру слоя
        QImage shapeImg(70, 60, QImage::Format_RGBA8888);
        shapeImg.fill(Qt::transparent);
        {
            QPainter p(&shapeImg);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(230, 60, 40), 11));
            p.drawEllipse(QPointF(33.5, 30), 20, 18);
        }
        QImage tile(5, 3, QImage::Format_RGBA8888);
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 5; ++x)
                tile.setPixelColor(x, y, QColor(x * 50, y * 100, 255 - x * 40, 200 + x * 10));
        // все эффекты сразу, у каждого все настройки не такие, как по умолчанию
        Effects::Style all;
        all.fillOpacity = 0.85;
        int k = 0;
        for (E::Type type : {E::Type::Wear, E::Type::Bevel, E::Type::Satin, E::Type::InnerGlow, E::Type::InnerShadow, E::Type::PatternOverlay,
                             E::Type::GradientOverlay, E::Type::ColorOverlay, E::Type::Stroke, E::Type::Stroke, E::Type::DropShadow,
                             E::Type::OuterGlow, E::Type::Volume}) {
            ++k;
            E e;
            e.type = type;
            e.on = k != 3;
            e.color = QColor(10 * k, 255 - 12 * k, 5 * k, 255 - k);
            e.opacity = 0.3 + 0.04 * k;
            e.blend = Mode(1 + k % 20);
            e.size = 1.5 + 0.5 * k;
            e.spread = 0.05 * k;
            e.dx = k - 4.5;
            e.dy = 2.25 - k;
            e.position = E::Position(k % 3);
            e.second = k == 10;
            e.miter = k % 2 == 0;
            e.knockout = k % 2 == 1;
            e.gradient.kind = Effects::Gradient::Kind(k % 5);
            e.gradient.stops = {{0.0, QColor(255, 0, 0, 255)}, {0.25 + 0.01 * k, QColor(0, 255, k, 128)}, {1.0, QColor(0, k, 255, 255)}};
            e.gradient.angle = 17.5 * k;
            e.gradient.scale = 0.5 + 0.1 * k;
            e.gradient.reverse = k % 3 == 0;
            e.useGradient = k == 9;
            if (type == E::Type::PatternOverlay)
                e.pattern = tile;
            e.patternScale = 1.0 + 0.5 * (k % 3);
            e.fromCenter = k % 2 == 0;
            e.invert = k % 2 == 1;
            e.angle = 10.0 * k;
            e.altitude = 20.0 + k;
            e.depth = 0.5 + 0.25 * k;
            e.soften = 0.5 * (k % 4);
            e.color2 = QColor(k, 2 * k, 3 * k, 200);
            e.opacity2 = 0.2 + 0.05 * k;
            e.blend2 = Mode(2 + k % 15);
            e.wearKind = E::WearKind(k % 3);
            e.strength = 0.1 + 0.03 * k;
            e.seed = 4000000000u + quint32(k); // больше, чем входит в число со знаком
            all.effects << e;
        }
        Layer fx = raster("fx", shapeImg, QPoint(45, 30));
        fx.name = "Картинка с эффектами";
        fx.opacity = 0.9f;
        fx.blend = Mode::Multiply;
        fx.effects = all;
        const Layer bg = raster("bg", back);

        // 1. Слой с эффектами складывается сборщиком страницы сам — так же, как разложенный вручную
        Layer plain = fx;
        plain.effects = Effects::Style();
        const QImage direct = Compositor::flatten({bg, fx}, page);
        QCOMPARE(direct, Compositor::flatten({bg, Effects::expand(plain, all)}, page));
        QVERIFY(direct != Compositor::flatten({bg, plain}, page));
        QVERIFY(Effects::anyEffects({bg, fx}) && !Effects::anyEffects({bg, plain}));
        // и внутри группы
        Layer g;
        g.kind = Layer::Kind::Group;
        g.id = "g";
        g.children = {fx};
        QCOMPARE(Compositor::flatten({bg, g}, page), direct);

        // 2. Проект: всё сохраняется и читается без потерь
        QTemporaryDir dir;
        PageDoc::Doc doc;
        doc.size = page;
        doc.layers = {bg, g};
        QSet<QByteArray> used;
        {
            Project p;
            QVERIFY(p.open(dir.path()));
            QVERIFY(PageDoc::save(p, "page-1", doc, &used));
            QCOMPARE(used.size(), 3); // фон, картинка слоя и плитка узора
            QCOMPARE(PageDoc::usedBlobs(p, "page-1"), used);
        }
        {
            Project p;
            QVERIFY(p.open(dir.path()));
            PageDoc::Doc got;
            QString err;
            QVERIFY2(PageDoc::load(p, "page-1", got, &err), qPrintable(err));
            const Effects::Style &st = got.layers[1].children[0].effects;
            QCOMPARE(st.effects.size(), all.effects.size());
            QCOMPARE(st.fillOpacity, all.fillOpacity);
            for (int i = 0; i < all.effects.size(); ++i) {
                // всё, кроме плитки, сверяется отпечатком настроек; плитка — точка в точку
                Effects::Style a, b;
                a.effects << all.effects[i];
                b.effects << st.effects[i];
                QCOMPARE(b.effects[0].pattern, a.effects[0].pattern);
                a.effects[0].pattern = b.effects[0].pattern = QImage();
                QVERIFY2(Effects::fingerprint(a) == Effects::fingerprint(b), qPrintable(QString("эффект %1 прочитан не так, как записан").arg(i)));
            }
            QCOMPARE(st.effects[8].seed, 4000000009u);
            QCOMPARE(Compositor::flatten(got.layers, page), direct); // и страница после чтения — точка в точку
            // слой без эффектов остаётся без них
            QVERIFY(got.layers[0].effects.isEmpty() && got.layers[0].effects.effects.isEmpty());
            // эффект, которого эта версия программы не знает, пропускается, остальные читаются
            QByteArray json = p.doc("page-1");
            QVERIFY(json.contains("\"type\":\"glow\""));
            json.replace("\"type\":\"glow\"", "\"type\":\"из будущего\"");
            QVERIFY(p.setDoc("page-1", json));
            QVERIFY2(PageDoc::load(p, "page-1", got, &err), qPrintable(err));
            QCOMPARE(got.layers[1].children[0].effects.effects.size(), all.effects.size() - 1);
            // пропала плитка узора — об этом сказано, а не молча потеряно
            json.replace("\"pattern\":\"", "\"pattern\":\"00");
            QVERIFY(p.setDoc("page-1", json));
            QVERIFY(!PageDoc::load(p, "page-1", got, &err));
            QVERIFY(err.contains("узор"));
        }

        // 3. Обтравка: картинка «по слою» ложится на сами буквы — не на обводку и не мимо
        {
            QImage sq(40, 40, QImage::Format_RGBA8888);
            sq.fill(QColor(200, 0, 0));
            Layer base = raster("sq", sq, QPoint(60, 40));
            E stroke;
            stroke.type = E::Type::Stroke;
            stroke.size = 6;
            stroke.color = QColor(0, 0, 200);
            E shadow;
            shadow.type = E::Type::DropShadow;
            shadow.dx = 20;
            shadow.dy = 0;
            shadow.size = 0;
            shadow.color = Qt::black;
            base.effects.effects << stroke << shadow;
            Layer tex = raster("tex", solid(160, 120, QColor(0, 220, 0)));
            tex.clip = true;
            Layer white = raster("w", solid(160, 120, Qt::white));
            const QImage img = Compositor::flatten({white, base, tex}, page);
            NEAR(at(img, 80, 60), 0, 220, 0, 255);   // на квадрате — картинка
            NEAR(at(img, 57, 60), 0, 0, 200, 255);   // обводка осталась синей
            NEAR(at(img, 115, 60), 0, 0, 0, 255);    // тень осталась чёрной
            NEAR(at(img, 20, 20), 255, 255, 255, 255); // мимо — ничего
            // обводка внутри ложится поверх картинки
            base.effects.effects[0].position = E::Position::Inside;
            const QImage in = Compositor::flatten({white, base, tex}, page);
            NEAR(at(in, 62, 60), 0, 0, 200, 255);
            NEAR(at(in, 80, 60), 0, 220, 0, 255);
            // сам слой с эффектами под обтравкой: виден только там, где есть нижний слой
            Layer under = raster("under", solid(30, 120, QColor(250, 250, 0)), QPoint(50, 0));
            base.clip = true;
            const QImage cl = Compositor::flatten({white, under, base}, page);
            NEAR(at(cl, 62, 60), 0, 0, 200, 255);    // обводка (она сейчас внутри) на нижнем слое
            NEAR(at(cl, 55, 60), 250, 250, 0, 255);  // рядом — сам нижний слой
            NEAR(at(cl, 70, 60), 200, 0, 0, 255);    // квадрат на нижнем слое
            NEAR(at(cl, 90, 60), 255, 255, 255, 255); // дальше нижнего слоя нет — нет и квадрата
        }

        // 4. Память готовых эффектов: пока слой и настройки те же, заново не считается
        {
            Effects::Cache cache;
            cache.nextRound();
            const std::vector<Layer> a = Effects::expandAll({bg, fx}, &cache);
            QCOMPARE(cache.computed(), 1);
            cache.nextRound();
            Layer moved = fx;
            moved.pos += QPoint(7, -3);
            moved.opacity = 0.5f;
            const std::vector<Layer> b = Effects::expandAll({bg, moved}, &cache);
            QCOMPARE(cache.computed(), 1); // сдвиг и прозрачность слоя эффектов не меняют
            QCOMPARE(a[1].children.size(), b[1].children.size());
            for (size_t i = 0; i < a[1].children.size(); ++i) {
                QCOMPARE(a[1].children[i].image.cacheKey(), b[1].children[i].image.cacheKey()); // те же картинки
                QCOMPARE(b[1].children[i].pos, a[1].children[i].pos + QPoint(7, -3));
            }
            QCOMPARE(Compositor::flatten(b, page), Compositor::flatten({bg, moved}, page));
            Layer changed = fx;
            QCOMPARE(cache.fieldsComputed(), 1);
            for (int step = 1; step <= 12; ++step) { // «тянем ползунок» толщины обводки
                cache.nextRound();
                changed.effects.effects[8].size = fx.effects.effects[8].size + step * 0.5;
                const std::vector<Layer> live = Effects::expandAll({bg, changed}, &cache);
                QCOMPARE(Compositor::flatten(live, page), Compositor::flatten(Effects::expandAll({bg, changed}), page)); // с памятью и без — одно и то же
            }
            QCOMPARE(cache.computed(), 13);
            QVERIFY2(cache.fieldsComputed() <= 2, qPrintable(QString::number(cache.fieldsComputed()))); // расстояния до края заново не считались (разве что запас вырос)
            cache = Effects::Cache();
            cache.nextRound();
            Effects::expandAll({bg, fx}, &cache);
            changed = fx;
            changed.effects.effects[8].size += 1;
            Effects::expandAll({bg, changed}, &cache);
            QCOMPARE(cache.computed(), 2);
            changed = fx;
            changed.mask = QImage(20, 20, QImage::Format_Grayscale8);
            changed.mask.fill(128);
            changed.maskPos = QPoint(60, 40);
            const std::vector<Layer> m1 = Effects::expandAll({bg, changed}, &cache);
            QCOMPARE(cache.computed(), 3);
            changed.maskPos = QPoint(61, 40); // маску сдвинули относительно слоя — край другой
            Effects::expandAll({bg, changed}, &cache);
            QCOMPARE(cache.computed(), 4);
            changed.pos += QPoint(5, 5);       // слой и маску сдвинули вместе — край тот же
            changed.maskPos += QPoint(5, 5);
            Effects::expandAll({bg, changed}, &cache);
            QCOMPARE(cache.computed(), 4);
            QCOMPARE(Compositor::flatten(m1, page), Compositor::flatten({bg, [&] { Layer l = fx; l.mask = changed.mask; l.maskPos = QPoint(60, 40); return l; }()}, page));
            // забывается то, что давно не нужно
            for (int i = 0; i < 40; ++i)
                cache.nextRound();
            QCOMPARE(cache.size(), 0);
        }
    }

    // ---- Скорость эффектов: надпись обычного размера, три набора — от простого к тяжёлому ----
    void effectsSpeed() {
        using E = Effects::Effect;
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        const auto lay = Typeset::layoutFrame("БА-БАХ!", font, QPointF(200, 95), QSizeF(310, 110));
        QVERIFY(lay);
        const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
        auto make = [](E::Type type, double size) {
            E e;
            e.type = type;
            e.size = size;
            return e;
        };
        E s1 = make(E::Type::Stroke, 6), s2 = make(E::Type::Stroke, 5), sh = make(E::Type::DropShadow, 8), gl = make(E::Type::OuterGlow, 12),
          is = make(E::Type::InnerShadow, 5), bv = make(E::Type::Bevel, 5), gr = make(E::Type::GradientOverlay, 0), sm = s1, sm2 = s2;
        s2.second = sm2.second = true;
        sm.miter = sm2.miter = true;
        sh.dx = 5;
        sh.dy = 6;
        sh.spread = 0.2;
        gl.spread = 0.1;
        is.dx = is.dy = 2;
        gr.gradient.stops = {{0.0, QColor(255, 230, 60)}, {1.0, QColor(240, 90, 20)}};
        struct Case { const char *name; QList<E> effects; bool operator==(const Case &o) const { return name == o.name; } };
        const QList<Case> cases{{"одна обводка", {s1}}, {"две обводки и тень", {s1, s2, sh}}, {"две острые обводки и тень", {sm, sm2, sh}},
                                {"тяжёлый набор (7 эффектов)", {gr, is, bv, s1, s2, sh, gl}}};
        for (const Case &c : cases) {
            Effects::Style st;
            st.effects = c.effects;
            QList<Effects::Piece> pieces;
            QElapsedTimer timer;
            qint64 best = std::numeric_limits<qint64>::max();
            for (int i = 0; i < 5; ++i) {
                timer.start();
                pieces = Effects::render(r.layer, QPoint(0, 0), st);
                best = std::min(best, timer.nsecsElapsed());
            }
            // отпечаток — по готовой картинке на пёстром фоне: он не зависит от того, как эффекты нарезаны на куски
            QCryptographicHash h(QCryptographicHash::Sha1);
            {
                const QSize page(r.layer.width() + 80, r.layer.height() + 80);
                QImage back(page, QImage::Format_RGBA8888);
                for (int y = 0; y < page.height(); ++y)
                    for (int x = 0; x < page.width(); ++x)
                        back.setPixelColor(x, y, QColor((x * 5) % 256, (y * 7) % 256, (x + y) % 256));
                Layer text = raster("t", r.layer, QPoint(40, 40));
                const QImage flat = Compositor::flatten({raster("bg", back), Effects::expand(text, st)}, page);
                for (int y = 0; y < flat.height(); ++y)
                    h.addData(QByteArrayView(reinterpret_cast<const char *>(flat.constScanLine(y)), flat.width() * 4));
                if (qEnvironmentVariableIsSet("TB_FX_DUMP"))
                    flat.save(QString("%1/fx_%2.png").arg(qEnvironmentVariable("TB_FX_DUMP")).arg(cases.indexOf(c)));
            }
            qInfo().noquote() << QString("%1: %2 мс (слой %3×%4), отпечаток %5").arg(QString::fromUtf8(c.name)).arg(best / 1e6, 0, 'f', 1)
                                     .arg(r.layer.width()).arg(r.layer.height()).arg(QString::fromLatin1(h.result().toHex().left(12)));
            QVERIFY(!pieces.isEmpty());
            // «Тянем ползунок»: меняется размер первого эффекта с размером, остальное то же; расстояния до края уже посчитаны
            Effects::Cache cache;
            Layer layer = raster("t", r.layer);
            layer.effects = st;
            cache.nextRound();
            Effects::expandAll({layer}, &cache);
            int which = 0;
            while (which < st.effects.size() - 1 && st.effects[which].size <= 0)
                ++which;
            qint64 worst = 0, sum = 0;
            const int steps = 20;
            for (int i = 1; i <= steps; ++i) {
                layer.effects.effects[which].size = st.effects[which].size + 0.1 * i;
                cache.nextRound();
                timer.start();
                Effects::expandAll({layer}, &cache);
                const qint64 ns = timer.nsecsElapsed();
                worst = std::max(worst, ns);
                sum += ns;
            }
            QCOMPARE(cache.computed(), steps + 1);
            qInfo().noquote() << QString("    при правке ползунком: в среднем %1 мс, самое долгое %2 мс").arg(sum / 1e6 / steps, 0, 'f', 1).arg(worst / 1e6, 0, 'f', 1);
        }
    }

    // ---- Эффекты на больших слоях: плитки, обрезка по видимой части; результат не зависит от места формы в слое ----
    void effectsTilesAndCrop() {
        using E = Effects::Effect;
        // форма с острыми и круглыми частями, дыркой и полупрозрачным краем
        auto shapeOn = [](QSize size, QPoint at) {
            QImage img(size, QImage::Format_RGBA8888);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(at);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(240, 180, 30));
            p.drawEllipse(QPointF(70, 60), 55.3, 41.7);
            p.setBrush(QColor(40, 120, 220));
            p.drawPolygon(QPolygonF({QPointF(110, 20), QPointF(236.5, 48), QPointF(150, 131.2), QPointF(120.4, 70)}));
            p.setCompositionMode(QPainter::CompositionMode_Clear);
            p.drawEllipse(QPointF(70, 60), 18, 14);
            return img;
        };
        auto make = [](E::Type type, double size) {
            E e;
            e.type = type;
            e.size = size;
            return e;
        };
        E s1 = make(E::Type::Stroke, 9), s2 = make(E::Type::Stroke, 7), sh = make(E::Type::DropShadow, 10), gl = make(E::Type::OuterGlow, 14),
          is = make(E::Type::InnerShadow, 6), ig = make(E::Type::InnerGlow, 9), bv = make(E::Type::Bevel, 12), vol = make(E::Type::Volume, 0), wr = make(E::Type::Wear, 0);
        s1.position = E::Position::Center;
        s1.color = QColor(30, 0, 60);
        s2.second = true;
        s2.color = Qt::white;
        sh.dx = 7;
        sh.dy = 9;
        sh.spread = 0.4;
        gl.spread = 0.3;
        gl.color = QColor(255, 250, 150);
        is.spread = 0.5;
        ig.spread = 0.6;
        ig.color = QColor(200, 255, 255);
        vol.depth = 6;
        E inner = make(E::Type::Stroke, 14);
        inner.position = E::Position::Inside;
        const QList<QList<E>> sets{{bv, is, ig, s1, s2, sh, gl}, {inner, vol, sh}, {wr, s1, s2}};
        const QSize page(420, 300);
        QImage back(page, QImage::Format_RGBA8888);
        for (int y = 0; y < page.height(); ++y)
            for (int x = 0; x < page.width(); ++x)
                back.setPixelColor(x, y, QColor((x * 3) % 256, (y * 5) % 256, (x + 2 * y) % 256));
        const Layer bg = raster("bg", back);
        auto pageOf = [&](const QImage &img, QPoint pos, const QList<E> &set, Effects::Cache *cache = nullptr) {
            Layer l = raster("shape", img, pos);
            l.effects.effects = set;
            return Compositor::flatten(cache ? Effects::expandAll({bg, l}, cache) : std::vector<Layer>{bg, l}, page);
        };
        for (int n = 0; n < sets.size(); ++n) {
            const QList<E> &set = sets[n];
            // тесная картинка формы; та же форма посреди большого пустого слоя; сдвинутая на некратное число точек
            const QImage ref = pageOf(shapeOn(QSize(240, 135), QPoint(0, 0)), QPoint(90, 80), set);
            // (у потёртости рисунок привязан к слою, а не к форме: при другом месте формы в слое он и должен быть другим)
            if (n != 2) {
                QCOMPARE(pageOf(shapeOn(QSize(700, 500), QPoint(203, 157)), QPoint(90 - 203, 80 - 157), set), ref);
                QCOMPARE(pageOf(shapeOn(QSize(301, 199), QPoint(31, 22)), QPoint(90 - 31, 80 - 22), set), ref);
            } else {
                // потёртость: та же форма на том же месте слоя, но слой больше (пустые поля справа и снизу) — то же самое
                QCOMPARE(pageOf(shapeOn(QSize(700, 500), QPoint(0, 0)), QPoint(90, 80), set), ref);
            }
            // с памятью готового (запас вокруг другой) — то же
            Effects::Cache cache;
            cache.nextRound();
            QCOMPARE(pageOf(shapeOn(QSize(240, 135), QPoint(0, 0)), QPoint(90, 80), set, &cache), ref);
            // плитками любого размера — то же, что одним куском
            for (int tile : {16, 37, 64, 128}) {
                Effects::setFieldTileForTests(tile);
                const QImage tiled = pageOf(shapeOn(QSize(240, 135), QPoint(0, 0)), QPoint(90, 80), set);
                Effects::Cache c2;
                c2.nextRound();
                const QImage tiledCached = pageOf(shapeOn(QSize(240, 135), QPoint(0, 0)), QPoint(90, 80), set, &c2);
                Effects::setFieldTileForTests(0);
                QVERIFY2(tiled == ref, qPrintable(QString("набор %1, плитка %2: не то же, что одним куском").arg(n).arg(tile)));
                QVERIFY2(tiledCached == ref, qPrintable(QString("набор %1, плитка %2, с памятью: не то же").arg(n).arg(tile)));
            }
        }
        // пустой слой с эффектами — ничего не рисует и не падает
        {
            QImage empty(50, 40, QImage::Format_RGBA8888);
            empty.fill(Qt::transparent);
            QCOMPARE(pageOf(empty, QPoint(10, 10), sets[0]), back);
        }
        // Скорость на больших слоях (1600×2400): слой кистей с парой мазков и сплошная картинка во весь слой
        {
            const QSize big(1600, 2400);
            QImage paint(big, QImage::Format_RGBA8888);
            paint.fill(Qt::transparent);
            {
                QPainter p(&paint);
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(QPen(QColor(220, 30, 30), 14, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(700, 1100), QPointF(980, 1190));
                p.drawLine(QPointF(720, 1260), QPointF(940, 1040));
            }
            QImage solidPic(big, QImage::Format_RGBA8888);
            solidPic.fill(QColor(90, 160, 90));
            Effects::Style st;
            st.effects << s2 << sh;
            st.effects.prepend(make(E::Type::Stroke, 9));
            QElapsedTimer timer;
            timer.start();
            const QList<Effects::Piece> few = Effects::render(paint, QPoint(0, 0), st);
            const double fewMs = timer.nsecsElapsed() / 1e6;
            qint64 fewPx = 0;
            for (const Effects::Piece &p : few)
                fewPx = std::max(fewPx, qint64(p.image.width()) * p.image.height());
            timer.start();
            const QList<Effects::Piece> full = Effects::render(solidPic, QPoint(0, 0), st);
            const double fullMs = timer.nsecsElapsed() / 1e6;
            qInfo().noquote() << QString("слой 1600×2400, две обводки и тень: пара мазков — %1 мс (куски до %2 тыс. точек); сплошная картинка — %3 мс")
                                     .arg(fewMs, 0, 'f', 1).arg(fewPx / 1000).arg(fullMs, 0, 'f', 0);
            QVERIFY(fewPx < 400 * 400);  // куски — по мазкам, а не со всю страницу
            {
                // правка ползунком на сплошной картинке: расстояния до края уже есть
                Effects::Cache cache;
                Layer l = raster("pic", solidPic);
                l.effects = st;
                cache.nextRound();
                Effects::expandAll({l}, &cache);
                double sum = 0;
                for (int i = 1; i <= 5; ++i) {
                    l.effects.effects[0].size = 9 + 0.2 * i;
                    cache.nextRound();
                    timer.start();
                    Effects::expandAll({l}, &cache);
                    sum += timer.nsecsElapsed() / 1e6;
                }
                QCOMPARE(cache.fieldsComputed(), 1);
                qInfo().noquote() << QString("    сплошная картинка 1600×2400 при правке ползунком: в среднем %1 мс").arg(sum / 5, 0, 'f', 0);
            }
            QCOMPARE(full.size(), 4);
            // у сплошной картинки обводка — ровная рамка: проверяем толщину и угол
            for (const Effects::Piece &p : full)
                if (p.what == "stroke") {
                    const QPoint o = -p.pos; // угол картинки в куске
                    QCOMPARE(int(p.image.constScanLine(o.y() + 1200)[(o.x() - 5) * 4 + 3]), 255);
                    QCOMPARE(int(p.image.constScanLine(o.y() + 1200)[(o.x() - 10) * 4 + 3]), 0);
                    QCOMPARE(int(p.image.constScanLine(o.y() + 1200)[(o.x() + 3) * 4 + 3]), 0);
                    QCOMPARE(int(p.image.constScanLine(o.y() + 2399 + 5)[(o.x() + 800) * 4 + 3]), 255);
                }
        }
    }

    // ---- Фильтры: размытие по Гауссу, шум, резкость, применение к выделенному ----
    void filters() {
        auto alphaOf = [](const QImage &i, int x, int y) { return int(i.constScanLine(y)[x * 4 + 3]); };
        // --- размытие ---
        // ровная непрозрачная картинка с повтором краёв не меняется вовсе
        const QImage flat = solid(40, 30, QColor(90, 160, 30));
        for (double r : {0.3, 1.0, 2.4, 2.6, 7.5, 40.0}) {
            const Filters::Result b = Filters::gaussianBlur(flat, r, Filters::Edge::Repeat);
            QCOMPARE(b.image, flat);
            QCOMPARE(b.offset, QPoint(0, 0));
        }
        // одна белая точка расплывается колоколом нужной ширины; краски столько же, сколько было
        for (double r : {0.5, 1.0, 2.0, 3.0, 6.0}) { // шире — хвосты колокола тоньше одного уровня из 255, мерить нечем
            QImage dot(201, 201, QImage::Format_RGBA8888);
            dot.fill(Qt::transparent);
            {
                // точка «пожирнее» (9×9), чтобы после размытия хватало точности 8 бит
                QPainter p(&dot);
                p.fillRect(96, 96, 9, 9, Qt::white);
            }
            for (bool exact : {true, false}) {
                const Filters::Result b = exact ? Filters::gaussianBlurExact(dot, r) : Filters::gaussianBlur(dot, r);
                double sum = 0, m2 = 0;
                const double cx = 100 - b.offset.x(), cy = 100 - b.offset.y();
                for (int y = 0; y < b.image.height(); ++y)
                    for (int x = 0; x < b.image.width(); ++x) {
                        const double a = alphaOf(b.image, x, y) / 255.0;
                        sum += a;
                        m2 += a * ((x - cx) * (x - cx) + (y - cy) * (y - cy));
                    }
                // разброс по обеим осям: размытие (2·r²) плюс собственный разброс квадрата 9×9 (2·(81−1)/12)
                const double want = 2 * r * r + 2 * 80.0 / 12.0;
                QVERIFY2(std::abs(sum - 81.0) < 81.0 * 0.02, qPrintable(QString("радиус %1: краски %2 вместо 81").arg(r).arg(sum)));
                QVERIFY2(std::abs(m2 / sum - want) < want * 0.04 + 0.05, qPrintable(QString("радиус %1 (%2): разброс %3, нужен %4").arg(r).arg(exact ? "точно" : "быстро").arg(m2 / sum).arg(want)));
                QVERIFY(b.offset.x() < 0 && b.image.width() == 201 - 2 * b.offset.x()); // картинка выросла наружу
            }
        }
        // быстрый способ против честного счёта — на пёстрой картинке с прозрачностью
        {
            QImage pic(160, 120, QImage::Format_RGBA8888);
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 160; ++x)
                    pic.setPixelColor(x, y, QColor((x * 37 + y * 11) % 256, (x * 5 + y * 53) % 256, ((x / 8 + y / 8) % 2) * 255, (x > 40 && x < 120 && y > 30 && y < 90) ? 255 : (x * 3) % 256));
            QStringList report;
            int worstAll = 0, worstSoft = 0;
            QImage opaque = pic;
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 160; ++x)
                    opaque.scanLine(y)[x * 4 + 3] = 255;
            for (double r : {30.0, 34.0, 60.0, 140.0})
                for (Filters::Edge edge : {Filters::Edge::Transparent, Filters::Edge::Repeat}) {
                    // с повтором края — непрозрачная картинка (сравнение точка в точку); с прозрачным краем — с прозрачностью
                    const QImage &in = edge == Filters::Edge::Repeat ? opaque : pic;
                    const QImage fast = Filters::gaussianBlur(in, r, edge).image, exact = Filters::gaussianBlurExact(in, r, edge).image;
                    QCOMPARE(fast.size(), exact.size());
                    int worst = 0;
                    for (int y = 0; y < fast.height(); ++y)
                        for (int x = 0; x < fast.width(); ++x) {
                            // у почти прозрачных точек цвет в 8 битах неточен сам по себе — сравниваем цвет, умноженный на прозрачность
                            const uchar *a = fast.constScanLine(y) + x * 4, *b = exact.constScanLine(y) + x * 4;
                            worst = std::max(worst, std::abs(int(a[3]) - int(b[3])));
                            for (int c = 0; c < 3; ++c)
                                worst = std::max(worst, int(std::lround(std::abs(a[c] * a[3] - b[c] * b[3]) / 255.0)));
                        }
                    report << QString("%1%2: %3").arg(r).arg(edge == Filters::Edge::Repeat ? " с повтором края" : "").arg(worst);
                    // с прозрачностью цвет в 8 битах хранится неточно сам по себе, поэтому там допуск на единицу шире
                    (edge == Filters::Edge::Repeat ? worstAll : worstSoft) = std::max(edge == Filters::Edge::Repeat ? worstAll : worstSoft, worst);
                }
            qInfo().noquote() << "быстрое размытие против честного, отличие из 255 — " + report.join("; ");
            QVERIFY2(worstAll <= 1, qPrintable(QString::number(worstAll)));
            QVERIFY2(worstSoft <= 2, qPrintable(QString::number(worstSoft)));
        }
        // красное рядом с прозрачным остаётся красным (без тёмной каймы)
        {
            QImage half(60, 20, QImage::Format_RGBA8888);
            half.fill(Qt::transparent);
            {
                QPainter p(&half);
                p.fillRect(0, 0, 30, 20, QColor(255, 0, 0));
            }
            const Filters::Result b = Filters::gaussianBlur(half, 4.0);
            const QColor edge = b.image.pixelColor(30 - b.offset.x() + 3, 10 - b.offset.y());
            QVERIFY(edge.alpha() > 20 && edge.alpha() < 235);
            QVERIFY2(edge.red() >= 253 && edge.green() <= 2, qPrintable(QString("%1 %2 %3").arg(edge.red()).arg(edge.green()).arg(edge.blue())));
        }
        // --- шум ---
        {
            const QImage gray = solid(200, 200, QColor(128, 128, 128));
            Filters::Noise n;
            n.amount = 10;
            QCOMPARE(Filters::addNoise(gray, n), Filters::addNoise(gray, n)); // тот же номер — тот же рисунок
            Filters::Noise other = n;
            other.seed = 2;
            QVERIFY(Filters::addNoise(gray, n) != Filters::addNoise(gray, other));
            auto stats = [](const QImage &img, int channel, double &mean, double &dev) {
                double s = 0, s2 = 0;
                const double count = double(img.width()) * img.height();
                for (int y = 0; y < img.height(); ++y)
                    for (int x = 0; x < img.width(); ++x) {
                        const double v = img.constScanLine(y)[x * 4 + channel];
                        s += v;
                        s2 += v * v;
                    }
                mean = s / count;
                dev = std::sqrt(s2 / count - mean * mean);
            };
            for (bool gauss : {false, true}) {
                n.gaussian = gauss;
                const QImage out = Filters::addNoise(gray, n);
                for (int c = 0; c < 3; ++c) {
                    double mean, dev;
                    stats(out, c, mean, dev);
                    QVERIFY2(std::abs(mean - 128) < 0.4, qPrintable(QString::number(mean)));           // в среднем картинка не светлеет и не темнеет
                    const double expected = gauss ? 25.4 : 26.1 / std::sqrt(3.0); // как в Photoshop, см. filtersLikePhotoshop
                    QVERIFY2(std::abs(dev - expected) < 0.6, qPrintable(QString::number(dev))); // разброс — по «количеству»
                }
                QVERIFY(out.pixelColor(5, 5).red() != out.pixelColor(5, 5).green() || out.pixelColor(9, 7).red() != out.pixelColor(9, 7).blue()); // каналы шумят по-своему
                if (!gauss) { // равномерный шум не уходит дальше «количества»
                    int lo = 255, hi = 0;
                    for (int y = 0; y < 200; ++y)
                        for (int x = 0; x < 200; ++x) {
                            lo = std::min(lo, out.pixelColor(x, y).red());
                            hi = std::max(hi, out.pixelColor(x, y).red());
                        }
                    QVERIFY(lo >= 102 && hi <= 154 && lo <= 104 && hi >= 152);
                }
            }
            n.monochrome = true;
            const QImage mono = Filters::addNoise(gray, n);
            for (int y = 0; y < 200; y += 7)
                for (int x = 0; x < 200; x += 5)
                    QVERIFY(mono.pixelColor(x, y).red() == mono.pixelColor(x, y).green() && mono.pixelColor(x, y).green() == mono.pixelColor(x, y).blue());
            // прозрачность не меняется, совсем прозрачное не трогается
            QImage part(20, 20, QImage::Format_RGBA8888);
            part.fill(QColor(50, 60, 70, 0));
            part.setPixelColor(3, 3, QColor(100, 100, 100, 77));
            const QImage np = Filters::addNoise(part, n);
            QCOMPARE(np.pixelColor(3, 3).alpha(), 77);
            QCOMPARE(np.pixel(10, 10), part.pixel(10, 10));
            n.amount = 0;
            QCOMPARE(Filters::addNoise(gray, n), gray);
        }
        // --- резкость ---
        {
            QCOMPARE(Filters::smartSharpen(flat, {}), flat); // ровное остаётся ровным
            QImage step(60, 20, QImage::Format_RGBA8888);
            step.fill(QColor(100, 100, 100));
            {
                QPainter p(&step);
                p.fillRect(30, 0, 30, 20, QColor(160, 160, 160));
            }
            Filters::Sharpen sh;
            sh.amount = 100;
            sh.radius = 2;
            sh.reduceNoise = 0;
            const QImage out = Filters::smartSharpen(step, sh);
            QCOMPARE(out.size(), step.size());
            QVERIFY(out.pixelColor(29, 10).red() < 100 - 10 && out.pixelColor(30, 10).red() > 160 + 10); // у края тёмное темнее, светлое светлее
            QCOMPARE(out.pixelColor(5, 10).red(), 100);  // вдали от края — без изменений
            QCOMPARE(out.pixelColor(55, 10).red(), 160);
            QCOMPARE(out.pixelColor(0, 10).red(), 100);  // у края картинки каймы нет
            QVERIFY(std::abs((100 - out.pixelColor(29, 10).red()) - (out.pixelColor(30, 10).red() - 160)) <= 1); // по обе стороны края одинаково
            // узкий ореол (как у нас по умолчанию) уже классического: в трёх точках от края след слабее
            QCOMPARE(sh.mode, Filters::Sharpen::Mode::Narrow);
            Filters::Sharpen wide = sh;
            wide.mode = Filters::Sharpen::Mode::Classic;
            const QImage classic = Filters::smartSharpen(step, wide);
            QVERIFY(out.pixelColor(33, 10).red() - 160 < classic.pixelColor(33, 10).red() - 160);
            QVERIFY(100 - out.pixelColor(26, 10).red() < 100 - classic.pixelColor(26, 10).red());
            QCOMPARE(Filters::Sharpen().reduceNoise, 0.0); // по умолчанию шум не уменьшается, как в Photoshop
            sh.amount = 300;
            QVERIFY(Filters::smartSharpen(step, sh).pixelColor(30, 10).red() > out.pixelColor(30, 10).red()); // сильнее эффект — сильнее край
            sh.amount = 0;
            QCOMPARE(Filters::smartSharpen(step, sh), step);
            // «уменьшить шум»: мелкая рябь не усиливается, настоящий край — усиливается
            QImage ripple = step;
            for (int y = 0; y < 20; ++y)
                for (int x = 0; x < 25; ++x)
                    ripple.setPixelColor(x, y, QColor(100 + ((x + y) % 2) * 2, 100 + ((x + y) % 2) * 2, 100 + ((x + y) % 2) * 2));
            sh.amount = 200;
            sh.reduceNoise = 0;
            const QImage loud = Filters::smartSharpen(ripple, sh);
            sh.reduceNoise = 100;
            const QImage calm = Filters::smartSharpen(ripple, sh);
            QVERIFY(std::abs(loud.pixelColor(10, 10).red() - loud.pixelColor(11, 10).red()) > 3);
            QVERIFY(std::abs(calm.pixelColor(10, 10).red() - calm.pixelColor(11, 10).red()) <= 2);
            QVERIFY(calm.pixelColor(30, 10).red() > 160 + 10);
        }
        // --- только выделенное ---
        {
            const QImage a = solid(20, 10, QColor(10, 20, 30)), b = solid(20, 10, QColor(210, 220, 230));
            QImage sel(6, 4, QImage::Format_Grayscale8);
            sel.fill(255);
            sel.scanLine(0)[0] = 128;
            const QImage out = Filters::inSelection(a, b, sel, QPoint(5, 3));
            QCOMPARE(out.pixelColor(4, 3), QColor(10, 20, 30));
            QCOMPARE(out.pixelColor(6, 4), QColor(210, 220, 230));
            QCOMPARE(out.pixelColor(11, 4), QColor(10, 20, 30));
            NEAR(out.pixelColor(5, 3), 110, 120, 130, 255);
        }
        // --- скорость: страница 1200×1800 ---
        {
            QImage big(1200, 1800, QImage::Format_RGBA8888);
            for (int y = 0; y < 1800; ++y) {
                uchar *row = big.scanLine(y);
                for (int x = 0; x < 1200; ++x) {
                    row[x * 4] = uchar(x * 7 + y);
                    row[x * 4 + 1] = uchar(y * 5);
                    row[x * 4 + 2] = uchar(x + y * 3);
                    row[x * 4 + 3] = 255;
                }
            }
            QElapsedTimer timer;
            QStringList times;
            for (double r : {1.0, 5.0, 29.0, 50.0}) {
                timer.start();
                Filters::gaussianBlur(big, r, Filters::Edge::Repeat);
                times << QString("размытие %1 — %2 мс").arg(r).arg(timer.elapsed());
            }
            timer.start();
            Filters::addNoise(big, {});
            times << QString("шум — %1 мс").arg(timer.elapsed());
            timer.start();
            Filters::smartSharpen(big, {});
            times << QString("резкость — %1 мс").arg(timer.elapsed());
            qInfo().noquote() << "фильтры на странице 1200×1800: " + times.join(", ");
        }
    }

    // ---- Трансформация: масштаб, поворот, наклон, четыре угла, сетка ----
    void transforms() {
        using Transform::Params;
        auto alphaSum = [](const QImage &i) {
            double s = 0;
            for (int y = 0; y < i.height(); ++y)
                for (int x = 0; x < i.width(); ++x)
                    s += i.constScanLine(y)[x * 4 + 3];
            return s / 255.0;
        };
        // наибольшее отличие двух картинок одного размера (цвет умножен на прозрачность) и среднее
        auto differ = [](const QImage &a, const QImage &b, double *mean = nullptr) {
            int worst = 0;
            double sum = 0;
            for (int y = 0; y < a.height(); ++y) {
                const uchar *p = a.constScanLine(y), *q = b.constScanLine(y);
                for (int x = 0; x < a.width(); ++x, p += 4, q += 4) {
                    worst = std::max(worst, std::abs(int(p[3]) - int(q[3])));
                    for (int c = 0; c < 3; ++c) {
                        const int d = std::abs(int(std::lround(p[c] * p[3] / 255.0)) - int(std::lround(q[c] * q[3] / 255.0)));
                        worst = std::max(worst, d);
                        sum += d;
                    }
                }
            }
            if (mean)
                *mean = sum / (3.0 * a.width() * a.height());
            return worst;
        };
        // пёстрая картинка с прозрачными местами
        QImage pic(120, 80, QImage::Format_RGBA8888);
        for (int y = 0; y < 80; ++y)
            for (int x = 0; x < 120; ++x)
                pic.setPixelColor(x, y, QColor((x * 7 + y * 3) % 256, (x * 2 + y * 9) % 256, (x * 5 + y) % 256, (x / 10 + y / 10) % 5 == 0 ? 90 : 255));
        const QPointF mid(60, 40);
        QStringList quality;

        // --- ничего не менять ---
        {
            Params p;
            QVERIFY(p.isIdentity());
            const Transform::Result r = Transform::apply(pic, p);
            QCOMPARE(r.image, pic);
            QCOMPARE(r.offset, QPoint(0, 0));
            // матрица «как было», но не пустая (сдвиг на целое число точек): картинка та же, меняется только место
            p.matrix = Transform::affine(1, 1, 0, 0, 0, mid, QPointF(17, -5));
            const Transform::Result moved = Transform::apply(pic, p);
            QCOMPARE(moved.offset, QPoint(17, -5));
            QCOMPARE(moved.image, pic);
        }
        // --- повороты на четверть оборота и отражения — точка в точку ---
        {
            Params p;
            p.matrix = Transform::affine(1, 1, 90, 0, 0, mid);
            const Transform::Result r = Transform::apply(pic, p);
            QCOMPARE(r.image.size(), QSize(80, 120));
            QCOMPARE(r.offset, QPoint(20, -20));
            // против часовой стрелки: правый верхний угол картинки становится левым верхним
            QCOMPARE(differ(r.image, pic.transformed(QTransform().rotate(-90))), 0);
            p.matrix = Transform::affine(1, 1, 180, 0, 0, mid);
            QCOMPARE(differ(Transform::apply(pic, p).image, pic.flipped(Qt::Horizontal | Qt::Vertical)), 0);
            p.matrix = Transform::affine(-1, 1, 0, 0, 0, mid);
            const Transform::Result flip = Transform::apply(pic, p);
            QCOMPARE(flip.offset, QPoint(0, 0));
            QCOMPARE(differ(flip.image, pic.flipped(Qt::Horizontal)), 0);
            p.matrix = Transform::affine(1, -1, 0, 0, 0, mid);
            QCOMPARE(differ(Transform::apply(pic, p).image, pic.flipped(Qt::Vertical)), 0);
        }
        // --- масштаб ---
        {
            const QImage red = solid(40, 30, QColor(200, 30, 60));
            Params p;
            p.matrix = Transform::affine(2, 3, 0, 0, 0, QPointF(0, 0));
            const Transform::Result big = Transform::apply(red, p);
            QCOMPARE(big.image.size(), QSize(80, 90));
            QCOMPARE(big.image, solid(80, 90, QColor(200, 30, 60))); // ровное остаётся ровным, край резкий
            // увеличение в целое число раз вокруг середины: размер и место
            p.matrix = Transform::affine(2, 2, 0, 0, 0, QPointF(20, 15));
            const Transform::Result centered = Transform::apply(red, p);
            QCOMPARE(centered.offset, QPoint(-20, -15));
            QCOMPARE(centered.image.size(), QSize(80, 60));
            // дробный масштаб: края сглажены, площадь сохраняется
            p.matrix = Transform::affine(1.5, 1.5, 0, 0, 0, QPointF(0.3, 0.7));
            const Transform::Result frac = Transform::apply(red, p);
            QVERIFY(std::abs(alphaSum(frac.image) - 40 * 30 * 2.25) < 40 * 30 * 2.25 * 0.002);
            QCOMPARE(frac.image.pixelColor(30, 20), QColor(200, 30, 60));
            // уменьшение мелкой шахматной клетки в 4 раза: ровный серый, без ряби
            QImage check(256, 256, QImage::Format_RGBA8888);
            for (int y = 0; y < 256; ++y)
                for (int x = 0; x < 256; ++x)
                    check.setPixelColor(x, y, (x + y) % 2 ? QColor(255, 255, 255) : QColor(0, 0, 0));
            for (double k : {0.25, 0.2, 0.37, 0.5}) {
                p.matrix = Transform::affine(k, k, 0, 0, 0, QPointF(0, 0));
                const QImage smallImg = Transform::apply(check, p).image;
                int lo = 255, hi = 0;
                for (int y = 2; y < smallImg.height() - 2; ++y)
                    for (int x = 2; x < smallImg.width() - 2; ++x) {
                        lo = std::min(lo, smallImg.pixelColor(x, y).red());
                        hi = std::max(hi, smallImg.pixelColor(x, y).red());
                    }
                quality << QString("уменьшение клетки в %1: от %2 до %3").arg(k).arg(lo).arg(hi);
                QVERIFY2(lo >= 127 - kTransformMoire && hi <= 128 + kTransformMoire, qPrintable(quality.last()));
            }
            // небольшое уменьшение полосок в одну точку: полоски уже не различить, должно выйти серое без крупных волн
            QImage stripes(256, 64, QImage::Format_RGBA8888);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 256; ++x)
                    stripes.setPixelColor(x, y, x % 2 ? QColor(255, 255, 255) : QColor(0, 0, 0));
            for (double k : {0.55, 0.7, 0.85, 0.95}) {
                p.matrix = Transform::affine(k, 1, 0, 0, 0, QPointF(0, 0));
                const QImage img = Transform::apply(stripes, p).image;
                // крупная волна (муар): среднее по окну в 6 точек не должно гулять
                double lo = 255, hi = 0;
                for (int x = 4; x + 6 < img.width() - 4; ++x) {
                    double sum = 0;
                    for (int i = 0; i < 6; ++i)
                        sum += img.pixelColor(x + i, 30).red();
                    lo = std::min(lo, sum / 6);
                    hi = std::max(hi, sum / 6);
                }
                quality << QString("полоски × %1: волна от %2 до %3").arg(k).arg(lo, 0, 'f', 0).arg(hi, 0, 'f', 0);
                QVERIFY2(hi - lo <= kTransformWave, qPrintable(quality.last()));
            }
            // и с поворотом
            p.matrix = Transform::affine(0.3, 0.3, 23, 0, 0, QPointF(128, 128));
            const QImage turned = Transform::apply(check, p).image;
            const QColor c = turned.pixelColor(turned.width() / 2, turned.height() / 2);
            quality << QString("с поворотом: %1").arg(c.red());
            QVERIFY2(std::abs(c.red() - 127) <= kTransformMoire + 2, qPrintable(QString::number(c.red())));
        }
        // --- поворот на произвольный угол ---
        {
            QImage square(100, 100, QImage::Format_RGBA8888);
            square.fill(QColor(30, 200, 90));
            Params p;
            p.matrix = Transform::affine(1, 1, 30, 0, 0, QPointF(50, 50));
            const Transform::Result r = Transform::apply(square, p);
            QVERIFY(std::abs(alphaSum(r.image) - 10000) < 10000 * 0.002); // площадь не меняется
            // цвет нигде не темнеет к краю: у любой видимой точки он тот же
            int partial = 0;
            for (int y = 0; y < r.image.height(); ++y)
                for (int x = 0; x < r.image.width(); ++x) {
                    const QColor c = r.image.pixelColor(x, y);
                    if (c.alpha() == 0)
                        continue;
                    partial += c.alpha() < 255;
                    if (c.alpha() > 8)
                        QVERIFY2(std::abs(c.red() - 30) <= 3 && std::abs(c.green() - 200) <= 3 && std::abs(c.blue() - 90) <= 3, qPrintable(QString("%1,%2").arg(x).arg(y)));
                }
            QVERIFY(partial > 150 && partial < 1200); // край сглажен, но не размыт
            // туда и обратно: середина почти не меняется (мера потери качества)
            Params back;
            back.matrix = Transform::affine(1, 1, -30, 0, 0, QPointF(60, 40) - QPointF(Transform::apply(pic, p).offset));
            p.matrix = Transform::affine(1, 1, 30, 0, 0, QPointF(60, 40));
            const Transform::Result there = Transform::apply(pic, p);
            const Transform::Result again = Transform::apply(there.image, back);
            const QPoint shift = -(there.offset + again.offset);
            QImage smooth(120, 80, QImage::Format_RGBA8888); // гладкая картинка: на ней потери должны быть малы
            for (int y = 0; y < 80; ++y)
                for (int x = 0; x < 120; ++x)
                    smooth.setPixelColor(x, y, QColor(60 + x, 40 + y * 2, 200 - x));
            const Transform::Result s1 = Transform::apply(smooth, p);
            back.matrix = Transform::affine(1, 1, -30, 0, 0, QPointF(60, 40) - QPointF(s1.offset));
            const Transform::Result s2 = Transform::apply(s1.image, back);
            const QPoint sh = -(s1.offset + s2.offset);
            int worst = 0;
            for (int y = 10; y < 70; ++y)
                for (int x = 10; x < 110; ++x)
                    worst = std::max(worst, std::abs(s2.image.pixelColor(x + sh.x(), y + sh.y()).red() - smooth.pixelColor(x, y).red()));
            quality << QString("поворот на 30° туда и обратно: %1").arg(worst);
            QVERIFY2(worst <= 2, qPrintable(QString("туда и обратно: %1").arg(worst)));
            Q_UNUSED(again);
            Q_UNUSED(shift);
        }
        // --- наклон ---
        {
            const QImage blue = solid(60, 40, QColor(20, 60, 220));
            Params p;
            p.matrix = Transform::affine(1, 1, 0, -45, 0, QPointF(0, 40)); // низ на месте, верх уходит вправо на высоту (знак — как в Photoshop)
            const Transform::Result r = Transform::apply(blue, p);
            // наклон сжимает картинку вдоль одной диагонали, поэтому край сглаживается чуть шире и может выйти на точку наружу
            QVERIFY(r.image.width() >= 100 && r.image.width() <= 102 && r.image.height() >= 40 && r.image.height() <= 42);
            QVERIFY(r.offset.x() >= -1 && r.offset.x() <= 0 && r.offset.y() >= -1 && r.offset.y() <= 0);
            auto at = [](const Transform::Result &t, int x, int y) { return t.image.pixelColor(x - t.offset.x(), y - t.offset.y()); };
            QVERIFY2(std::abs(alphaSum(r.image) - 2400) < 2400 * 0.003, qPrintable(QString::number(alphaSum(r.image)))); // площадь при наклоне не меняется
            QCOMPARE(at(r, 2, 1).alpha(), 0);        // слева вверху пусто
            QCOMPARE(at(r, 97, 38).alpha(), 0);      // справа внизу пусто
            QCOMPARE(at(r, 70, 5), QColor(20, 60, 220));
            QCOMPARE(at(r, 20, 35), QColor(20, 60, 220));
            p.matrix = Transform::affine(1, 1, 0, 0, 45, QPointF(0, 0)); // левый край на месте, правый уходит вниз на ширину
            const Transform::Result v = Transform::apply(blue, p);
            QVERIFY(v.image.width() >= 60 && v.image.width() <= 62 && v.image.height() >= 100 && v.image.height() <= 102);
            QCOMPARE(at(v, 55, 3).alpha(), 0);
            QCOMPARE(at(v, 55, 70), QColor(20, 60, 220));
            // небольшой наклон (как бывает на деле) картинку не размывает: середина остаётся точка в точку при сдвиге на целое
            p.matrix = Transform::affine(1, 1, 0, 0, 0, QPointF(0, 0), QPointF(3, 2));
            QCOMPARE(Transform::apply(pic, p).image, pic);
        }
        // --- четыре угла: искажение и перспектива ---
        {
            const QSize size(100, 60);
            QTransform m;
            std::array<QPointF, 4> to = {QPointF(10, 5), QPointF(90, 15), QPointF(110, 70), QPointF(-5, 55)};
            QVERIFY(Transform::fromCorners(size, to, m));
            const std::array<QPointF, 4> got = Transform::corners(size, m);
            for (size_t i = 0; i < 4; ++i)
                QVERIFY(std::hypot(got[i].x() - to[i].x(), got[i].y() - to[i].y()) < 1e-6);
            // прямые остаются прямыми: середина стороны лежит на стороне
            const QPointF midTop = m.map(QPointF(50, 0));
            const double cross = (to[1].x() - to[0].x()) * (midTop.y() - to[0].y()) - (to[1].y() - to[0].y()) * (midTop.x() - to[0].x());
            QVERIFY(std::abs(cross) < 1e-6);
            Params p;
            p.matrix = m;
            const QImage img = solid(100, 60, QColor(250, 180, 20));
            const Transform::Result r = Transform::apply(img, p);
            // там, где картинка сжимается, край может выйти на точку наружу
            QVERIFY(r.offset.x() >= -6 && r.offset.x() <= -5 && r.offset.y() >= 4 && r.offset.y() <= 5);
            QVERIFY(r.image.width() >= 115 && r.image.width() <= 117 && r.image.height() >= 65 && r.image.height() <= 67);
            // площадь четырёхугольника
            double area = 0;
            for (size_t i = 0; i < 4; ++i)
                area += to[i].x() * to[(i + 1) % 4].y() - to[(i + 1) % 4].x() * to[i].y();
            area = std::abs(area) / 2;
            QVERIFY2(std::abs(alphaSum(r.image) - area) < area * 0.003, qPrintable(QString("%1 / %2").arg(alphaSum(r.image)).arg(area)));
            QCOMPARE(r.image.pixelColor(50 - r.offset.x(), 35 - r.offset.y()), QColor(250, 180, 20));
            QCOMPARE(r.image.pixelColor(-3 - r.offset.x(), 7 - r.offset.y()).alpha(), 0);
            // нельзя: вогнутый, вывернутый («бабочка»), в линию
            QVERIFY(!Transform::fromCorners(size, {QPointF(0, 0), QPointF(100, 0), QPointF(40, 20), QPointF(0, 60)}, m));
            QVERIFY(!Transform::fromCorners(size, {QPointF(0, 0), QPointF(100, 60), QPointF(100, 0), QPointF(0, 60)}, m));
            QVERIFY(!Transform::fromCorners(size, {QPointF(0, 0), QPointF(50, 0), QPointF(100, 0), QPointF(150, 0)}, m));
            // зеркальный (углы в обратном порядке) — можно
            QVERIFY(Transform::fromCorners(size, {QPointF(100, 0), QPointF(0, 0), QPointF(0, 60), QPointF(100, 60)}, m));
            p.matrix = m;
            QCOMPARE(differ(Transform::apply(pic.copy(0, 0, 100, 60), p).image, pic.copy(0, 0, 100, 60).flipped(Qt::Horizontal)), 0);
            // негодная матрица — пустой результат, а не мусор
            p.matrix = QTransform(1, 0, 0, 0, 0, 0);
            QVERIFY(Transform::apply(img, p).image.isNull());
            QVERIFY(!Transform::isValid(size, QTransform(1, 0, -0.02, 0, 1, 0, 0, 0, 1))); // правый край уходит «за горизонт»
            // сильная перспектива: дальний край сжат в 6 раз — мелкая клетка там не рябит
            QImage check(240, 240, QImage::Format_RGBA8888);
            for (int y = 0; y < 240; ++y)
                for (int x = 0; x < 240; ++x)
                    check.setPixelColor(x, y, (x + y) % 2 ? QColor(255, 255, 255) : QColor(0, 0, 0));
            QVERIFY(Transform::fromCorners(check.size(), {QPointF(100, 0), QPointF(140, 0), QPointF(240, 240), QPointF(0, 240)}, m));
            p.matrix = m;
            const QImage wall = Transform::apply(check, p).image;
            int wallLo = 255, wallHi = 0;
            for (int x = 110; x < 130; ++x) {
                const int v = wall.pixelColor(x, 6).red();
                wallLo = std::min(wallLo, v);
                wallHi = std::max(wallHi, v);
                QVERIFY2(std::abs(v - 127) <= kTransformMoire + 6, qPrintable(QString("перспектива, x=%1: %2").arg(x).arg(v)));
            }
            quality << QString("клетка в перспективе: от %1 до %2").arg(wallLo).arg(wallHi);
        }
        // --- сетка ---
        {
            const QSize size = pic.size();
            Params p;
            p.mesh = Transform::identityMesh(size, 3, 3);
            QVERIFY(!p.isIdentity());
            for (double u : {0.0, 0.13, 0.5, 0.77, 1.0})
                for (double v : {0.0, 0.4, 1.0}) {
                    const QPointF q = Transform::meshPoint(p.mesh, u, v);
                    QVERIFY(std::abs(q.x() - u * 120) < 1e-9 && std::abs(q.y() - v * 80) < 1e-9);
                }
            // нетронутая сетка — картинка без изменений
            const Transform::Result same = Transform::apply(pic, p);
            QCOMPARE(same.offset, QPoint(0, 0));
            QCOMPARE(same.image.size(), size);
            QVERIFY2(differ(same.image, pic) <= 1, qPrintable(QString::number(differ(same.image, pic))));
            // все узлы сдвинуты на целое число точек — тот же сдвиг
            for (QPointF &n : p.mesh.nodes)
                n += QPointF(9, 4);
            const Transform::Result moved = Transform::apply(pic, p);
            QCOMPARE(moved.offset, QPoint(9, 4));
            QVERIFY(differ(moved.image, pic) <= 1);
            // узлы повёрнуты и растянуты матрицей — то же, что сама матрица (сетка тут ровная)
            const QTransform m = Transform::affine(1.3, 0.8, 20, 10, 0, mid);
            Params viaMesh, viaMatrix;
            viaMesh.mesh = Transform::identityMesh(size, 4, 2);
            for (QPointF &n : viaMesh.mesh.nodes)
                n = m.map(n);
            viaMatrix.matrix = m;
            QImage smooth(120, 80, QImage::Format_RGBA8888);
            for (int y = 0; y < 80; ++y)
                for (int x = 0; x < 120; ++x)
                    smooth.setPixelColor(x, y, QColor(60 + x, 40 + y * 2, 200 - x));
            const Transform::Result a = Transform::apply(smooth, viaMesh), b = Transform::apply(smooth, viaMatrix);
            // обе — на общий лист по своим местам (кайма в одну точку у края может появиться у одной и не появиться у другой)
            auto onSheet = [](const Transform::Result &t) {
                QImage sheet(320, 280, QImage::Format_RGBA8888);
                sheet.fill(Qt::transparent);
                QPainter g(&sheet);
                g.setCompositionMode(QPainter::CompositionMode_Source);
                g.drawImage(t.offset + QPoint(100, 100), t.image);
                return sheet;
            };
            QVERIFY(std::abs(a.offset.x() - b.offset.x()) <= 1 && std::abs(a.offset.y() - b.offset.y()) <= 1);
            double mean = 0;
            const int worst = differ(onSheet(a), onSheet(b), &mean);
            quality << QString("сетка против матрицы: %1, в среднем %2").arg(worst).arg(mean, 0, 'f', 3);
            QVERIFY2(worst <= kTransformMeshVsMatrix && mean < 0.3, qPrintable(quality.last()));
            // то же без уменьшения (поворот и увеличение): совпадает почти точка в точку
            {
                const QTransform up = Transform::affine(1.4, 1.2, 33, 0, 0, mid);
                Params meshUp, matrixUp;
                meshUp.mesh = Transform::identityMesh(size, 3, 3);
                for (QPointF &n : meshUp.mesh.nodes)
                    n = up.map(n);
                matrixUp.matrix = up;
                double meanUp = 0;
                const int worstUp = differ(onSheet(Transform::apply(smooth, meshUp)), onSheet(Transform::apply(smooth, matrixUp)), &meanUp);
                quality << QString("сетка против матрицы без уменьшения: %1, в среднем %2").arg(worstUp).arg(meanUp, 0, 'f', 3);
                QVERIFY2(worstUp <= kTransformMeshExact && meanUp < 0.05, qPrintable(quality.last()));
            }
            // сетка, потом матрица: порядок именно такой
            Params both;
            both.mesh = Transform::identityMesh(size, 2, 2);
            both.matrix = m;
            const Transform::Result c = Transform::apply(smooth, both);
            QVERIFY(differ(onSheet(c), onSheet(b), &mean) <= kTransformMeshVsMatrix);
            // один узел в середине утянут: поверхность проходит через него, далёкие места на месте
            Params pull;
            pull.mesh = Transform::identityMesh(size, 4, 4);
            pull.mesh.at(2, 2) += QPointF(12, -9);
            const QPointF through = Transform::meshPoint(pull.mesh, 0.5, 0.5);
            QVERIFY(std::abs(through.x() - 72) < 1e-9 && std::abs(through.y() - 31) < 1e-9);
            const QPointF far = Transform::meshPoint(pull.mesh, 0.05, 0.05);
            QVERIFY(std::hypot(far.x() - 6, far.y() - 4) < 0.2);
            QImage dot(120, 80, QImage::Format_RGBA8888);
            dot.fill(QColor(255, 255, 255));
            {
                QPainter g(&dot);
                g.fillRect(56, 36, 8, 8, QColor(0, 0, 0)); // чёрный квадрат на середине
            }
            const Transform::Result pulled = Transform::apply(dot, pull);
            QCOMPARE(pulled.image.pixelColor(72 - pulled.offset.x(), 31 - pulled.offset.y()), QColor(0, 0, 0)); // квадрат уехал за узлом
            QCOMPARE(pulled.image.pixelColor(60 - pulled.offset.x(), 46 - pulled.offset.y()), QColor(255, 255, 255));
            QCOMPARE(pulled.image.pixelColor(5 - pulled.offset.x(), 5 - pulled.offset.y()), QColor(255, 255, 255));
            // край выгнут наружу: картинка стала больше, площадь выросла
            Params bulge;
            bulge.mesh = Transform::identityMesh(size, 2, 2);
            bulge.mesh.at(1, 0) += QPointF(0, -20);
            const Transform::Result grown = Transform::apply(solid(120, 80, QColor(10, 20, 30)), bulge);
            QVERIFY(grown.offset.y() <= -19 && grown.offset.y() >= -21);
            QVERIFY(alphaSum(grown.image) > 120 * 80 + 600);
            QCOMPARE(grown.image.pixelColor(60, 5), QColor(10, 20, 30));
            QCOMPARE(grown.image.pixelColor(3, 3).alpha(), 0);
            // другая сетка той же формы
            const Transform::Mesh finer = Transform::resampled(pull.mesh, 8, 8);
            QCOMPARE(finer.cols, 8);
            const QPointF q = Transform::meshPoint(finer, 0.5, 0.5);
            QVERIFY(std::hypot(q.x() - 72, q.y() - 31) < 1e-6);
            const QPointF q2 = Transform::meshPoint(finer, 0.3, 0.6), q1 = Transform::meshPoint(pull.mesh, 0.3, 0.6);
            QVERIFY2(std::hypot(q2.x() - q1.x(), q2.y() - q1.y()) < 0.5, qPrintable(QString::number(std::hypot(q2.x() - q1.x(), q2.y() - q1.y()))));
        }
        // --- скорость на странице ---
        {
            const QImage page = comicPage();
            QStringList times;
            QElapsedTimer timer;
            Params p;
            auto run = [&](const QString &name) {
                timer.start();
                const Transform::Result r = Transform::apply(page, p);
                QVERIFY(!r.image.isNull());
                times << QString("%1 — %2 мс").arg(name).arg(timer.elapsed());
            };
            p.matrix = Transform::affine(1, 1, 10, 0, 0, QPointF(600, 900));
            run("поворот 10°");
            p.matrix = Transform::affine(0.5, 0.5, 0, 0, 0, QPointF(0, 0));
            run("уменьшение вдвое");
            p.matrix = Transform::affine(1.5, 1.5, 0, 0, 0, QPointF(0, 0));
            run("увеличение в 1,5");
            QTransform m;
            QVERIFY(Transform::fromCorners(page.size(), {QPointF(150, 100), QPointF(1050, 0), QPointF(1200, 1800), QPointF(0, 1700)}, m));
            p.matrix = m;
            run("перспектива");
            p.matrix = QTransform();
            p.mesh = Transform::identityMesh(page.size(), 4, 4);
            p.mesh.at(2, 2) += QPointF(80, -60);
            p.mesh.at(1, 3) += QPointF(-40, 30);
            run("сетка 4 × 4");
            qInfo().noquote() << "трансформация страницы 1200×1800:" << times.join(", ");
            qInfo().noquote() << "трансформация, качество:" << quality.join("; ");
        }
    }

    // Трансформация против Photoshop 2020: образцы сняты сценарием tools/photoshop_tr_check.jsx (17 декабря 2026).
    // Пробная картинка 160 × 100 стоит на листе 480 × 360 в точке (160, 130), всё делается вокруг её середины.
    void transformsLikePhotoshop() {
        const QString dir = QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_transform/");
        const QImage pic = QImage(dir + "pic.png").convertToFormat(QImage::Format_RGBA8888);
        QVERIFY(!pic.isNull());
        struct Sample { const char *file; double sx, sy, angle, skewX, skewY; double alphaLimit, colourLimit; };
        // angle — как в Photoshop (по часовой); у нас знак обратный. Пределы: среднее отличие прозрачности и цвета из 255.
        // Цвет сверяется по гладким местам и фигурам: клетку и полоски в одну-две точки Photoshop при повороте
        // передаёт иначе (резче), это не повторяется — см. отчёт в плане.
        const Sample samples[] = {
            {"none", 1, 1, 0, 0, 0, 0, 0},           {"rot_90", 1, 1, 90, 0, 0, 0, 0},
            {"rot_5", 1, 1, 5, 0, 0, 0.3, 0.5},      {"rot_17", 1, 1, 17, 0, 0, 0.3, 1.0},
            {"rot_30", 1, 1, 30, 0, 0, 0.6, 1.6},    {"rot_45", 1, 1, 45, 0, 0, 1.4, 2.6},
            {"rot_m17", 1, 1, -17, 0, 0, 0.3, 1.0},  {"scale_150_150", 1.5, 1.5, 0, 0, 0, 0.05, 0.6},
            {"scale_200_200", 2, 2, 0, 0, 0, 0.05, 0.6}, {"scale_130_80", 1.3, 0.8, 0, 0, 0, 0.3, 2.5},
            {"scale_50_50", 0.5, 0.5, 0, 0, 0, 1.2, 4.0}, {"scale_30_30", 0.3, 0.3, 0, 0, 0, 2.2, 5.0},
            {"scale_85_85", 0.85, 0.85, 0, 0, 0, 3.2, 4.0}, {"scale_95_95", 0.95, 0.95, 0, 0, 0, 3.0, 4.0},
            {"skew_20_0", 1, 1, 0, 20, 0, 0.3, 2.0}, {"skew_m15_0", 1, 1, 0, -15, 0, 0.3, 2.0},
            {"skew_0_20", 1, 1, 0, 0, 20, 0.3, 2.0}, {"skew_0_m15", 1, 1, 0, 0, -15, 0.3, 2.0},
            {"mix_120_90_25_10", 1.2, 0.9, 25, 10, 0, 0.5, 2.5},
        };
        QStringList report;
        for (const Sample &sm : samples) {
            const QImage ps = QImage(dir + sm.file + ".png").convertToFormat(QImage::Format_RGBA8888);
            QVERIFY2(!ps.isNull(), sm.file);
            Transform::Params p;
            p.matrix = Transform::affine(sm.sx, sm.sy, -sm.angle, sm.skewX, sm.skewY, QPointF(80, 50));
            const Transform::Result r = Transform::apply(pic, p);
            QImage ours(480, 360, QImage::Format_RGBA8888);
            ours.fill(Qt::transparent);
            {
                QPainter g(&ours);
                g.setCompositionMode(QPainter::CompositionMode_Source);
                g.drawImage(QPoint(160, 130) + r.offset, r.image);
            }
            const QTransform back = (p.matrix * QTransform::fromTranslate(160, 130)).inverted();
            double alpha = 0, colour = 0;
            qint64 seen = 0, calm = 0;
            for (int y = 0; y < 360; ++y) {
                const uchar *a = ps.constScanLine(y), *b = ours.constScanLine(y);
                for (int x = 0; x < 480; ++x, a += 4, b += 4) {
                    if (!a[3] && !b[3])
                        continue;
                    ++seen;
                    alpha += std::abs(int(a[3]) - int(b[3]));
                    const QPointF s = back.map(QPointF(x + 0.5, y + 0.5)); // где эта точка в пробной картинке
                    const bool smooth = s.x() > 3 && s.x() < 77 && s.y() > 3 && s.y() < 47, shapes = s.x() > 3 && s.x() < 157 && s.y() > 53 && s.y() < 97;
                    if (!smooth && !shapes)
                        continue;
                    ++calm;
                    for (int c = 0; c < 3; ++c)
                        colour += std::abs(int(a[c]) - int(b[c])) / 3.0;
                }
            }
            alpha /= double(seen);
            colour /= double(std::max<qint64>(1, calm));
            report << QString("%1: край %2, цвет %3").arg(sm.file).arg(alpha, 0, 'f', 2).arg(colour, 0, 'f', 2);
            QVERIFY2(alpha <= sm.alphaLimit + 1e-9 && colour <= sm.colourLimit + 1e-9, qPrintable(report.last()));
        }
        qInfo().noquote() << "трансформация против Photoshop, среднее отличие из 255 —" << report.join("; ");
    }

    // Толстая обводка: обводки соседних строк сливаются, но между буквами строк — не меньше толщины обводки
    // (решение 17 декабря; раньше обводка считалась дважды и буквы выходили почти вдвое мельче)
    void strokeLinesMerge() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        for (double stroke : {2.0, 4.0, 6.5}) {
            Typeset::BubbleOptions o;
            o.spacing = 1.2;
            o.stroke = stroke;
            const auto lay = Typeset::layoutFrame(QStringLiteral("ЕЩЁ БЫ! НАВАЛИМСЯ НА НЕЁ!"), font, QPointF(200, 100), QSizeF(110, 90), 0, o);
            QVERIFY(lay);
            QVERIFY(lay->layout.lines.size() >= 2);
            const double cap = lay->layout.cap;
            QList<double> tops = lay->tops;
            if (tops.isEmpty())
                for (int i = 0; i < lay->layout.lines.size(); ++i)
                    tops << i * lay->layout.pitch;
            for (int i = 1; i < tops.size(); ++i) {
                const double step = tops[i] - tops[i - 1];
                QVERIFY2(step >= cap * 1.1 + stroke - 1e-6, qPrintable(QString("обводка %1: шаг %2, высота букв %3").arg(stroke).arg(step).arg(cap)));
            }
            // без обводки буквы не больше, чем с ней, и разница — от ширины обводки, а не от шага строк
            Typeset::BubbleOptions none = o;
            none.stroke = 0;
            const auto bare = Typeset::layoutFrame(QStringLiteral("ЕЩЁ БЫ! НАВАЛИМСЯ НА НЕЁ!"), font, QPointF(200, 100), QSizeF(110, 90), 0, none);
            QVERIFY(bare);
            QVERIFY(lay->layout.font->size() <= bare->layout.font->size());
            QVERIFY2(lay->layout.font->size() >= bare->layout.font->size() * (stroke > 5 ? 0.6 : 0.75),
                     qPrintable(QString("обводка %1: %2 против %3 без обводки").arg(stroke).arg(lay->layout.font->size()).arg(bare->layout.font->size())));
        }
    }

    // Буквы столбиком: одна буква — одна строка, пробелы пропадают, между словами промежуток, столбик внутри места
    void verticalColumn() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        for (double stroke : {0.0, 3.0}) {
            Typeset::BubbleOptions o;
            o.spacing = 1.2;
            o.stroke = stroke;
            o.vertical = true;
            const QSizeF frame(40, 260);
            const auto lay = Typeset::layoutFrame(QStringLiteral("АХ! ОХ!"), font, QPointF(100, 200), frame, 0, o);
            QVERIFY(lay);
            QVERIFY(lay->fits);
            QCOMPARE(lay->layout.lines, QStringList({"А", "Х", "!", "О", "Х", "!"}));
            const double cap = lay->layout.cap;
            QCOMPARE(lay->tops.size(), 6);
            for (int i = 1; i < 6; ++i)
                QVERIFY(lay->tops[i] - lay->tops[i - 1] >= cap * 1.2 - 1e-6);
            // между словами промежуток больше, чем внутри слова
            QVERIFY(lay->tops[3] - lay->tops[2] > lay->tops[2] - lay->tops[1] + cap * 0.3);
            // столбик целиком в рамке, буквы крупные: занимают почти всю высоту или ширину рамки
            const double bh = lay->tops.last() + cap;
            QVERIFY(bh + 2 * stroke <= frame.height() + 0.5);
            QVERIFY(std::abs(lay->layout.center->x() - 100) <= 1.0);
            QVERIFY(std::abs(lay->layout.center->y() - 200) <= 1.0);
            double widest = 0;
            for (const QString &ch : lay->layout.lines)
                widest = qMax(widest, double(lay->layout.font->length(ch)));
            QVERIFY(widest + 2 * stroke <= frame.width() + 1.0);
            QVERIFY2(bh + 2 * stroke >= frame.height() * 0.85 || widest + 2 * stroke >= frame.width() * 0.85,
                     qPrintable(QString("обводка %1: столбик %2×%3 в рамке 40×260").arg(stroke).arg(widest).arg(bh)));
            // и рисуется: картинка выше, чем шире
            Typeset::Style st;
            st.fill = "#000000";
            if (stroke > 0) {
                st.stroke = "#ffffff";
                st.strokeW = stroke;
            }
            const auto r = Typeset::renderBubble(*lay, font, st);
            int x0 = r.layer.width(), x1 = -1, y0 = r.layer.height(), y1 = -1;
            for (int y = 0; y < r.layer.height(); ++y)
                for (int x = 0; x < r.layer.width(); ++x)
                    if (qAlpha(r.layer.pixel(x, y)) > 0) {
                        x0 = qMin(x0, x);
                        x1 = qMax(x1, x);
                        y0 = qMin(y0, y);
                        y1 = qMax(y1, y);
                    }
            QVERIFY2(y1 - y0 > (x1 - x0) * 4, qPrintable(QString("краска %1×%2").arg(x1 - x0 + 1).arg(y1 - y0 + 1)));
        }
        // в пузыре (овал): воздух до края, столбик посередине
        Typeset::Mask m;
        m.w = 80;
        m.h = 300;
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x) {
                const double u = (x - 39.5) / 40.0, v = (y - 149.5) / 150.0;
                m.bits[size_t(y) * m.w + x] = u * u + v * v <= 1.0;
            }
        Typeset::BubbleOptions o;
        o.vertical = true;
        o.minAir = 1.0;
        const auto lay = Typeset::layoutBubble(QStringLiteral("ОЙ"), font, m, o);
        QVERIFY(lay);
        QCOMPARE(lay->layout.lines.size(), 2);
        QVERIFY(std::abs(lay->layout.center->x() - 39.5) <= 1.5);
        QVERIFY(lay->air >= lay->letter * 0.99);
    }

    // Обводка под мелкие буквы: буквы мельче оригинала — обводка тоньше в той же доле (не толще), рисуется той же толщиной
    void strokeThinsWithSize() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        const QString text = QStringLiteral("ЕЩЁ БЫ! НАВАЛИМСЯ НА НЕЁ!");
        Typeset::BubbleOptions fixed;
        fixed.spacing = 1.2;
        fixed.stroke = 6;
        const auto thick = Typeset::layoutFrame(text, font, QPointF(200, 100), QSizeF(110, 90), 0, fixed);
        QVERIFY(thick);
        QCOMPARE(thick->strokeW, -1.0); // ручная обводка не меняется
        Typeset::BubbleOptions thin = fixed;
        thin.strokeForSize = 40; // оригинал был крупный
        const auto lay = Typeset::layoutFrame(text, font, QPointF(200, 100), QSizeF(110, 90), 0, thin);
        QVERIFY(lay);
        const int size = lay->layout.font->size();
        QVERIFY(lay->strokeW >= 1 && lay->strokeW < 6);
        QVERIFY2(lay->strokeW <= std::round(6.0 * size / 40.0) + 1e-9, qPrintable(QString("размер %1, обводка %2").arg(size).arg(lay->strokeW)));
        QVERIFY(size > thick->layout.font->size());
        // строки разложены под эту обводку: шаг не меньше правила слияния обводок
        for (int i = 1; i < lay->tops.size(); ++i)
            QVERIFY(lay->tops[i] - lay->tops[i - 1] >= lay->layout.cap * 1.1 + lay->strokeW - 1e-6);
        Typeset::Style st;
        st.fill = "#000000";
        st.stroke = "#ffffff";
        st.strokeW = 6;
        QCOMPARE(Typeset::renderBubble(*lay, font, st).strokeW, int(lay->strokeW));
        // буквы не мельче оригинала — обводка как задана
        Typeset::BubbleOptions small = fixed;
        small.strokeForSize = 5;
        const auto same = Typeset::layoutFrame(text, font, QPointF(200, 100), QSizeF(110, 90), 0, small);
        QVERIFY(same);
        QCOMPARE(same->strokeW, -1.0);
        QCOMPARE(same->layout.font->size(), thick->layout.font->size());
    }

    // Быстрый путь расстояния до края для рамки «всё свободно» даёт те же числа, что общий расчёт
    void edgeDistanceFullRect() {
        auto check = [](int w, int h) {
            Typeset::Mask m;
            m.w = w;
            m.h = h;
            m.bits.assign(size_t(w) * h, 1);
            const auto fast = Typeset::edgeDistance(m), exact = Typeset::detail::edgeDistanceExact(m);
            if (fast.size() != exact.size())
                return false;
            for (size_t i = 0; i < fast.size(); ++i)
                if (fast[i] != exact[i])
                    return false;
            return true;
        };
        for (int w = 1; w <= 70; ++w)
            for (int h = 1; h <= 70; ++h)
                QVERIFY2(check(w, h), qPrintable(QString("%1×%2").arg(w).arg(h)));
        quint32 seed = 12345;
        auto next = [&](int lo, int hi) { seed = seed * 1664525u + 1013904223u; return lo + int((seed >> 8) % quint32(hi - lo + 1)); };
        for (int i = 0; i < 300; ++i) {
            const int w = next(1, 700), h = next(1, 700);
            QVERIFY2(check(w, h), qPrintable(QString("%1×%2").arg(w).arg(h)));
        }
        QVERIFY(check(1, 2000) && check(2000, 1) && check(1200, 1800));
        // не всё свободно — общий расчёт
        Typeset::Mask m;
        m.w = 30;
        m.h = 20;
        m.bits.assign(600, 1);
        m.bits[205] = 0;
        QVERIFY(Typeset::edgeDistance(m) == Typeset::detail::edgeDistanceExact(m));
    }

    // Маски строк с запомненными буквами — точка в точку как при загрузке каждой буквы заново
    void fontMaskCached() {
        QStringList files;
        for (const QFileInfo &fi : QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts")).entryInfoList({"*.ttf", "*.otf"}, QDir::Files))
            files << fi.absoluteFilePath();
        const QString more = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (!more.isEmpty())
            for (const QFileInfo &fi : QDir(more).entryInfoList({"*.ttf", "*.otf"}, QDir::Files))
                files << fi.absoluteFilePath();
        QVERIFY(!files.isEmpty());
        const QStringList texts{"ЕЩЁ БЫ! НАВАЛИМСЯ НА НЕЁ!", "Hello, World ~ fjy", "Й", "ДЩЦ рдуфб", "AV Ta Wo Ty", "!", "Ё-моё…", "123 4567"};
        const QStringList anchors{"ls", "ms", "rs", "la", "mm", "rd"};
        int checked = 0;
        for (const QString &file : files)
            for (int size : {7, 13, 24, 41}) {
                const auto font = fontAt(file, size);
                QVERIFY(font);
                for (int t = 0; t < texts.size(); ++t)
                    for (double stroke : {0.0, 1.0, 2.5, 5.7}) {
                        // одни и те же буквы дважды: второй раз — из запомненного
                        for (int pass = 0; pass < 2; ++pass) {
                            const QString &anchor = anchors[(t + pass) % anchors.size()];
                            const double sx = pass ? 0.4 : 0.0, sy = pass ? 0.7 : 0.0;
                            const auto a = font->mask(texts[t], stroke, anchor, sx, sy), b = font->maskExact(texts[t], stroke, anchor, sx, sy);
                            QVERIFY2(a.image == b.image && a.offsetX == b.offsetX && a.offsetY == b.offsetY,
                                     qPrintable(QString("%1 %2 «%3» обводка %4").arg(QFileInfo(file).fileName()).arg(size).arg(texts[t]).arg(stroke)));
                            ++checked;
                        }
                    }
            }
        qInfo().noquote() << QString("сверено масок: %1, шрифтов: %2").arg(checked).arg(files.size());
    }

    // Переход цвета в буквах: сверху вниз в каждой строке или слева направо по блоку; обводка и свои цвета слов не меняются
    void lineGradientFill() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        Typeset::BubbleOptions o;
        o.spacing = 1.3;
        const auto lay = Typeset::layoutFrame(QStringLiteral("ННН ННН ННН"), font, QPointF(150, 150), QSizeF(120, 140), 0, o);
        QVERIFY(lay);
        QVERIFY(lay->layout.lines.size() >= 2);
        Typeset::Style st;
        st.fill = "#00ff00";
        st.lineGradient = QStringList{"#ff0000", "#808080", "#0000ff"};
        const auto r = Typeset::renderBubble(*lay, font, st);
        // в каждой строке: верх букв — красный, низ — синий (берём точки, где буква закрашена целиком)
        const double cap = lay->layout.cap, bh = lay->tops.last() + cap;
        for (int i = 0; i < lay->tops.size(); ++i) {
            const double top = 150 - bh / 2.0 + lay->tops[i] - r.top;
            auto rowColor = [&](double frac) {
                const int y = int(top + cap * frac);
                long sr = 0, sb = 0, sg = 0, n = 0;
                for (int x = 0; x < r.layer.width(); ++x) {
                    const QColor c = QColor::fromRgba(r.layer.pixel(x, y));
                    if (c.alpha() == 255) {
                        sr += c.red();
                        sg += c.green();
                        sb += c.blue();
                        ++n;
                    }
                }
                return n ? QColor(int(sr / n), int(sg / n), int(sb / n)) : QColor();
            };
            const QColor up = rowColor(0.08), down = rowColor(0.92), mid = rowColor(0.5);
            QVERIFY2(up.isValid() && down.isValid(), qPrintable(QString("строка %1").arg(i)));
            QVERIFY2(up.red() > 200 && up.blue() < 60, qPrintable(QString("строка %1, верх %2").arg(i).arg(up.name())));
            QVERIFY2(down.blue() > 200 && down.red() < 60, qPrintable(QString("строка %1, низ %2").arg(i).arg(down.name())));
            QVERIFY(std::abs(mid.red() - 128) < 30 && std::abs(mid.blue() - 128) < 30 && mid.green() < 160);
        }
        // слева направо по блоку
        st.lineGradientAcross = true;
        st.lineGradient = QStringList{"#ff0000", "#0000ff"};
        const auto h = Typeset::renderBubble(*lay, font, st);
        int left = -1, right = -1;
        const int y = int(150 - bh / 2.0 + lay->tops[0] + cap / 2 - h.top);
        for (int x = 0; x < h.layer.width(); ++x)
            if (qAlpha(h.layer.pixel(x, y)) == 255) {
                if (left < 0)
                    left = x;
                right = x;
            }
        QVERIFY(left >= 0 && right > left + 20);
        QVERIFY(QColor::fromRgba(h.layer.pixel(left, y)).red() > 180);
        QVERIFY(QColor::fromRgba(h.layer.pixel(right, y)).blue() > 180);
        // обводка своего цвета, а буквы без перехода — как раньше
        st.lineGradient.clear();
        st.stroke = "#ffffff";
        st.strokeW = 3;
        const auto plain = Typeset::renderBubble(*lay, font, st);
        st.lineGradient = QStringList{"#000000", "#000000"};
        st.fill = "#000000";
        const auto plainBlack = Typeset::renderBubble(*lay, font, st);
        st.lineGradient.clear();
        const auto black = Typeset::renderBubble(*lay, font, st);
        // переход из одинаковых цветов даёт ту же картинку, что обычная заливка (до 1 из 255 на краях букв)
        QCOMPARE(plainBlack.layer.size(), black.layer.size());
        int worst = 0;
        for (int yy = 0; yy < black.layer.height(); ++yy)
            for (int xx = 0; xx < black.layer.width(); ++xx) {
                const QRgb a = plainBlack.layer.pixel(xx, yy), b = black.layer.pixel(xx, yy);
                worst = qMax(worst, qMax(qMax(std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b))),
                                         qMax(std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b)))));
            }
        QVERIFY2(worst <= 1, qPrintable(QString("отличие %1").arg(worst)));
        Q_UNUSED(plain);
        // своё слово — своего цвета
        const auto lw = Typeset::layoutFrame(Typeset::encodeStyled("ННН ННН", {0, 0, 0, 0, 0, 0, 0}, {-1, -1, -1, -1, 0, 0, 0}), font, QPointF(150, 150), QSizeF(200, 60), 0, o);
        QVERIFY(lw);
        Typeset::Style ws;
        ws.wordColors = QStringList{"#00ff00"};
        ws.lineGradient = QStringList{"#ff0000", "#0000ff"};
        const auto wr = Typeset::renderBubble(*lw, font, ws);
        bool green = false;
        for (int yy = 0; yy < wr.layer.height(); ++yy)
            for (int xx = 0; xx < wr.layer.width(); ++xx) {
                const QColor c = QColor::fromRgba(wr.layer.pixel(xx, yy));
                green = green || (c.alpha() == 255 && c.green() == 255 && c.red() == 0);
            }
        QVERIFY(green);
    }

    // ---- Целая глава: старый Transbik и Transbik 2 на одних и тех же данных (только у разработчика) ----
    // Данные готовит tools/chapter_old.py: старая программа вставляет перевод в главу Дмитрия, записывает готовые
    // страницы, время и для каждой фразы — то, что знала о месте оригинала (рамка, форма пузыря, цвета).
    // Здесь Transbik 2 по тем же данным раскладывает и рисует фразы новым способом и собирает страницы.
    // Страницы на экран не выводятся: сравниваются числа, для показа режутся только кусочки с текстом.
    void chapterLikeOldTransbik() {
        const QString dir = qEnvironmentVariable("TRANSBIK_CHAPTER"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (dir.isEmpty() || fonts.isEmpty())
            QSKIP("нет главы для сверки (TRANSBIK_CHAPTER, TRANSBIK_TEST_FONTS)");
        QFile jf(dir + "/chapter.json");
        QVERIFY(jf.open(QIODevice::ReadOnly));
        const QJsonObject root = QJsonDocument::fromJson(jf.readAll()).object();
        const QJsonArray pages = root["pages"].toArray(), calls = root["calls"].toArray();
        const std::vector<Typeset::Mask> masks = readMasks(dir + "/masks.bin");
        QDir().mkpath(dir + "/new");
        struct Stat { int phrases = 0, bubbles = 0, frames = 0, unfit = 0, failed = 0, grad = 0, adj = 0; double oldSize = 0, newSize = 0;
                      double layoutMs = 0, flattenMs = 0, pngMs = 0, oldMs = 0; QList<double> ratio; };
        Stat st;
        QJsonArray report; // по каждой фразе: где стоит у старой и у новой, размер, поместилась ли
        for (int pi = 0; pi < pages.size(); ++pi) {
            const QJsonObject pg = pages[pi].toObject();
            st.oldMs += pg["typesetMs"].toDouble() + pg["composeMs"].toDouble();
            const QImage clean = QImage(QString("%1/clean/%2.png").arg(dir).arg(pi, 2, 10, QLatin1Char('0'))).convertToFormat(QImage::Format_RGBA8888);
            QVERIFY(!clean.isNull());
            std::vector<Layer> stack{raster("clean", clean)};
            QElapsedTimer timer;
            timer.start();
            for (const QJsonValue &cv : calls) {
                const QJsonObject c = cv.toObject();
                if (c["page"].toInt() != pi)
                    continue;
                ++st.phrases;
                const QJsonObject g = c["geom"].toObject();
                const QString font = fonts + "/" + c["font"].toString();
                const QPoint origin(c["origin"].toArray()[0].toInt(), c["origin"].toArray()[1].toInt());
                Typeset::Style ts;
                ts.fill = c["fill"].toString("#000000");
                const bool stroked = !c["stroke"].toString().isEmpty();
                if (stroked) {
                    ts.stroke = c["stroke"].toString();
                    ts.strokeW = c["strokeW"].toDouble();
                }
                st.grad += c["grad"].toBool();
                // переход цвета в буквах, найденный в оригинале
                for (const QJsonValue &v : c["gradStops"].toArray())
                    ts.lineGradient << v.toString();
                ts.lineGradientAcross = c["gradDir"].toString() == QLatin1String("h");
                st.adj += c["adj"].toBool();
                Typeset::BubbleOptions o;
                o.spacing = g["spacing"].toDouble(1.25);
                o.stroke = stroked ? c["strokeW"].toDouble() : 0.0;
                o.angle = g["angle"].toDouble();
                o.boldAll = c["boldAll"].toBool();
                o.vertical = g["vertical"].toBool();
                // обводка задана для букв оригинала; ручную (заданную человеком) старая программа не утончала
                o.strokeForSize = c["strokeManual"].toBool() ? 0.0 : c["size0"].toDouble();
                const QString align = g["align"].toString("center");
                const int al = align == QLatin1String("left") ? -1 : align == QLatin1String("right") ? 1 : 0;
                const QPointF center = QPointF(origin) + QPointF(g["cx"].toDouble(), g["cy"].toDouble());
                const QString text = c["text"].toString();
                QList<Typeset::Rendered> drawn;
                bool fits = true;
                QElapsedTimer one;
                one.start();
                const int mi = c["mask"].isNull() ? -1 : c["mask"].toInt();
                if (mi >= 0 && c["bubble"].toBool()) {
                    ++st.bubbles;
                    const QPoint mo(c["maskOrigin"].toArray()[0].toInt(), c["maskOrigin"].toArray()[1].toInt());
                    o.anchor = center - QPointF(mo);
                    const QList<Typeset::BubblePart> parts = Typeset::layoutBubbleParts(text, font, masks[size_t(mi)], o);
                    for (const Typeset::BubblePart &part : parts) {
                        drawn << Typeset::renderBubble(part.layout, font, ts, mo);
                        fits = fits && part.layout.fits;
                    }
                } else {
                    ++st.frames;
                    // рамка оригинала — по самим буквам, его обводка лежала вокруг: место, которое оригинал закрывал, — с ней
                    const double around = stroked ? 2.0 * c["strokeW"].toDouble() : 0.0;
                    const auto lay = Typeset::layoutFrame(text, font, center, QSizeF(g["w"].toDouble() + around, g["h"].toDouble() + around), al, o);
                    if (lay) {
                        drawn << Typeset::renderBubble(*lay, font, ts);
                        fits = lay->fits;
                    }
                }
                const double phraseMs = one.nsecsElapsed() / 1e6;
                if (drawn.isEmpty()) {
                    ++st.failed;
                    continue;
                }
                st.unfit += !fits;
                QRect box;
                int size = 0;
                for (const Typeset::Rendered &r : std::as_const(drawn)) {
                    Layer l = raster(QString("p%1").arg(c["n"].toInt()), r.layer, QPoint(r.left, r.top));
                    stack.push_back(l);
                    size = std::max(size, r.size);
                    // рамка краски
                    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
                    for (int y = 0; y < r.layer.height(); ++y) {
                        const uchar *row = r.layer.constScanLine(y);
                        for (int x = 0; x < r.layer.width(); ++x)
                            if (row[x * 4 + 3]) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
                    }
                    if (x1 >= 0)
                        box = box.united(QRect(r.left + x0, r.top + y0, x1 - x0 + 1, y1 - y0 + 1));
                }
                const QJsonObject old = c["old"].toObject();
                const QJsonArray ob = old["box"].toArray();
                st.oldSize += old["size"].toDouble();
                st.newSize += size;
                if (old["size"].toDouble() > 0)
                    st.ratio << size / old["size"].toDouble();
                report << QJsonObject{{"page", pi}, {"n", c["n"]}, {"kind", c["kind"]}, {"bubble", mi >= 0 && c["bubble"].toBool()},
                                      {"oldBox", ob}, {"newBox", QJsonArray{box.x(), box.y(), box.width(), box.height()}},
                                      {"oldSize", old["size"]}, {"newSize", size}, {"fits", fits}, {"ms", phraseMs}, {"oldMs", old["ms"]}};
            }
            st.layoutMs += timer.restart();
            const QImage page = Compositor::flatten(stack, clean.size());
            st.flattenMs += timer.restart();
            const QByteArray png = Export::encodePng(page, 6);
            st.pngMs += timer.elapsed();
            QVERIFY(!png.isEmpty());
            QFile out(QString("%1/new/%2.png").arg(dir).arg(pi, 2, 10, QLatin1Char('0')));
            QVERIFY(out.open(QIODevice::WriteOnly));
            out.write(png);
        }
        QFile rf(dir + "/new_report.json");
        QVERIFY(rf.open(QIODevice::WriteOnly));
        rf.write(QJsonDocument(report).toJson());
        std::sort(st.ratio.begin(), st.ratio.end());
        const double median = st.ratio.isEmpty() ? 0 : st.ratio[st.ratio.size() / 2];
        qInfo().noquote() << QString("глава: страниц %1, фраз %2 (в пузыре %3, по рамке оригинала %4); не поместилось по правилам %5, не нарисовано %6; "
                                     "с переходом цвета в буквах %7, с ручными правками старой программы %8")
                                 .arg(pages.size()).arg(st.phrases).arg(st.bubbles).arg(st.frames).arg(st.unfit).arg(st.failed).arg(st.grad).arg(st.adj);
        qInfo().noquote() << QString("размер букв: новый к старому — середина %1, от %2 до %3")
                                 .arg(median, 0, 'f', 2).arg(st.ratio.isEmpty() ? 0 : st.ratio.first(), 0, 'f', 2).arg(st.ratio.isEmpty() ? 0 : st.ratio.last(), 0, 'f', 2);
        qInfo().noquote() << QString("время на главу: старый Transbik (вставка перевода и сборка страниц) %1 с; Transbik 2: раскладка и рисование %2 с, сборка страниц %3 с, "
                                     "запись PNG %4 с")
                                 .arg(st.oldMs / 1000, 0, 'f', 1).arg(st.layoutMs / 1000, 0, 'f', 1).arg(st.flattenMs / 1000, 0, 'f', 1).arg(st.pngMs / 1000, 0, 'f', 1);
        QCOMPARE(st.failed, 0);
    }

    // ---- Водяной знак: надпись или логотип в углу, общий для всех глав ----
    void watermark() {
        using W = Watermark::Settings;
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        const QSize page(1000, 1400);
        QImage paper(page, QImage::Format_RGB888);
        for (int y = 0; y < page.height(); ++y)
            for (int x = 0; x < page.width(); ++x)
                paper.setPixelColor(x, y, QColor(120 + x % 100, 90 + y % 120, 160));
        W text;
        text.on = true;
        text.text = QStringLiteral("\n  Перевод: Laserbik  \n\nt.me/laserbik\n\n");
        text.fontPath = font;
        // --- пределы и надпись ---
        {
            W wild = text;
            wild.size = 500; wild.opacity = 0; wild.margin = -3; wild.spacing = 999;
            const W n = Watermark::normalized(wild);
            QCOMPARE(n.size, 60); QCOMPARE(n.opacity, 5); QCOMPARE(n.margin, 0); QCOMPARE(n.spacing, 200);
            QCOMPARE(n.text, QStringLiteral("Перевод: Laserbik\n\nt.me/laserbik")); // пустые строки по краям убраны, в середине — остаются
            wild.text = QStringLiteral("1\n2\n3\n4\n5\n6\n7\n8\n9\n10");
            QCOMPARE(Watermark::normalized(wild).text.count(QLatin1Char('\n')), 7); // не больше 8 строк
            QCOMPARE(W().size, 18); QCOMPARE(W().opacity, 60); QCOMPARE(W().margin, 2); QCOMPARE(W().spacing, 20);
            QCOMPARE(W().corner, Watermark::Corner::BottomRight);
        }
        // --- когда знака нет ---
        {
            QVERIFY(Watermark::active(text));
            W off = text; off.on = false;
            W blank = text; blank.text = QStringLiteral(" \n \n");
            W noLogo = text; noLogo.kind = Watermark::Kind::Image;
            for (const W &w : {off, blank, noLogo}) {
                QVERIFY(!Watermark::active(w));
                QVERIFY(Watermark::fingerprint(w).isEmpty());
                QVERIFY(Watermark::layer(page, w).image.isNull());
                QCOMPARE(Watermark::apply(paper, w), paper);
                QCOMPARE(Watermark::withWatermark({raster("p", paper.convertToFormat(QImage::Format_RGBA8888))}, page, w).size(), size_t(1));
            }
            W badFont = text; badFont.fontPath = QStringLiteral("/нет/такого.ttf");
            QVERIFY(Watermark::fontMissing(badFont));
            QVERIFY(Watermark::layer(page, badFont).image.isNull()); // шрифт не читается и стандартного нет — знака нет, страница цела
            QCOMPARE(Watermark::apply(paper, badFont), paper);
        }
        // --- свой шрифт надписи: выбранный, пропал — стандартный ---
        {
            const QString regular = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Regular.ttf");
            W own = text;
            own.fontPath = regular;
            own.defaultFontPath = font;
            QCOMPARE(Watermark::usedFont(own), regular);
            QVERIFY(!Watermark::fontMissing(own));
            const QImage withOwn = Watermark::layer(page, own).image;
            QVERIFY(!withOwn.isNull());
            QVERIFY(withOwn != Watermark::layer(page, text).image); // другой шрифт — другие буквы
            QVERIFY(Watermark::fingerprint(own) != Watermark::fingerprint(text));
            W lost = own;
            lost.fontPath = QStringLiteral("/нет/такого.ttf");
            QVERIFY(Watermark::fontMissing(lost));
            QCOMPARE(Watermark::usedFont(lost), font);
            QCOMPARE(Watermark::layer(page, lost).image, Watermark::layer(page, text).image); // пропал — пишется стандартным
            QCOMPARE(Watermark::fingerprint(lost), Watermark::fingerprint(text));
            W none = own;
            none.fontPath.clear();
            QVERIFY(!Watermark::fontMissing(none));
            QCOMPARE(Watermark::usedFont(none), font);
        }
        // --- отпечаток: меняется от любой настройки, у логотипа — от самой картинки ---
        {
            QSet<QByteArray> seen;
            auto add = [&](const W &w) { const QByteArray f = Watermark::fingerprint(w); QVERIFY(!f.isEmpty()); QVERIFY2(!seen.contains(f), "отпечаток повторился"); seen.insert(f); };
            add(text);
            W v = text; v.size = 19; add(v);
            v = text; v.opacity = 61; add(v);
            v = text; v.margin = 3; add(v);
            v = text; v.spacing = 40; add(v);
            v = text; v.corner = Watermark::Corner::TopLeft; add(v);
            v = text; v.text = QStringLiteral("Другое"); add(v);
            W logo = text;
            logo.kind = Watermark::Kind::Image;
            logo.logo = solid(200, 100, QColor(200, 30, 60, 180));
            add(logo);
            W logo2 = logo;
            logo2.logo.setPixelColor(5, 5, QColor(0, 0, 0));
            add(logo2);
            W same = text; same.text = QStringLiteral("Перевод: Laserbik\n\nt.me/laserbik");
            QCOMPARE(Watermark::fingerprint(same), Watermark::fingerprint(text)); // та же надпись после чистки — тот же знак
            W spacingOnLogo = logo; spacingOnLogo.spacing = 90;
            QCOMPARE(Watermark::fingerprint(spacingOnLogo), Watermark::fingerprint(logo)); // у логотипа «между строками» ни при чём
        }
        // --- логотип: размер, место во всех шести углах, отступ, видимость ---
        {
            W logo;
            logo.on = true;
            logo.kind = Watermark::Kind::Image;
            logo.logo = solid(300, 120, QColor(30, 200, 90, 255));
            logo.size = 20;
            logo.margin = 3;
            logo.opacity = 70;
            const int m = 1000 * 3 / 100; // 3% меньшей стороны
            struct Where { Watermark::Corner c; int x, y; };
            const Where where[] = {
                {Watermark::Corner::BottomRight, 1000 - 200 - m, 1400 - 80 - m}, {Watermark::Corner::BottomLeft, m, 1400 - 80 - m},
                {Watermark::Corner::BottomCenter, 400, 1400 - 80 - m},           {Watermark::Corner::TopRight, 1000 - 200 - m, m},
                {Watermark::Corner::TopLeft, m, m},                              {Watermark::Corner::TopCenter, 400, m}};
            for (const Where &w : where) {
                logo.corner = w.c;
                const Layer l = Watermark::layer(page, logo);
                QCOMPARE(l.image.size(), QSize(200, 80)); // 20% ширины, пропорции логотипа
                QCOMPARE(l.pos, QPoint(w.x, w.y));
                QCOMPARE(l.name, QStringLiteral("Водяной знак"));
                QCOMPARE(l.role, QStringLiteral("watermark"));
                QVERIFY(std::abs(l.opacity - 0.7f) < 1e-6);
                QCOMPARE(l.image.pixelColor(100, 40), QColor(30, 200, 90)); // ровный логотип после уменьшения ровный
                QCOMPARE(l.image.pixelColor(0, 0).alpha(), 255);
                QCOMPARE(l.image.pixelColor(199, 79).alpha(), 255);          // край не размыт в прозрачное
            }
            // прозрачность логотипа сохраняется
            QImage round(300, 300, QImage::Format_RGBA8888);
            round.fill(Qt::transparent);
            {
                QPainter g(&round);
                g.setRenderHint(QPainter::Antialiasing);
                g.setBrush(QColor(250, 220, 40));
                g.setPen(Qt::NoPen);
                g.drawEllipse(QRectF(0, 0, 300, 300));
            }
            logo.logo = round;
            const Layer r = Watermark::layer(page, logo);
            QCOMPARE(r.image.pixelColor(2, 2).alpha(), 0);
            QCOMPARE(r.image.pixelColor(100, 100), QColor(250, 220, 40));
            // длинная лента: размер — как у обычной страницы (от трёх четвертей высоты не больше ширины)
            logo.logo = solid(300, 120, QColor(30, 200, 90));
            QCOMPARE(Watermark::layer(QSize(1000, 8000), logo).image.width(), 200);
            QCOMPARE(Watermark::layer(QSize(1000, 1900), logo).image.width(), 200);   // не лента — от ширины
            QCOMPARE(Watermark::layer(QSize(600, 1300), logo).image.width(), 120);    // узкая лента: 0,75 × 1300 > 600 — от ширины
            QCOMPARE(Watermark::layer(QSize(800, 1700), logo).image.width(), 160);
            // огромный знак на маленькой странице — уменьшается и влезает
            logo.size = 60;
            logo.logo = solid(100, 400, QColor(30, 200, 90));
            const Layer big = Watermark::layer(QSize(300, 300), logo);
            QVERIFY(big.image.width() <= 300 && big.image.height() <= 300);
            QVERIFY(big.pos.x() >= 0 && big.pos.y() >= 0);
        }
        // --- надпись: размер букв, выравнивание строк по углу, белые буквы с тёмной обводкой ---
        {
            auto lineBoxes = [](const QImage &img) { // рамки строк по непрозрачным точкам
                QList<QRect> out;
                int y = 0;
                while (y < img.height()) {
                    auto rowHas = [&](int yy) { for (int x = 0; x < img.width(); ++x) if (img.pixelColor(x, yy).alpha() > 40) return true; return false; };
                    while (y < img.height() && !rowHas(y)) ++y;
                    if (y >= img.height()) break;
                    const int top = y;
                    while (y < img.height() && rowHas(y)) ++y;
                    int lo = img.width(), hi = -1;
                    for (int yy = top; yy < y; ++yy)
                        for (int x = 0; x < img.width(); ++x)
                            if (img.pixelColor(x, yy).alpha() > 40) { lo = std::min(lo, x); hi = std::max(hi, x); }
                    out << QRect(lo, top, hi - lo + 1, y - top);
                }
                return out;
            };
            W t = text;
            t.text = QStringLiteral("Перевод: Laserbik\nt.me/laserbik\nВсем привет");
            t.spacing = 30;
            struct Align { Watermark::Corner c; int side; }; // −1 влево, 0 по центру, 1 вправо
            for (const Align &a : {Align{Watermark::Corner::BottomRight, 1}, Align{Watermark::Corner::TopLeft, -1}, Align{Watermark::Corner::BottomCenter, 0}}) {
                t.corner = a.c;
                const Layer l = Watermark::layer(page, t);
                QVERIFY(!l.image.isNull());
                const QList<QRect> lines = lineBoxes(l.image);
                QCOMPARE(lines.size(), 3);
                for (const QRect &r : lines) {
                    if (a.side < 0) QVERIFY2(std::abs(r.left() - lines[0].left()) <= 1, "строки не выровнены влево");
                    if (a.side > 0) QVERIFY2(std::abs(r.right() - lines[0].right()) <= 1, "строки не выровнены вправо");
                    if (a.side == 0) QVERIFY2(std::abs(r.center().x() - lines[0].center().x()) <= 1, "строки не по центру");
                }
            }
            // высота букв: размер 18 на странице шириной 1000 — 45 точек (10 ≈ 2,5% ширины); «Н» с обводкой — около 0,73 высоты
            t.text = QStringLiteral("НННН");
            t.size = 18;
            const QImage one = Watermark::layer(page, t).image;
            const int capH = lineBoxes(one).value(0).height();
            QVERIFY2(capH >= int(45 * 0.70) && capH <= int(45 * 0.80) + 2 * 5, qPrintable(QString::number(capH)));
            t.size = 36;
            const int capH2 = lineBoxes(Watermark::layer(page, t).image).value(0).height();
            QVERIFY2(std::abs(capH2 - capH * 2) <= 4, qPrintable(QString("%1 / %2").arg(capH2).arg(capH)));
            // белые буквы и тёмная обводка
            int white = 0, dark = 0;
            for (int y = 0; y < one.height(); ++y)
                for (int x = 0; x < one.width(); ++x) {
                    const QColor c = one.pixelColor(x, y);
                    if (c.alpha() < 250) continue;
                    if (c.red() > 245 && c.green() > 245 && c.blue() > 245) ++white;
                    if (c.red() < 30 && c.green() < 30 && c.blue() < 30) ++dark;
                }
            QVERIFY2(white > 300 && dark > 200, qPrintable(QString("белых %1, тёмных %2").arg(white).arg(dark)));
            QCOMPARE(one.pixelColor(0, 0).alpha(), 0); // поле вокруг прозрачное
            // «между строками»: больше — надпись выше, −30 — строки ближе
            t.size = 18;
            t.text = QStringLiteral("Перевод\nLaserbik");
            QList<int> heights;
            for (int sp : {-30, 0, 20, 100, 200}) {
                t.spacing = sp;
                heights << Watermark::layer(page, t).image.height();
            }
            for (int i = 1; i < heights.size(); ++i)
                QVERIFY2(heights[i] > heights[i - 1], qPrintable(QString("высоты %1").arg(QString::number(heights[i]))));
            QVERIFY2(std::abs((heights[4] - heights[3]) - 45) <= 2, qPrintable(QString::number(heights[4] - heights[3]))); // +100% = +45 точек
            // «0» — строки вплотную (хвост «р» доходит до верха «Ё» следующей строки); уже при 5% между ними просвет
            t.spacing = 5;
            t.text = QStringLiteral("Перевод рудду\nЁЙ ДЩ Laserbik");
            QCOMPARE(lineBoxes(Watermark::layer(page, t).image).size(), 2);
        }
        // --- на готовой картинке: меняется только место знака; непрозрачная остаётся непрозрачной ---
        {
            W t = text;
            t.opacity = 60;
            const Layer l = Watermark::layer(page, t);
            const QImage out = Watermark::apply(paper, t);
            QCOMPARE(out.size(), paper.size());
            QVERIFY(!out.hasAlphaChannel());
            const QRect place(l.pos, l.image.size());
            int changed = 0;
            for (int y = 0; y < page.height(); y += 3)
                for (int x = 0; x < page.width(); x += 3) {
                    const bool differs = out.pixel(x, y) != paper.pixel(x, y);
                    if (differs) {
                        QVERIFY2(place.contains(x, y), qPrintable(QString("изменилась точка вне знака: %1,%2").arg(x).arg(y)));
                        ++changed;
                    }
                }
            QVERIFY(changed > 50);
            // видимость 60%: белая буква поверх фона — между фоном и белым, ближе к белому на 60%
            bool checked = false;
            for (int y = 0; y < l.image.height() && !checked; ++y)
                for (int x = 0; x < l.image.width() && !checked; ++x) {
                    const QColor c = l.image.pixelColor(x, y);
                    if (c.alpha() == 255 && c.red() == 255 && c.green() == 255) {
                        const QColor bg = paper.pixelColor(l.pos.x() + x, l.pos.y() + y), got = out.pixelColor(l.pos.x() + x, l.pos.y() + y);
                        QVERIFY2(std::abs(got.red() - std::lround(bg.red() + (255 - bg.red()) * 0.6)) <= 1, qPrintable(QString("%1 → %2").arg(bg.red()).arg(got.red())));
                        checked = true;
                    }
                }
            QVERIFY(checked);
            // со слоями: знак — верхний слой; готовая картинка та же, что apply
            const std::vector<Layer> stack = Watermark::withWatermark({raster("p", paper.convertToFormat(QImage::Format_RGBA8888))}, page, t);
            QCOMPARE(stack.size(), size_t(2));
            QCOMPARE(stack.back().name, QStringLiteral("Водяной знак"));
            const QImage flat = Compositor::flatten(stack, page);
            QCOMPARE(flat.convertToFormat(QImage::Format_RGB888), out);
            const QByteArray psd = Psd::write(stack, page, flat);
            QVERIFY(!psd.isEmpty());
            QByteArray utf16; // имя слоя в PSD — UTF-16 со старшим байтом вперёд
            for (const QChar c : QStringLiteral("Водяной знак")) {
                utf16.append(char(c.unicode() >> 8));
                utf16.append(char(c.unicode() & 0xff));
            }
            QVERIFY(psd.contains(utf16));
        }
        // --- предпросмотр для настроек ---
        {
            const QImage small = Watermark::preview(paper, text, 360);
            QCOMPARE(small.width(), 360);
            QCOMPARE(small.height(), 504);
            const QImage gray = Watermark::preview(QImage(), text, 360); // главы нет — серый лист
            QCOMPARE(gray.size(), QSize(360, 504));
            QImage strip(800, 9000, QImage::Format_RGB888);
            strip.fill(QColor(240, 240, 240));
            QCOMPARE(Watermark::preview(strip, text, 360).height(), 620); // длинная лента — только верх
            const QImage zoom = Watermark::previewZoom(paper, text);
            QVERIFY(!zoom.isNull());
            QVERIFY(zoom.width() <= 460 && zoom.height() <= 200);
            W off = text; off.on = false;
            QVERIFY(Watermark::previewZoom(paper, off).isNull());
        }
        // --- скорость: страница 1200 × 1800 ---
        {
            QImage big(1200, 1800, QImage::Format_RGB888);
            big.fill(QColor(230, 230, 230));
            W logo;
            logo.on = true;
            logo.kind = Watermark::Kind::Image;
            logo.logo = solid(1600, 600, QColor(10, 120, 220, 200));
            QElapsedTimer timer;
            timer.start();
            QVERIFY(!Watermark::apply(big, text).isNull());
            const qint64 textMs = timer.restart();
            QVERIFY(!Watermark::apply(big, logo).isNull());
            const qint64 logoMs = timer.elapsed();
            qInfo().noquote() << QString("водяной знак на странице 1200×1800: надпись — %1 мс, логотип 1600×600 — %2 мс").arg(textMs).arg(logoMs);
        }
    }

    // Картинки «водяной знак» для показа (только у разработчика)
    void watermarkDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO");
        const QString fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        const QImage page(outDir + "/wm_page.png");
        QVERIFY(!page.isNull());
        Watermark::Settings t;
        t.on = true;
        t.fontPath = fonts + "/comicbd.ttf";
        t.text = QStringLiteral("Перевод: Laserbik\nt.me/laserbik");
        Watermark::apply(page, t).save(outDir + "/wm_new_text.png");
        Watermark::Settings l;
        l.on = true;
        l.kind = Watermark::Kind::Image;
        l.logo = QImage(outDir + "/wm_logo.png");
        l.corner = Watermark::Corner::TopLeft;
        l.size = 22;
        l.opacity = 80;
        Watermark::apply(page, l).save(outDir + "/wm_new_logo.png");
        Watermark::preview(page, t).save(outDir + "/wm_preview.png");
        Watermark::previewZoom(page, t).save(outDir + "/wm_zoom.png");
    }

    // ---- Трансформация у слоёв: хранится исходник и настройки, страница видит готовую картинку ----
    void transformLayers() {
        const QSize page(160, 120);
        QImage back(page, QImage::Format_RGBA8888);
        for (int y = 0; y < page.height(); ++y)
            for (int x = 0; x < page.width(); ++x)
                back.setPixelColor(x, y, QColor(40 + x, 200 - y, (x * 3 + y * 5) % 256));
        QImage pic(60, 40, QImage::Format_RGBA8888);
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 60; ++x)
                pic.setPixelColor(x, y, QColor((x * 9) % 256, (y * 13) % 256, (x + y) * 2, (x / 8 + y / 8) % 4 == 0 ? 120 : 255));
        const Layer bg = raster("bg", back);
        Layer img = raster("img", pic, QPoint(50, 35));
        img.role = "image";
        QVERIFY(!Transform::anyTransforms({bg, img}));
        img.transform.matrix = Transform::affine(1.4, 0.9, 25, 8, 0, QPointF(30, 20));
        QVERIFY(Transform::anyTransforms({bg, img}));
        // то же руками: готовая картинка на своём месте
        auto byHand = [](const Layer &l) {
            Layer m = l;
            const Transform::Result r = Transform::apply(l.image, l.transform);
            m.image = r.image;
            m.pos = l.pos + r.offset;
            m.transform = Transform::Params();
            return m;
        };
        QCOMPARE(Compositor::flatten({bg, img}, page), Compositor::flatten({bg, byHand(img)}, page));
        QVERIFY(Compositor::flatten({bg, img}, page) != Compositor::flatten({bg, raster("img", pic, QPoint(50, 35))}, page));
        // непрозрачность, наложение и маска: маска лежит на странице и с картинкой не двигается
        Layer masked = img;
        masked.opacity = 0.7f;
        masked.blend = Blend::Mode::Multiply;
        masked.mask = QImage(40, 50, QImage::Format_Grayscale8);
        for (int y = 0; y < 50; ++y)
            for (int x = 0; x < 40; ++x)
                masked.mask.scanLine(y)[x] = uchar((x * 6 + y * 2) % 256);
        masked.maskPos = QPoint(60, 30);
        masked.maskOutside = 30;
        QCOMPARE(Compositor::flatten({bg, masked}, page), Compositor::flatten({bg, byHand(masked)}, page));
        const Layer placed = Transform::resolved(masked);
        QCOMPARE(placed.mask, masked.mask);
        QCOMPARE(placed.maskPos, masked.maskPos);
        QVERIFY(placed.transform.isIdentity());
        // эффекты считаются от уже трансформированной формы: обводка не растягивается вместе с картинкой
        Layer fx = img;
        Effects::Effect stroke;
        stroke.type = Effects::Effect::Type::Stroke;
        stroke.size = 4;
        stroke.color = QColor(250, 240, 30);
        fx.effects.effects.append(stroke);
        QCOMPARE(Compositor::flatten({bg, fx}, page), Compositor::flatten({bg, byHand(fx)}, page));
        // сетка, группа, обтравка
        Layer warped = raster("warp", pic, QPoint(20, 60));
        warped.transform.mesh = Transform::identityMesh(pic.size(), 2, 2);
        warped.transform.mesh.at(1, 1) += QPointF(9, -6);
        warped.transform.matrix = Transform::affine(1, 1, -10, 0, 0, QPointF(30, 20));
        Layer clipLayer = raster("clip", solid(160, 120, QColor(255, 0, 255, 150)));
        clipLayer.clip = true;
        Layer group;
        group.kind = Layer::Kind::Group;
        group.id = "g";
        group.opacity = 0.9f;
        group.children = {warped, clipLayer};
        Layer groupByHand = group;
        groupByHand.children = {byHand(warped), clipLayer};
        QVERIFY(Transform::anyTransforms({bg, group}));
        QCOMPARE(Compositor::flatten({bg, group, img}, page), Compositor::flatten({bg, groupByHand, byHand(img)}, page));
        // негодная трансформация (схлопнута в линию): слой остаётся как без неё, страница не портится
        Layer broken = img;
        broken.transform.matrix = QTransform(1, 0, 0, 0, 0, 0);
        QCOMPARE(Compositor::flatten({bg, broken}, page), Compositor::flatten({bg, raster("img", pic, QPoint(50, 35))}, page));
        // «Готово» у слоя кистей: запечь
        const Layer done = Transform::baked(img);
        QVERIFY(done.transform.isIdentity());
        QVERIFY(done.image != img.image);
        QCOMPARE(Compositor::flatten({bg, done}, page), Compositor::flatten({bg, img}, page));
        // память: те же картинка и настройки — второй раз не считается; другие настройки — считается
        Transform::Cache cache;
        cache.nextRound();
        const Layer a = Transform::resolved(img, &cache);
        cache.nextRound();
        const Layer b = Transform::resolved(img, &cache);
        QCOMPARE(cache.computed(), 1);
        QCOMPARE(a.image.cacheKey(), b.image.cacheKey()); // та же готовая картинка — видеокарте не нужно грузить заново
        Layer other = img;
        other.transform.matrix = Transform::affine(1.4, 0.9, 26, 8, 0, QPointF(30, 20));
        Transform::resolved(other, &cache);
        QCOMPARE(cache.computed(), 2);
        QVERIFY(Transform::fingerprint(other.transform) != Transform::fingerprint(img.transform));
        QVERIFY(Transform::fingerprint(warped.transform) != Transform::fingerprint(Transform::Params()));
        for (int i = 0; i < 40; ++i)
            cache.nextRound();
        QCOMPARE(cache.size(), 0); // давно не нужное забывается
        // PSD: слой пишется готовой картинкой — байт в байт как стопка, собранная руками
        {
            const QImage flat = Compositor::flatten({bg, group, img}, page);
            const QByteArray psd = Psd::write({bg, group, img}, page, flat), hand = Psd::write({bg, groupByHand, byHand(img)}, page, flat);
            QVERIFY(!psd.isEmpty());
            QCOMPARE(psd, hand);
        }
        // проект: исходная картинка и настройки возвращаются без потерь
        {
            QTemporaryDir dir;
            PageDoc::Doc doc;
            doc.size = page;
            doc.layers = {bg, group, masked, fx};
            {
                Project p;
                QVERIFY(p.open(dir.path()));
                QVERIFY(PageDoc::save(p, "page-1", doc));
            }
            Project p;
            QVERIFY(p.open(dir.path()));
            PageDoc::Doc got;
            QString err;
            QVERIFY2(PageDoc::load(p, "page-1", got, &err), qPrintable(err));
            QCOMPARE(got.layers.size(), size_t(4));
            QCOMPARE(got.layers[2].image, pic); // хранится исходник, а не готовая картинка
            QCOMPARE(got.layers[2].pos, QPoint(50, 35));
            QCOMPARE(Transform::fingerprint(got.layers[2].transform), Transform::fingerprint(masked.transform));
            QCOMPARE(Transform::fingerprint(got.layers[1].children[0].transform), Transform::fingerprint(warped.transform));
            QVERIFY(got.layers[0].transform.isIdentity());
            QCOMPARE(Compositor::flatten(got.layers, page), Compositor::flatten(doc.layers, page));
            // испорченная запись трансформации — понятная ошибка, а не кривая страница
            QByteArray json = p.doc("page-1");
            QVERIFY(json.contains("\"cols\":2"));
            json.replace("\"cols\":2", "\"cols\":3");
            QVERIFY(p.setDoc("page-1", json));
            QVERIFY(!PageDoc::load(p, "page-1", got, &err));
            QVERIFY2(err.contains(QStringLiteral("трансформация")), qPrintable(err));
        }
    }

    // Картинки «трансформация» для показа (только у разработчика)
    void transformsDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO");
        if (outDir.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        QImage pic(200, 130, QImage::Format_RGBA8888);
        {
            QPainter p(&pic);
            QLinearGradient sky(0, 0, 0, 130);
            sky.setColorAt(0, QColor(70, 130, 220));
            sky.setColorAt(0.65, QColor(250, 200, 150));
            sky.setColorAt(1, QColor(60, 110, 60));
            p.fillRect(pic.rect(), sky);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 235, 120));
            p.drawEllipse(QPointF(160, 30), 16, 16);
            const QColor houses[] = {QColor(200, 60, 50), QColor(240, 240, 235), QColor(60, 60, 70), QColor(230, 150, 40)};
            for (int i = 0; i < 4; ++i) {
                p.setBrush(houses[i]);
                p.drawRect(12 + i * 46, 70 - (i % 3) * 12, 36, 45 + (i % 3) * 12);
                p.setBrush(QColor(255, 250, 200));
                for (int k = 0; k < 3; ++k)
                    p.drawRect(17 + i * 46 + k * 10, 78, 6, 8);
            }
            p.setPen(QPen(QColor(20, 20, 20), 3));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(1.5, 1.5, 197, 127));
        }
        const QSize page(300, 230);
        const QPoint at(50, 50);
        const QPointF mid(100, 65);
        int n = 0;
        auto show = [&](const Transform::Params &p) {
            const Transform::Result r = Transform::apply(pic, p);
            QImage sheet(page, QImage::Format_RGBA8888);
            sheet.fill(QColor(236, 236, 240));
            QPainter g(&sheet);
            g.drawImage(at + r.offset, r.image);
            g.end();
            sheet.save(QString("%1/tr_%2.png").arg(outDir).arg(n++));
        };
        Transform::Params p;
        show(p);
        p.matrix = Transform::affine(1.3, 0.8, 0, 0, 0, mid);
        show(p);
        p.matrix = Transform::affine(1, 1, 17, 0, 0, mid);
        show(p);
        p.matrix = Transform::affine(1, 1, 0, 20, 0, mid);
        show(p);
        QTransform m;
        Transform::fromCorners(pic.size(), {QPointF(-20, 10), QPointF(215, -25), QPointF(190, 150), QPointF(5, 120)}, m);
        p.matrix = m;
        show(p);
        Transform::fromCorners(pic.size(), {QPointF(40, 5), QPointF(160, 5), QPointF(225, 140), QPointF(-25, 140)}, m);
        p.matrix = m;
        show(p);
        p.matrix = QTransform();
        p.mesh = Transform::identityMesh(pic.size(), 3, 3);
        p.mesh.at(1, 0) += QPointF(0, -22);
        p.mesh.at(2, 0) += QPointF(0, 18);
        p.mesh.at(1, 3) += QPointF(0, -22);
        p.mesh.at(2, 3) += QPointF(0, 18);
        p.mesh.at(1, 1) += QPointF(0, -22);
        p.mesh.at(2, 1) += QPointF(0, 18);
        p.mesh.at(1, 2) += QPointF(0, -22);
        p.mesh.at(2, 2) += QPointF(0, 18);
        show(p);
        Transform::fromCorners(pic.size(), {QPointF(10, 0), QPointF(180, 20), QPointF(200, 130), QPointF(-10, 150)}, m);
        p.matrix = m; // сетка и поверх неё четыре угла
        show(p);
        // растр из точек (как тени в манге) при небольшом уменьшении: простой способ против нашего
        QImage tone(240, 160, QImage::Format_RGBA8888);
        tone.fill(Qt::white);
        for (int y = 0; y < 160; ++y)
            for (int x = 0; x < 240; ++x)
                if ((x % 3 == 0 && y % 3 == 0) || (x % 3 == 1 && y % 3 == 1 && x > 120))
                    tone.setPixelColor(x, y, Qt::black);
        const QTransform shrink = Transform::affine(0.83, 0.83, 4, 0, 0, QPointF(0, 0));
        tone.transformed(QTransform().rotate(-4).scale(0.83, 0.83), Qt::SmoothTransformation).save(outDir + "/tone_simple.png");
        Transform::Params t;
        t.matrix = shrink;
        Transform::apply(tone, t).image.save(outDir + "/tone_ours.png");
        tone.save(outDir + "/tone_src.png");
    }

    // Фильтры против Photoshop 2020: образцы сняты сценарием tools/photoshop_filt_check.jsx (16 декабря 2026)
    void filtersLikePhotoshop() {
        const QString dir = QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_filters/");
        const QImage opaque = QImage(dir + "opaque.png").convertToFormat(QImage::Format_RGBA8888);
        const QImage layer = QImage(dir + "layer.png").convertToFormat(QImage::Format_RGBA8888);
        QVERIFY(!opaque.isNull() && !layer.isNull());
        // отличие двух картинок одного размера: наибольшее и среднее, цвет умножен на прозрачность
        auto differ = [](const QImage &a, const QImage &b, double &mean) {
            int worst = 0;
            double sum = 0;
            for (int y = 0; y < a.height(); ++y) {
                const uchar *p = a.constScanLine(y), *q = b.constScanLine(y);
                for (int x = 0; x < a.width(); ++x, p += 4, q += 4) {
                    worst = std::max(worst, std::abs(int(p[3]) - int(q[3])));
                    for (int c = 0; c < 3; ++c) {
                        const int d = std::abs(int(std::lround(p[c] * p[3] / 255.0)) - int(std::lround(q[c] * q[3] / 255.0)));
                        worst = std::max(worst, d);
                        sum += d;
                    }
                }
            }
            mean = sum / (3.0 * a.width() * a.height());
            return worst;
        };
        // --- размытие непрозрачной картинки ---
        struct Blur { const char *file; double radius; int tolerance; };
        QStringList report;
        for (const Blur &b : {Blur{"0_3", 0.3, kBlurSmallTolerance}, Blur{"0_5", 0.5, kBlurSmallTolerance}, Blur{"1", 1, kBlurSmallTolerance},
                              Blur{"1_5", 1.5, kBlurSmallTolerance}, Blur{"2", 2, kBlurSmallTolerance}, Blur{"3", 3, kBlurTolerance},
                              Blur{"5", 5, kBlurTolerance}, Blur{"8", 8, kBlurTolerance}, Blur{"12", 12, kBlurTolerance},
                              Blur{"25", 25, kBlurTolerance}, Blur{"50", 50, kBlurTolerance}}) {
            const QImage ps = QImage(dir + "blur_o_" + b.file + ".png").convertToFormat(QImage::Format_RGBA8888);
            QVERIFY2(!ps.isNull(), b.file);
            const Filters::Result ours = Filters::gaussianBlur(opaque, b.radius, Filters::Edge::Repeat);
            QCOMPARE(ours.image.size(), ps.size());
            double mean;
            const int worst = differ(ours.image, ps, mean);
            report << QString("%1: %2 (в среднем %3)").arg(b.radius).arg(worst).arg(mean, 0, 'f', 2);
            QVERIFY2(worst <= b.tolerance, qPrintable(QString("размытие %1: отличие %2").arg(b.radius).arg(worst)));
        }
        qInfo().noquote() << "размытие против Photoshop, отличие из 255 —" << report.join("; ");
        // --- размытие слоя с прозрачностью ---
        report.clear();
        for (int radius : {1, 3, 8, 20}) {
            const QImage ps = QImage(dir + QString("blur_l_%1.png").arg(radius)).convertToFormat(QImage::Format_RGBA8888);
            QVERIFY(!ps.isNull());
            // слой во весь документ упирается во все четыре края — Photoshop повторяет крайние точки
            const Filters::Result ours = Filters::gaussianBlur(layer, radius, Filters::sidesTouching(layer.rect(), layer.size()));
            QCOMPARE(ours.offset, QPoint(0, 0));
            double mean;
            const int worst = differ(ours.image, ps, mean);
            report << QString("%1: %2 (в среднем %3)").arg(radius).arg(worst).arg(mean, 0, 'f', 2);
            QVERIFY2(worst <= kBlurLayerTolerance, qPrintable(QString("размытие слоя %1: отличие %2").arg(radius).arg(worst)));
        }
        qInfo().noquote() << "размытие слоя с прозрачностью против Photoshop —" << report.join("; ");
        // --- размытие на всех радиусах: полоса из случайных столбцов (второй замер) ---
        const QImage line = QImage(dir + "line.png").convertToFormat(QImage::Format_RGBA8888);
        const QImage steps = QImage(dir + "steps.png").convertToFormat(QImage::Format_RGBA8888);
        QVERIFY(!line.isNull() && !steps.isNull());
        auto tag = [](double v) { return QString::number(v).replace('.', '_'); };
        QList<double> radii;
        for (int i = 1; i <= 30; ++i)
            radii << i / 10.0;
        radii << 3.5 << 4 << 4.5 << 5 << 6 << 7 << 8 << 10 << 12 << 16 << 20 << 25 << 32 << 40 << 50 << 64 << 80 << 100 << 150 << 250;
        report.clear();
        int worstSmall = 0, worstMiddle = 0, worstBig = 0;
        for (double radius : radii) {
            const QImage ps = QImage(dir + "line_blur_" + tag(radius) + ".png").convertToFormat(QImage::Format_RGBA8888);
            QVERIFY2(!ps.isNull(), qPrintable(tag(radius)));
            const Filters::Result ours = Filters::gaussianBlur(line, radius, Filters::Edge::Repeat);
            double mean;
            const int worst = differ(ours.image, ps, mean);
            (radius <= 2.0 ? worstSmall : radius < 3.0 ? worstMiddle : worstBig) = std::max(radius <= 2.0 ? worstSmall : radius < 3.0 ? worstMiddle : worstBig, worst);
            if (worst > 1)
                report << QString("%1: %2").arg(radius).arg(worst);
        }
        qInfo().noquote() << "размытие полосы против Photoshop: до 2 —" << worstSmall << ", от 2,1 до 2,9 —" << worstMiddle << ", от 3 —" << worstBig
                          << "; больше 1 —" << report.join("; ");
        QVERIFY(worstSmall <= kBlurSmallTolerance);
        QVERIFY(worstMiddle <= kBlurMiddleTolerance);
        QVERIFY(worstBig <= kBlurBigLineTolerance);
        // --- резкость: «Контурная резкость» Photoshop = его «Умная резкость» в старом режиме ---
        struct Sharp { int amount; double radius; };
        report.clear();
        for (const Sharp &sh : {Sharp{100, 1}, Sharp{200, 1}, Sharp{500, 1}, Sharp{50, 1}, Sharp{100, 0.5}, Sharp{100, 2}, Sharp{100, 4}, Sharp{200, 3}, Sharp{100, 8}}) {
            Filters::Sharpen setup;
            setup.amount = sh.amount;
            setup.radius = sh.radius;
            setup.reduceNoise = 0;
            setup.mode = Filters::Sharpen::Mode::Classic;
            int worst = 0;
            for (const auto &[name, source] : {std::pair<QString, QImage>{"line", line}, {"steps", steps}, {"opaque", opaque}}) {
                const QImage ps = QImage(dir + QString("usm_%1_%2_%3.png").arg(name).arg(sh.amount).arg(tag(sh.radius))).convertToFormat(QImage::Format_RGBA8888);
                QVERIFY2(!ps.isNull(), qPrintable(name));
                double mean;
                worst = std::max(worst, differ(Filters::smartSharpen(source, setup), ps, mean));
            }
            report << QString("%1% радиус %2: %3").arg(sh.amount).arg(sh.radius).arg(worst);
            QVERIFY2(worst <= 1 + sh.amount / 100, qPrintable(report.last())); // чем сильнее эффект, тем заметнее округления Photoshop
        }
        qInfo().noquote() << "резкость против «Контурной резкости» Photoshop —" << report.join("; ");
        // --- наша резкость с узким ореолом против новой «Умной резкости» Photoshop: точного совпадения нет,
        // проверяется, что в среднем она к ней ближе классической ---
        report.clear();
        double narrowSum = 0, classicSum = 0, narrowWorst = 0;
        for (const Sharp &sh : {Sharp{100, 1}, Sharp{200, 1}, Sharp{500, 1}, Sharp{50, 1}, Sharp{100, 0.5}, Sharp{100, 2}, Sharp{100, 4}, Sharp{200, 3}, Sharp{100, 8}}) {
            Filters::Sharpen setup;
            setup.amount = sh.amount;
            setup.radius = sh.radius;
            double narrow = 0, classic = 0;
            for (const auto &[name, source] : {std::pair<QString, QImage>{"steps", steps}, {"opaque", opaque}}) {
                const QImage ps = QImage(dir + QString("new_%1_%2_%3.png").arg(name).arg(sh.amount).arg(tag(sh.radius))).convertToFormat(QImage::Format_RGBA8888);
                QVERIFY2(!ps.isNull(), qPrintable(name));
                double mean;
                setup.mode = Filters::Sharpen::Mode::Narrow;
                differ(Filters::smartSharpen(source, setup), ps, mean);
                narrow += mean / 2;
                setup.mode = Filters::Sharpen::Mode::Classic;
                differ(Filters::smartSharpen(source, setup), ps, mean);
                classic += mean / 2;
            }
            narrowSum += narrow / 9;
            classicSum += classic / 9;
            narrowWorst = std::max(narrowWorst, narrow);
            report << QString("%1% радиус %2: %3 (классическая %4)").arg(sh.amount).arg(sh.radius).arg(narrow, 0, 'f', 2).arg(classic, 0, 'f', 2);
        }
        qInfo().noquote() << "резкость с узким ореолом против новой «Умной резкости» Photoshop, среднее отличие из 255 —" << report.join("; ")
                          << QString("; в целом %1 против %2").arg(narrowSum, 0, 'f', 2).arg(classicSum, 0, 'f', 2);
        QVERIFY(narrowSum < 1.0 && narrowSum < classicSum * 0.6);
        QVERIFY(narrowWorst < 2.6);
        // --- шум: рисунок случайный, сверяются разброс и доля точек, ушедших в чёрное и белое (замеры Photoshop на сером 128) ---
        struct NoiseSample { double amount; bool gaussian; double dev, black, white; };
        const QImage gray = solid(300, 300, QColor(128, 128, 128));
        report.clear();
        for (const NoiseSample &n : {NoiseSample{5, false, 7.80, 0, 0}, NoiseSample{12.5, false, 18.79, 0, 0}, NoiseSample{25, false, 37.23, 0, 0},
                                     NoiseSample{50, false, 74.20, 0.002, 0.008}, NoiseSample{100, false, 104.37, 0.254, 0.252},
                                     NoiseSample{200, false, 116.36, 0.359, 0.390}, NoiseSample{400, false, 122.14, 0.448, 0.429},
                                     NoiseSample{5, true, 12.69, 0, 0}, NoiseSample{12.5, true, 31.67, 0, 0}, NoiseSample{25, true, 62.77, 0.025, 0.026},
                                     NoiseSample{50, true, 92.37, 0.157, 0.170}, NoiseSample{100, true, 109.96, 0.316, 0.308},
                                     NoiseSample{200, true, 119.10, 0.406, 0.403}, NoiseSample{400, true, 123.53, 0.446, 0.459}}) {
            Filters::Noise setup;
            setup.amount = n.amount;
            setup.gaussian = n.gaussian;
            const QImage out = Filters::addNoise(gray, setup);
            double s = 0, s2 = 0, black = 0, white = 0;
            for (int y = 0; y < 300; ++y)
                for (int x = 0; x < 300; ++x) {
                    const int v = out.constScanLine(y)[x * 4];
                    s += v - 128;
                    s2 += (v - 128) * (v - 128);
                    black += v == 0;
                    white += v == 255;
                }
            const double dev = std::sqrt(s2 / 90000 - (s / 90000) * (s / 90000));
            report << QString("%1%2: %3 / %4").arg(n.amount).arg(n.gaussian ? " по Гауссу" : "").arg(dev, 0, 'f', 1).arg(n.dev, 0, 'f', 1);
            QVERIFY2(std::abs(dev - n.dev) <= n.dev * 0.035, qPrintable(QString("шум %1: разброс %2 против %3").arg(n.amount).arg(dev).arg(n.dev)));
            QVERIFY2(std::abs(black / 90000 - n.black) < 0.03 && std::abs(white / 90000 - n.white) < 0.03,
                     qPrintable(QString("шум %1: в чёрное %2, в белое %3").arg(n.amount).arg(black / 90000).arg(white / 90000)));
        }
        qInfo().noquote() << "шум, разброс наш / Photoshop —" << report.join("; ");
    }

    // Картинка «фильтры» для показа (только у разработчика)
    void filtersDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO");
        if (outDir.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QSize page(300, 170);
        QImage pic(page, QImage::Format_RGBA8888);
        {
            QPainter p(&pic);
            QLinearGradient sky(0, 0, 0, 170);
            sky.setColorAt(0, QColor(70, 130, 220));
            sky.setColorAt(0.6, QColor(250, 200, 150));
            sky.setColorAt(1, QColor(60, 110, 60));
            p.fillRect(pic.rect(), sky);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 235, 120));
            p.drawEllipse(QPointF(230, 45), 24, 24);
            const QColor houses[] = {QColor(200, 60, 50), QColor(240, 240, 235), QColor(60, 60, 70), QColor(230, 150, 40), QColor(120, 70, 160)};
            for (int i = 0; i < 5; ++i) {
                p.setBrush(houses[i]);
                p.drawRect(15 + i * 55, 90 - (i % 3) * 14, 44, 60 + (i % 3) * 14);
                p.setBrush(QColor(255, 250, 200));
                for (int k = 0; k < 3; ++k)
                    p.drawRect(21 + i * 55 + k * 12, 100, 7, 9);
            }
        }
        int n = 0;
        auto save = [&](const QImage &img) { img.save(QString("%1/fi_%2.png").arg(outDir).arg(n++)); };
        save(pic);
        save(Filters::gaussianBlur(pic, 3.0, Filters::Edge::Repeat).image);
        Filters::Noise noise;
        noise.amount = 12;
        save(Filters::addNoise(pic, noise));
        noise.gaussian = noise.monochrome = true;
        save(Filters::addNoise(pic, noise));
        const QImage soft = Filters::gaussianBlur(pic, 1.2, Filters::Edge::Repeat).image;
        save(soft);
        Filters::Sharpen sh;
        sh.amount = 200;
        sh.radius = 1.5;
        save(Filters::smartSharpen(soft, sh));
        { // наша резкость на пробной картинке из сверки с Photoshop — для показа рядом с его образцами
            const QImage probe(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_filters/opaque.png"));
            Filters::Sharpen ours;
            ours.amount = 200;
            ours.radius = 3;
            Filters::smartSharpen(probe, ours).save(outDir + "/sharp_narrow.png");
        }
        QImage sel(150, 170, QImage::Format_Grayscale8);
        sel.fill(255);
        save(Filters::inSelection(pic, Filters::gaussianBlur(pic, 5.0, Filters::Edge::Repeat).image, sel, QPoint(150, 0)));
        // слой с прозрачностью: размытое выходит наружу
        QImage layer(120, 80, QImage::Format_RGBA8888);
        layer.fill(Qt::transparent);
        {
            QPainter p(&layer);
            p.setRenderHint(QPainter::Antialiasing);
            p.setBrush(QColor(230, 40, 60));
            p.setPen(Qt::NoPen);
            p.drawEllipse(QRectF(10, 10, 100, 60));
        }
        const Filters::Result glow = Filters::gaussianBlur(layer, 8.0);
        save(Compositor::flatten({raster("bg", pic), raster("l", glow.image, QPoint(90, 40) + glow.offset)}, page));
    }

    // ---- Корректирующие слои: сам расчёт на цветах с известным ответом ----
    void adjustMath() {
        using P = Adjust::Params;
        auto run = [](const P &p, int r, int g, int b) {
            const Blend::Rgb c = Adjust::Applier(p).apply({r / 255.0f, g / 255.0f, b / 255.0f});
            return QColor(int(std::lround(c.r * 255)), int(std::lround(c.g * 255)), int(std::lround(c.b * 255)));
        };
        // без настроек ни одна коррекция (кроме инверсии и чёрно-белого) цвет не меняет
        for (P::Type type : {P::Type::Levels, P::Type::Curves, P::Type::HueSaturation, P::Type::ColorBalance, P::Type::BrightnessContrast}) {
            P p;
            p.type = type;
            for (const QColor &c : {QColor(0, 0, 0), QColor(255, 255, 255), QColor(13, 200, 77), QColor(250, 3, 128), QColor(128, 128, 128)})
                QCOMPARE(run(p, c.red(), c.green(), c.blue()), c);
        }
        // инверсия
        {
            P p;
            p.type = P::Type::Invert;
            QCOMPARE(run(p, 0, 100, 255), QColor(255, 155, 0));
        }
        // уровни: чёрная точка 50, белая 200 — растяжка; гамма 2 — середина светлее; выходные 20…220
        {
            P p;
            p.type = P::Type::Levels;
            p.levels[0].inBlack = 50;
            p.levels[0].inWhite = 200;
            QCOMPARE(run(p, 50, 125, 200), QColor(0, 128, 255));
            QCOMPARE(run(p, 20, 230, 80), QColor(0, 255, 51));
            p.levels[0] = {};
            p.levels[0].gamma = 2.0;
            QCOMPARE(run(p, 64, 64, 64).red(), int(std::lround(255 * std::sqrt(64 / 255.0))));
            p.levels[0] = {};
            p.levels[0].outBlack = 20;
            p.levels[0].outWhite = 220;
            QCOMPARE(run(p, 0, 255, 128), QColor(20, 220, int(std::lround(20 + 200 * 128 / 255.0))));
            // отдельный канал: только красный
            p.levels[0] = {};
            p.levels[1].inWhite = 128;
            QCOMPARE(run(p, 64, 64, 64), QColor(128, 64, 64));
            // канал и общий вместе: сначала канал, потом общий
            p.levels[0].outWhite = 128;
            QCOMPARE(run(p, 64, 64, 64), QColor(64, 32, 32));
        }
        // кривые: линия проходит через свои точки, гладкая и без изломов; до первой и после последней точки — ровно
        {
            const auto t = Adjust::curveTable({QPointF(0, 0), QPointF(64, 40), QPointF(128, 150), QPointF(255, 255)});
            QVERIFY(std::abs(t[64] - 40) < 0.01 && std::abs(t[128] - 150) < 0.01 && t[0] == 0 && t[255] == 255);
            for (int v = 1; v < 255; ++v)
                QVERIFY2(std::abs((t[size_t(v) + 1] - t[size_t(v)]) - (t[size_t(v)] - t[size_t(v) - 1])) < 0.6, qPrintable(QString::number(v))); // наклон меняется плавно
            const auto flat = Adjust::curveTable({QPointF(40, 10), QPointF(200, 240)});
            QCOMPARE(flat[0], 10.0f);
            QCOMPARE(flat[39], 10.0f);
            QCOMPARE(flat[201], 240.0f);
            QVERIFY(std::abs(flat[120] - 125) < 0.01); // две точки — прямая
            QCOMPARE(Adjust::curveTable({})[77], 77.0f);
            const auto over = Adjust::curveTable({QPointF(0, 0), QPointF(30, 250), QPointF(60, 250), QPointF(255, 255)});
            for (float v : over)
                QVERIFY(v >= 0 && v <= 255); // линия не выходит за 0…255
            P p;
            p.type = P::Type::Curves;
            p.curves[0] = {QPointF(0, 255), QPointF(255, 0)};
            QCOMPARE(run(p, 0, 100, 255), QColor(255, 155, 0)); // перевёрнутая прямая — инверсия
            p.curves[0].clear();
            p.curves[3] = {QPointF(0, 0), QPointF(128, 200), QPointF(255, 255)};
            const QColor c = run(p, 128, 128, 128);
            QCOMPARE(c, QColor(128, 128, 200)); // только синий канал
        }
        // тон / насыщенность
        {
            P p;
            p.type = P::Type::HueSaturation;
            p.hue = 120;
            QCOMPARE(run(p, 255, 0, 0), QColor(0, 255, 0));    // красный → зелёный
            QCOMPARE(run(p, 200, 50, 50), QColor(50, 200, 50)); // самый яркий и самый тёмный каналы сохраняются
            QCOMPARE(run(p, 90, 90, 90), QColor(90, 90, 90));  // серое остаётся серым
            p.hue = -120;
            QCOMPARE(run(p, 255, 0, 0), QColor(0, 0, 255));
            p.hue = 0;
            p.saturation = -100;
            QCOMPARE(run(p, 200, 50, 50), QColor(125, 125, 125)); // обесцвечено: середина между ярким и тёмным каналом
            p.saturation = -50;
            QCOMPARE(run(p, 200, 50, 50), QColor(163, 88, 88));
            p.saturation = 100;
            const QColor s = run(p, 150, 100, 100);
            QVERIFY(s.red() > 150 && s.green() < 100 && s.green() == s.blue());
            QCOMPARE(run(p, 255, 0, 0), QColor(255, 0, 0));     // насыщеннее некуда
            p.saturation = 0;
            p.lightness = 50;
            QCOMPARE(run(p, 0, 100, 200), QColor(128, 178, 228));
            p.lightness = -50;
            QCOMPARE(run(p, 0, 100, 200), QColor(0, 50, 100));
            p.lightness = 0;
            p.colorize = true;
            p.hue = 240;
            p.saturation = 100;
            const QColor tinted = run(p, 128, 128, 128);
            QVERIFY(tinted.blue() == 255 && tinted.red() == tinted.green() && tinted.red() < 10); // синий тон на средней светлоте
            QCOMPARE(run(p, 0, 0, 0), QColor(0, 0, 0));
            QCOMPARE(run(p, 255, 255, 255), QColor(255, 255, 255));
        }
        // чёрно-белое
        {
            P p;
            p.type = P::Type::BlackWhite;
            QCOMPARE(run(p, 255, 0, 0), QColor(102, 102, 102));   // красные 40%
            QCOMPARE(run(p, 255, 255, 0), QColor(153, 153, 153)); // жёлтые 60%
            QCOMPARE(run(p, 0, 255, 0), QColor(102, 102, 102));
            QCOMPARE(run(p, 0, 255, 255), QColor(153, 153, 153));
            QCOMPARE(run(p, 0, 0, 255), QColor(51, 51, 51));      // синие 20%
            QCOMPARE(run(p, 255, 0, 255), QColor(204, 204, 204)); // пурпурные 80%
            QCOMPARE(run(p, 77, 77, 77), QColor(77, 77, 77));     // серое не меняется
            p.bwReds = 100;
            QCOMPARE(run(p, 255, 0, 0), QColor(255, 255, 255));
            QCOMPARE(run(p, 200, 100, 100), QColor(200, 200, 200));
        }
        // цветовой баланс: сдвиг в красный в средних тонах — красного больше, серое перестаёт быть серым; чёрное и белое почти не трогает
        {
            P p;
            p.type = P::Type::ColorBalance;
            p.balance[1] = {60, 0, 0};
            const QColor mid = run(p, 128, 128, 128);
            QVERIFY(mid.red() > mid.green() + 20 && mid.green() == mid.blue());
            QCOMPARE(mid, QColor(146, 109, 109)); // как в Photoshop: красный поднят, зелёный и синий опущены поровну
            QCOMPARE(run(p, 0, 0, 0), QColor(0, 0, 0));
            QCOMPARE(run(p, 255, 255, 255), QColor(255, 255, 255));
            p.preserveLuminosity = false;
            const QColor raw = run(p, 128, 128, 128);
            QVERIFY(raw.red() > 128 && raw.green() == 128 && raw.blue() == 128);
            p.balance[1] = {0, 0, -60}; // к жёлтому: синего меньше
            QVERIFY(run(p, 128, 128, 128).blue() < 128);
        }
        // яркость / контраст: края на месте; яркость поднимает середину, контраст разводит светлое и тёмное
        {
            P p;
            p.type = P::Type::BrightnessContrast;
            p.brightness = 60;
            QCOMPARE(run(p, 0, 0, 0), QColor(0, 0, 0));
            QCOMPARE(run(p, 255, 255, 255), QColor(255, 255, 255));
            QVERIFY(run(p, 128, 128, 128).red() > 140);
            p.brightness = -60;
            QVERIFY(run(p, 128, 128, 128).red() < 116);
            p.brightness = 0;
            p.contrast = 80;
            QVERIFY(run(p, 64, 64, 64).red() < 50 && run(p, 192, 192, 192).red() > 205);
            QVERIFY(std::abs(run(p, 128, 128, 128).red() - 128) <= 1);
            p.contrast = -50;
            QVERIFY(run(p, 64, 64, 64).red() > 70 && run(p, 192, 192, 192).red() < 185);
        }
    }

    // ---- Корректирующие слои против Photoshop: образцы сняты в Photoshop 2020 (tools/photoshop_adj_check.jsx) ----
    // Картинка none.png — все цвета сеткой 33×33×33; остальные — она же после одной коррекции в Photoshop.
    void adjustLikePhotoshop() {
        using P = Adjust::Params;
        const QString dir = QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/photoshop_adjust/");
        const QImage src = QImage(dir + "none.png").convertToFormat(QImage::Format_RGBA8888);
        QVERIFY(!src.isNull());
        struct Sample { QString name; P p; int tolerance; };
        QList<Sample> samples;
        auto add = [&](const QString &name, int tolerance, const std::function<void(P &)> &set) {
            P p;
            set(p);
            samples.append({name, p, tolerance});
        };
        auto lv = [](P &p, int ch, int inB, int inW, double g, int outB, int outW) {
            p.type = P::Type::Levels;
            p.levels[size_t(ch)] = {inB, inW, g, outB, outW};
        };
        auto hs = [](P &p, double h, double s, double l, bool colorize) {
            p.type = P::Type::HueSaturation;
            p.hue = h;
            p.saturation = s;
            p.lightness = l;
            p.colorize = colorize;
        };
        auto cb = [](P &p, std::array<double, 3> sh, std::array<double, 3> md, std::array<double, 3> hl, bool keep) {
            p.type = P::Type::ColorBalance;
            p.balance = {sh, md, hl};
            p.preserveLuminosity = keep;
        };
        auto bw = [](P &p, double r, double y, double g, double c, double b, double m) {
            p.type = P::Type::BlackWhite;
            p.bwReds = r;
            p.bwYellows = y;
            p.bwGreens = g;
            p.bwCyans = c;
            p.bwBlues = b;
            p.bwMagentas = m;
        };
        auto bc = [](P &p, double b, double c) {
            p.type = P::Type::BrightnessContrast;
            p.brightness = b;
            p.contrast = c;
        };
        const int T = kAdjustTolerance;
        add("inv", 0, [](P &p) { p.type = P::Type::Invert; });
        add("lv1", T, [&](P &p) { lv(p, 0, 30, 200, 1.2, 0, 255); });
        add("lv2", T, [&](P &p) { lv(p, 0, 0, 255, 1.0, 20, 220); });
        add("lv3", T, [&](P &p) { lv(p, 0, 0, 255, 1.0, 0, 128); lv(p, 1, 0, 128, 1.0, 0, 255); });
        add("lv4", T, [&](P &p) { lv(p, 0, 0, 255, 2.0, 0, 255); });
        add("lv5", T, [&](P &p) { lv(p, 0, 0, 255, 0.5, 0, 255); });
        add("cv1", T, [](P &p) { p.type = P::Type::Curves; p.curves[0] = {QPointF(0, 0), QPointF(70, 40), QPointF(180, 215), QPointF(255, 255)}; });
        add("cv2", T, [](P &p) { p.type = P::Type::Curves; p.curves[0] = {QPointF(0, 0), QPointF(128, 90), QPointF(255, 255)}; p.curves[3] = {QPointF(0, 0), QPointF(128, 200), QPointF(255, 255)}; });
        add("cv3", T, [](P &p) { p.type = P::Type::Curves; p.curves[0] = {QPointF(40, 10), QPointF(200, 240)}; });
        add("cv4", T, [](P &p) { p.type = P::Type::Curves; p.curves[0] = {QPointF(0, 0), QPointF(30, 250), QPointF(60, 250), QPointF(255, 255)}; });
        add("hs1", T, [&](P &p) { hs(p, 60, 0, 0, false); });
        add("hs2", T, [&](P &p) { hs(p, -120, 0, 0, false); });
        add("hs3", 2, [&](P &p) { hs(p, 0, 50, 0, false); });
        add("hs4", T, [&](P &p) { hs(p, 0, -50, 0, false); });
        add("hs5", T, [&](P &p) { hs(p, 0, 0, 40, false); });
        add("hs6", T, [&](P &p) { hs(p, 0, 0, -40, false); });
        add("hs7", 4, [&](P &p) { hs(p, 30, 20, 10, false); });
        add("hs8", T, [&](P &p) { hs(p, 240, 50, 0, true); });
        add("hs9", 2, [&](P &p) { hs(p, 0, 100, 0, false); });
        add("hs10", T, [&](P &p) { hs(p, 0, -100, 0, false); });
        add("hs11", T, [&](P &p) { hs(p, 30, 25, 20, true); });
        add("cb1", T, [&](P &p) { cb(p, {0, 0, 0}, {60, 0, 0}, {0, 0, 0}, true); });
        add("cb2", T, [&](P &p) { cb(p, {-30, 0, 40}, {0, 0, 0}, {40, 0, -30}, true); });
        add("cb3", T, [&](P &p) { cb(p, {0, 0, 0}, {60, 0, 0}, {0, 0, 0}, false); });
        add("cb4", T, [&](P &p) { cb(p, {0, 0, 0}, {0, -50, 0}, {0, 0, 0}, true); });
        add("cb5", T, [&](P &p) { cb(p, {100, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("cb6", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {100, 0, 0}, false); });
        add("cb7", T, [&](P &p) { cb(p, {0, 0, 0}, {100, 0, 0}, {0, 0, 0}, false); });
        add("bw1", T, [&](P &p) { bw(p, 40, 60, 40, 60, 20, 80); });
        add("bw2", T, [&](P &p) { bw(p, 100, 60, 40, 60, 20, 80); });
        add("bw3", T, [&](P &p) { bw(p, -50, 120, 10, 200, -100, 300); });
        add("bc1", T, [&](P &p) { bc(p, 40, 0); });
        add("bc2", T, [&](P &p) { bc(p, -60, 0); });
        add("bc3", T, [&](P &p) { bc(p, 0, 50); });
        add("bc4", T, [&](P &p) { bc(p, 0, -30); });
        add("bc5", T, [&](P &p) { bc(p, 40, 50); });
        add("bc6", T, [&](P &p) { bc(p, 150, 0); });
        add("bc7", 2, [&](P &p) { bc(p, 0, 100); });
        add("bc8", T, [&](P &p) { bc(p, -150, 0); });
        add("bc9", T, [&](P &p) { bc(p, 0, -50); });
        add("bc10", T, [&](P &p) { bc(p, 100, 0); });
        add("g0", T, [&](P &p) { lv(p, 0, 0, 255, 1.5, 0, 255); });
        add("g1", T, [&](P &p) { lv(p, 0, 0, 255, 3.0, 0, 255); });
        add("g2", T, [&](P &p) { lv(p, 0, 0, 255, 5.0, 0, 255); });
        add("g3", T, [&](P &p) { lv(p, 0, 0, 255, 9.99, 0, 255); });
        add("g4", T, [&](P &p) { lv(p, 0, 0, 255, 0.25, 0, 255); });
        add("g5", T, [&](P &p) { lv(p, 0, 0, 255, 0.1, 0, 255); });
        add("g6", T, [&](P &p) { lv(p, 0, 0, 255, 1.1, 0, 255); });
        add("g7", T, [&](P &p) { lv(p, 0, 0, 255, 2.5, 0, 255); });
        add("g8", T, [&](P &p) { lv(p, 0, 50, 200, 2.0, 0, 255); });
        add("g9", T, [&](P &p) { lv(p, 0, 50, 200, 3.0, 20, 220); });
        add("csn100", T, [&](P &p) { cb(p, {-100, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("csn75", T, [&](P &p) { cb(p, {-75, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("csn50", T, [&](P &p) { cb(p, {-50, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("csn25", T, [&](P &p) { cb(p, {-25, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("cs25", T, [&](P &p) { cb(p, {25, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("cs50", T, [&](P &p) { cb(p, {50, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("cs75", T, [&](P &p) { cb(p, {75, 0, 0}, {0, 0, 0}, {0, 0, 0}, false); });
        add("cmn100", T, [&](P &p) { cb(p, {0, 0, 0}, {-100, 0, 0}, {0, 0, 0}, false); });
        add("cmn75", T, [&](P &p) { cb(p, {0, 0, 0}, {-75, 0, 0}, {0, 0, 0}, false); });
        add("cmn50", T, [&](P &p) { cb(p, {0, 0, 0}, {-50, 0, 0}, {0, 0, 0}, false); });
        add("cmn25", T, [&](P &p) { cb(p, {0, 0, 0}, {-25, 0, 0}, {0, 0, 0}, false); });
        add("cm25", T, [&](P &p) { cb(p, {0, 0, 0}, {25, 0, 0}, {0, 0, 0}, false); });
        add("cm50", T, [&](P &p) { cb(p, {0, 0, 0}, {50, 0, 0}, {0, 0, 0}, false); });
        add("cm75", T, [&](P &p) { cb(p, {0, 0, 0}, {75, 0, 0}, {0, 0, 0}, false); });
        add("chn100", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {-100, 0, 0}, false); });
        add("chn75", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {-75, 0, 0}, false); });
        add("chn50", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {-50, 0, 0}, false); });
        add("chn25", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {-25, 0, 0}, false); });
        add("ch25", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {25, 0, 0}, false); });
        add("ch50", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {50, 0, 0}, false); });
        add("ch75", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {75, 0, 0}, false); });
        add("cx1", T, [&](P &p) { cb(p, {50, 0, 0}, {50, 0, 0}, {0, 0, 0}, false); });
        add("cx2", 2, [&](P &p) { cb(p, {0, 0, 0}, {50, 0, 0}, {50, 0, 0}, false); });
        add("cx3", T, [&](P &p) { cb(p, {-50, 0, 0}, {0, 0, 0}, {50, 0, 0}, false); });
        add("cx4", T, [&](P &p) { cb(p, {40, 0, 0}, {-60, 0, 0}, {80, 0, 0}, false); });
        add("cx5", T, [&](P &p) { cb(p, {0, 30, -70}, {20, -40, 60}, {-10, 50, 0}, false); });
        add("cx6", T, [&](P &p) { cb(p, {0, 30, -70}, {20, -40, 60}, {-10, 50, 0}, true); });
        add("cx7", T, [&](P &p) { cb(p, {100, 0, 0}, {0, 0, 0}, {0, 0, 0}, true); });
        add("cx8", T, [&](P &p) { cb(p, {0, 0, 0}, {0, 0, 0}, {0, 0, 100}, true); });
        add("bn100", T, [&](P &p) { bc(p, -100, 0); });
        add("bn50", T, [&](P &p) { bc(p, -50, 0); });
        add("bn25", T, [&](P &p) { bc(p, -25, 0); });
        add("b25", T, [&](P &p) { bc(p, 25, 0); });
        add("b50", T, [&](P &p) { bc(p, 50, 0); });
        add("b75", T, [&](P &p) { bc(p, 75, 0); });
        add("kn25", T, [&](P &p) { bc(p, 0, -25); });
        add("k25", T, [&](P &p) { bc(p, 0, 25); });
        add("k75", T, [&](P &p) { bc(p, 0, 75); });
        add("bk0", T, [&](P &p) { bc(p, -50, 50); });
        add("bk1", T, [&](P &p) { bc(p, 50, -50); });
        add("bk2", 2, [&](P &p) { bc(p, 100, 100); });
        add("bk3", T, [&](P &p) { bc(p, -100, -50); });
        add("bk4", T, [&](P &p) { bc(p, 25, 25); });
        add("h1", 3, [&](P &p) { hs(p, 30, 0, 10, false); });
        add("h2", 3, [&](P &p) { hs(p, 0, 20, 10, false); });
        add("h3", 3, [&](P &p) { hs(p, 30, 20, 0, false); });
        add("h4", 2, [&](P &p) { hs(p, 0, -30, -20, false); });
        add("h5", T, [&](P &p) { hs(p, 180, 0, 0, false); });
        add("h6", 2, [&](P &p) { hs(p, 0, 20, 0, false); });
        add("h7", 3, [&](P &p) { hs(p, -45, 60, -25, false); });
        add("p5", T, [&](P &p) { bc(p, 5, 0); });
        add("p10", T, [&](P &p) { bc(p, 10, 0); });
        add("p15", T, [&](P &p) { bc(p, 15, 0); });
        add("p20", T, [&](P &p) { bc(p, 20, 0); });
        add("p30", T, [&](P &p) { bc(p, 30, 0); });
        add("p60", T, [&](P &p) { bc(p, 60, 0); });
        add("p90", T, [&](P &p) { bc(p, 90, 0); });
        add("p110", T, [&](P &p) { bc(p, 110, 0); });
        add("p120", T, [&](P &p) { bc(p, 120, 0); });
        add("p125", T, [&](P &p) { bc(p, 125, 0); });
        add("p135", T, [&](P &p) { bc(p, 135, 0); });
        add("p140", T, [&](P &p) { bc(p, 140, 0); });
        add("pn5", T, [&](P &p) { bc(p, -5, 0); });
        add("pn10", T, [&](P &p) { bc(p, -10, 0); });
        add("pn15", T, [&](P &p) { bc(p, -15, 0); });
        add("pn20", T, [&](P &p) { bc(p, -20, 0); });
        add("pn30", T, [&](P &p) { bc(p, -30, 0); });
        add("pn40", T, [&](P &p) { bc(p, -40, 0); });
        add("pn75", T, [&](P &p) { bc(p, -75, 0); });
        add("pn90", T, [&](P &p) { bc(p, -90, 0); });
        add("pn110", T, [&](P &p) { bc(p, -110, 0); });
        add("pn125", T, [&](P &p) { bc(p, -125, 0); });
        add("pn140", T, [&](P &p) { bc(p, -140, 0); });
        add("q10", T, [&](P &p) { bc(p, 0, 10); });
        add("qn10", T, [&](P &p) { bc(p, 0, -10); });
        add("q90", 2, [&](P &p) { bc(p, 0, 90); });
        add("qn40", T, [&](P &p) { bc(p, 0, -40); });
        add("q5", T, [&](P &p) { bc(p, 0, 5); });
        add("qn5", T, [&](P &p) { bc(p, 0, -5); });
        add("pq0", T, [&](P &p) { bc(p, 20, -20); });
        add("pq1", T, [&](P &p) { bc(p, -20, 20); });
        add("pq2", T, [&](P &p) { bc(p, 75, 25); });
        add("pq3", T, [&](P &p) { bc(p, -75, -25); });
        add("pq4", 2, [&](P &p) { bc(p, 120, 80); });
        add("pq5", 2, [&](P &p) { bc(p, 10, 100); });
        QStringList report, bad;
        const QString dump = qEnvironmentVariable("TB_ADJ_DUMP");
        for (const Sample &sm : samples) {
            const QImage want = QImage(dir + sm.name + ".png").convertToFormat(QImage::Format_RGBA8888);
            QVERIFY2(want.size() == src.size(), qPrintable(sm.name));
            const Adjust::Applier ap(sm.p);
            int worst = 0;
            qint64 sum = 0, over1 = 0;
            QColor worstIn, worstWant, worstGot;
            QImage got(src.size(), QImage::Format_RGBA8888);
            for (int y = 0; y < src.height(); ++y) {
                const uchar *s = src.constScanLine(y), *w = want.constScanLine(y);
                uchar *g = got.scanLine(y);
                for (int x = 0; x < src.width(); ++x, s += 4, w += 4, g += 4) {
                    const Blend::Rgb c = ap.apply({s[0] / 255.0f, s[1] / 255.0f, s[2] / 255.0f});
                    const int out[3] = {int(std::lround(c.r * 255)), int(std::lround(c.g * 255)), int(std::lround(c.b * 255))};
                    g[3] = 255;
                    int dmax = 0;
                    for (int k = 0; k < 3; ++k) {
                        g[k] = uchar(out[k]);
                        const int d = std::abs(out[k] - int(w[k]));
                        sum += d;
                        dmax = std::max(dmax, d);
                    }
                    over1 += dmax > 1;
                    if (dmax > worst) {
                        worst = dmax;
                        worstIn = QColor(s[0], s[1], s[2]);
                        worstWant = QColor(w[0], w[1], w[2]);
                        worstGot = QColor(out[0], out[1], out[2]);
                    }
                }
            }
            if (!dump.isEmpty())
                got.save(dump + "/" + sm.name + ".png");
            const double mean = double(sum) / (double(src.width()) * src.height() * 3);
            const QString line = QString("%1: до %2, в среднем %3, точек с отличием больше 1 — %4%").arg(sm.name).arg(worst).arg(mean, 0, 'f', 2).arg(100.0 * double(over1) / (src.width() * src.height()), 0, 'f', 1);
            report << line;
            if (worst > sm.tolerance)
                bad << QString("%1 (цвет %2 %3 %4: Photoshop %5 %6 %7, у нас %8 %9 %10)").arg(line).arg(worstIn.red()).arg(worstIn.green()).arg(worstIn.blue())
                           .arg(worstWant.red()).arg(worstWant.green()).arg(worstWant.blue()).arg(worstGot.red()).arg(worstGot.green()).arg(worstGot.blue());
        }
        qInfo().noquote() << "Отличие от Photoshop 2020 (из 255):\n   " + report.join("\n   ");
        QVERIFY2(bad.isEmpty(), qPrintable("\n" + bad.join("\n")));
    }

    // ---- Корректирующий слой в сборке страницы: всё, что ниже; маска; непрозрачность; обтравка; группа; наложение ----
    void adjustLayers() {
        const QSize page(60, 40);
        auto adj = [](const QString &id, Adjust::Params::Type type) {
            Layer l;
            l.kind = Layer::Kind::Adjustment;
            l.id = id;
            l.adjust.type = type;
            return l;
        };
        const Layer bg = raster("bg", solid(60, 40, QColor(200, 100, 0)));
        const Layer box = raster("box", solid(20, 20, QColor(0, 0, 255)), QPoint(10, 10));
        const Layer top = raster("top", solid(10, 10, QColor(10, 20, 30)), QPoint(45, 5));
        Layer inv = adj("inv", Adjust::Params::Type::Invert);
        // всё, что ниже, перекрашено; то, что выше, — нет
        QImage img = Compositor::flatten({bg, box, inv, top}, page);
        NEAR(at(img, 2, 2), 55, 155, 255, 255);
        NEAR(at(img, 15, 15), 255, 255, 0, 255);
        NEAR(at(img, 50, 10), 10, 20, 30, 255);
        // пустое место под слоем остаётся пустым
        img = Compositor::flatten({box, inv}, page);
        QCOMPARE(at(img, 2, 2).alpha(), 0);
        NEAR(at(img, 15, 15), 255, 255, 0, 255);
        // полупрозрачное остаётся таким же полупрозрачным
        Layer half = raster("half", solid(60, 40, QColor(200, 100, 0, 128)));
        img = Compositor::flatten({half, inv}, page);
        NEAR(at(img, 5, 5), 55, 155, 255, 128);
        // непрозрачность 50% — половина пути
        inv.opacity = 0.5f;
        img = Compositor::flatten({bg, inv}, page);
        NEAR(at(img, 2, 2), 128, 128, 128, 255);
        inv.opacity = 1.0f;
        // маска: белое — коррекция есть, чёрное — нет, вне маски — по её настройке
        inv.mask = QImage(30, 40, QImage::Format_Grayscale8);
        inv.mask.fill(255);
        inv.maskOutside = 0;
        img = Compositor::flatten({bg, inv}, page);
        NEAR(at(img, 5, 5), 55, 155, 255, 255);
        NEAR(at(img, 40, 5), 200, 100, 0, 255);
        inv.mask = QImage();
        // обтравка: перекрашен только слой под ним
        inv.clip = true;
        img = Compositor::flatten({bg, box, inv}, page);
        NEAR(at(img, 2, 2), 200, 100, 0, 255);
        NEAR(at(img, 15, 15), 255, 255, 0, 255);
        inv.clip = false;
        // внутри обычной группы — только слои группы; внутри сквозной — и то, что под группой
        Layer g;
        g.kind = Layer::Kind::Group;
        g.id = "g";
        g.children = {box, inv};
        g.passThrough = false;
        img = Compositor::flatten({bg, g}, page);
        NEAR(at(img, 2, 2), 200, 100, 0, 255);
        NEAR(at(img, 15, 15), 255, 255, 0, 255);
        g.passThrough = true;
        img = Compositor::flatten({bg, g}, page);
        NEAR(at(img, 2, 2), 55, 155, 255, 255);
        NEAR(at(img, 15, 15), 255, 255, 0, 255);
        // наложение: как у слоя с перекрашенной копией нижнего. Инверсия с «Умножением»: цвет × (1 − цвет)
        inv.blend = Mode::Multiply;
        img = Compositor::flatten({bg, inv}, page);
        NEAR(at(img, 2, 2), int(std::lround(200 * 55 / 255.0)), int(std::lround(100 * 155 / 255.0)), 0, 255);
        inv.blend = Mode::Normal;
        // спрятанный корректирующий слой ничего не делает
        inv.visible = false;
        QCOMPARE(Compositor::flatten({bg, inv}, page), Compositor::flatten({bg}, page));
        inv.visible = true;
        // два слоя подряд: инверсия дважды — как было
        Layer inv2 = inv;
        inv2.id = "inv2";
        QCOMPARE(Compositor::flatten({bg, box, inv, inv2}, page), Compositor::flatten({bg, box}, page));
        // уровни на всю страницу — то же, что посчитать каждую точку отдельно
        Layer lv = adj("lv", Adjust::Params::Type::Levels);
        lv.adjust.levels[0].inBlack = 40;
        lv.adjust.levels[0].inWhite = 210;
        lv.adjust.levels[0].gamma = 1.4;
        img = Compositor::flatten({bg, box, lv}, page);
        const Adjust::Applier ap(lv.adjust);
        const Blend::Rgb want = ap.apply({200 / 255.0f, 100 / 255.0f, 0});
        NEAR(at(img, 2, 2), int(std::lround(want.r * 255)), int(std::lround(want.g * 255)), int(std::lround(want.b * 255)), 255);
        // Проект: корректирующие слои со всеми настройками сохраняются и читаются без потерь
        {
            using P = Adjust::Params;
            std::vector<Layer> stack{bg, box};
            int n = 0;
            for (P::Type type : {P::Type::Levels, P::Type::Curves, P::Type::HueSaturation, P::Type::ColorBalance, P::Type::BlackWhite, P::Type::Invert, P::Type::BrightnessContrast}) {
                Layer a = adj(QString("a%1").arg(++n), type);
                a.name = QString("Коррекция %1").arg(n);
                a.opacity = 0.5f + 0.05f * n;
                a.blend = n == 3 ? Mode::Overlay : Mode::Normal;
                a.clip = n == 5;
                P &p = a.adjust;
                for (size_t c = 0; c < 4; ++c) {
                    p.levels[c] = {3 + int(c) + n, 250 - int(c) - n, 0.8 + 0.1 * double(c) + 0.01 * n, 5 + int(c), 240 + int(c)};
                    p.curves[c] = {QPointF(0, c * 3.5), QPointF(100.25 + n, 120 - double(c)), QPointF(255, 250 - n)};
                }
                p.hue = 12.5 * n;
                p.saturation = -7.25 * n;
                p.lightness = 3.5 * n;
                p.colorize = n % 2 == 1;
                p.balance = {{{1.0 * n, -2.0 * n, 3.0 * n}, {-4.0 * n, 5.0 * n, -6.0 * n}, {7.0 * n, -8.0 * n, 9.0 * n}}};
                p.preserveLuminosity = n % 2 == 0;
                p.bwReds = 10 + n;
                p.bwYellows = 20 + n;
                p.bwGreens = 30 + n;
                p.bwCyans = 40 + n;
                p.bwBlues = 50 + n;
                p.bwMagentas = 60 + n;
                p.brightness = -20.5 + 9 * n;
                p.contrast = 30.5 - 8 * n;
                if (n == 2) {
                    a.mask = QImage(20, 15, QImage::Format_Grayscale8);
                    a.mask.fill(90);
                    a.maskPos = QPoint(5, 5);
                    a.maskOutside = 200;
                }
                stack.push_back(a);
            }
            QTemporaryDir dir;
            PageDoc::Doc doc;
            doc.size = page;
            doc.layers = stack;
            {
                Project p;
                QVERIFY(p.open(dir.path()));
                QVERIFY(PageDoc::save(p, "page-1", doc));
            }
            Project p;
            QVERIFY(p.open(dir.path()));
            PageDoc::Doc got;
            QString err;
            QVERIFY2(PageDoc::load(p, "page-1", got, &err), qPrintable(err));
            QCOMPARE(got.layers.size(), stack.size());
            for (size_t i = 2; i < stack.size(); ++i) {
                QCOMPARE(got.layers[i].kind, Layer::Kind::Adjustment);
                QCOMPARE(got.layers[i].name, stack[i].name);
                QCOMPARE(got.layers[i].clip, stack[i].clip);
                QVERIFY2(Adjust::fingerprint(got.layers[i].adjust) == Adjust::fingerprint(stack[i].adjust), qPrintable(QString("коррекция %1 прочитана не так, как записана").arg(i - 1)));
            }
            QCOMPARE(Compositor::flatten(got.layers, page), Compositor::flatten(stack, page)); // страница после чтения — точка в точку
            // коррекция, которой эта версия не знает: слой остаётся, но выключен; остальное читается
            QByteArray json = p.doc("page-1");
            QVERIFY(json.contains("\"type\":\"invert\""));
            json.replace("\"type\":\"invert\"", "\"type\":\"из будущего\"");
            QVERIFY(p.setDoc("page-1", json));
            QVERIFY2(PageDoc::load(p, "page-1", got, &err), qPrintable(err));
            QCOMPARE(got.layers.size(), stack.size());
            QVERIFY(!got.layers[7].visible && got.layers[6].visible);
        }
        // скорость: страница 1200×1800, один корректирующий слой
        const QSize big(1200, 1800);
        QImage noise(big, QImage::Format_RGBA8888);
        for (int y = 0; y < big.height(); ++y) {
            uchar *row = noise.scanLine(y);
            for (int x = 0; x < big.width(); ++x) {
                row[x * 4] = uchar(x * 7 + y);
                row[x * 4 + 1] = uchar(y * 5);
                row[x * 4 + 2] = uchar(x + y * 3);
                row[x * 4 + 3] = 255;
            }
        }
        const Layer bigBg = raster("big", noise);
        QElapsedTimer timer;
        timer.start();
        Compositor::flatten({bigBg}, big);
        const qint64 plain = timer.elapsed();
        QStringList times;
        for (auto type : {Adjust::Params::Type::Levels, Adjust::Params::Type::HueSaturation, Adjust::Params::Type::ColorBalance, Adjust::Params::Type::BlackWhite}) {
            Layer a = adj("a", type);
            a.adjust.hue = 40;
            a.adjust.saturation = 20;
            a.adjust.balance[1] = {30, -10, 5};
            timer.start();
            Compositor::flatten({bigBg, a}, big);
            times << QString::number(timer.elapsed() - plain);
        }
        qInfo().noquote() << QString("страница 1200×1800 без коррекции: %1 мс; корректирующий слой добавляет (уровни, тон/насыщенность, баланс, чёрно-белое): %2 мс").arg(plain).arg(times.join(", "));
    }

    // Картинка «корректирующие слои» для показа (только у разработчика)
    void adjustDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO");
        if (outDir.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QSize page(300, 170);
        QImage pic(page, QImage::Format_RGBA8888);
        {
            QPainter p(&pic);
            QLinearGradient sky(0, 0, 0, 170);
            sky.setColorAt(0, QColor(70, 130, 220));
            sky.setColorAt(0.6, QColor(250, 200, 150));
            sky.setColorAt(1, QColor(60, 110, 60));
            p.fillRect(pic.rect(), sky);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 235, 120));
            p.drawEllipse(QPointF(230, 45), 24, 24);
            const QColor houses[] = {QColor(200, 60, 50), QColor(240, 240, 235), QColor(60, 60, 70), QColor(230, 150, 40), QColor(120, 70, 160)};
            for (int i = 0; i < 5; ++i) {
                p.setBrush(houses[i]);
                p.drawRect(15 + i * 55, 90 - (i % 3) * 14, 44, 60 + (i % 3) * 14);
            }
            QLinearGradient gray(0, 0, 300, 0);
            gray.setColorAt(0, Qt::black);
            gray.setColorAt(1, Qt::white);
            p.fillRect(0, 156, 300, 14, gray);
        }
        const Layer bg = raster("bg", pic);
        using P = Adjust::Params;
        auto save = [&](int n, const P &params, bool halfMask = false) {
            Layer a;
            a.kind = Layer::Kind::Adjustment;
            a.id = "a";
            a.adjust = params;
            if (halfMask) {
                a.mask = QImage(150, 170, QImage::Format_Grayscale8);
                a.mask.fill(255);
                a.maskPos = QPoint(150, 0);
                a.maskOutside = 0;
            }
            Compositor::flatten({bg, a}, page).save(QString("%1/ad_%2.png").arg(outDir).arg(n));
        };
        pic.save(outDir + "/ad_0.png");
        P p;
        p.type = P::Type::Levels;
        p.levels[0].inBlack = 30;
        p.levels[0].inWhite = 200;
        p.levels[0].gamma = 1.2;
        save(1, p);
        p = P();
        p.type = P::Type::Curves;
        p.curves[0] = {QPointF(0, 0), QPointF(70, 40), QPointF(180, 215), QPointF(255, 255)};
        save(2, p);
        p = P();
        p.type = P::Type::HueSaturation;
        p.hue = 60;
        p.saturation = 30;
        save(3, p);
        p = P();
        p.type = P::Type::ColorBalance;
        p.balance[0] = {-30, 0, 40};
        p.balance[2] = {40, 0, -30};
        save(4, p);
        p = P();
        p.type = P::Type::BlackWhite;
        save(5, p);
        p = P();
        p.type = P::Type::Invert;
        save(6, p);
        p = P();
        p.type = P::Type::BrightnessContrast;
        p.brightness = 40;
        p.contrast = 50;
        save(7, p);
        p = P();
        p.type = P::Type::BlackWhite;
        save(8, p, true);
    }

    // ---- Острые углы обводки ----
    void effectsMiter() {
        using E = Effects::Effect;
        auto ringOf = [](const QImage &img, const E &e) {
            Effects::Style st;
            st.effects << e;
            for (const Effects::Piece &p : Effects::render(img, QPoint(0, 0), st))
                if (p.what == "stroke")
                    return p;
            return Effects::Piece();
        };
        auto alphaAt = [](const Effects::Piece &p, int x, int y) {
            const QPoint q = QPoint(x, y) - p.pos;
            return q.x() < 0 || q.y() < 0 || q.x() >= p.image.width() || q.y() >= p.image.height() ? 0 : int(p.image.constScanLine(q.y())[q.x() * 4 + 3]);
        };
        auto mass = [](const QImage &i) {
            double sum = 0;
            for (int y = 0; y < i.height(); ++y)
                for (int x = 0; x < i.width(); ++x)
                    sum += i.constScanLine(y)[x * 4 + 3] / 255.0;
            return sum;
        };
        // квадрат 60×60 (от 20 до 80), обводка 8 снаружи
        QImage sq(100, 100, QImage::Format_RGBA8888);
        sq.fill(Qt::transparent);
        {
            QPainter p(&sq);
            p.fillRect(20, 20, 60, 60, QColor(200, 30, 30));
        }
        E e;
        e.type = E::Type::Stroke;
        e.size = 8;
        const Effects::Piece round = ringOf(sq, e);
        e.miter = true;
        const Effects::Piece sharp = ringOf(sq, e);
        // в углу: у скруглённой обводки точка в 9,9 от угла пустая, у острой — закрашена; угол доходит до самого конца
        QCOMPARE(alphaAt(round, 87, 87), 0);
        QCOMPARE(alphaAt(sharp, 86, 86), 255);
        QVERIFY(alphaAt(sharp, 87, 87) > 120);
        QCOMPARE(alphaAt(sharp, 89, 89), 0);
        QCOMPARE(alphaAt(sharp, 85, 50), 255); // по сторонам — те же 8 точек
        QCOMPARE(alphaAt(sharp, 89, 50), 0);
        QCOMPARE(alphaAt(sharp, 50, 50), 0);
        const double want = 76.0 * 76 - 60.0 * 60, got = mass(sharp.image), gotRound = mass(round.image);
        qInfo().noquote() << QString("обводка квадрата: острые углы %1 (по формуле %2), скруглённые %3 (по формуле %4)").arg(got, 0, 'f', 0).arg(want, 0, 'f', 0).arg(gotRound, 0, 'f', 0)
                                 .arg(4 * 60 * 8 + 3.14159265 * 64, 0, 'f', 0);
        QVERIFY2(std::abs(got - want) < 0.015 * want, qPrintable(QString("%1 против %2").arg(got).arg(want)));
        // у круга углов нет: острая и скруглённая обводки совпадают по площади
        QImage circle(120, 120, QImage::Format_RGBA8888);
        circle.fill(Qt::transparent);
        {
            QPainter p(&circle);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::black);
            p.drawEllipse(QPointF(60, 60), 40, 40);
        }
        e.size = 6;
        e.miter = false;
        const double cr = mass(ringOf(circle, e).image);
        e.miter = true;
        const double cs = mass(ringOf(circle, e).image);
        QVERIFY2(std::abs(cr - cs) < 0.015 * cr, qPrintable(QString("круг: скруглённая %1, острая %2").arg(cr).arg(cs)));
        // обводка внутри и по центру с острыми углами: площади по формуле (у квадрата внутренняя — 60² − 44²)
        e.size = 8;
        e.position = E::Position::Inside;
        const double in = mass(ringOf(sq, e).image);
        QVERIFY2(std::abs(in - (3600.0 - 44 * 44)) < 0.015 * (3600.0 - 44 * 44), qPrintable(QString("внутри: %1").arg(in)));
        e.position = E::Position::Center;
        const double ce = mass(ringOf(sq, e).image);
        QVERIFY2(std::abs(ce - (68.0 * 68 - 52 * 52)) < 0.015 * (68.0 * 68 - 52 * 52), qPrintable(QString("по центру: %1").arg(ce)));
        // вторая обводка с острыми углами идёт сразу за первой, тоже с углами
        Effects::Style st;
        E a, b;
        a.type = b.type = E::Type::Stroke;
        a.size = 4;
        a.miter = true;
        b.size = 5;
        b.second = true;
        b.miter = true;
        st.effects << a << b;
        double second = 0;
        for (const Effects::Piece &p : Effects::render(sq, QPoint(0, 0), st))
            if (p.what == "stroke2")
                second = mass(p.image);
        QVERIFY2(std::abs(second - (78.0 * 78 - 68 * 68)) < 0.015 * (78.0 * 78 - 68 * 68), qPrintable(QString("вторая: %1").arg(second)));
    }

    // Картинка «углы обводки» для показа (только у разработчика)
    void miterDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        using E = Effects::Effect;
        int n = 0;
        for (const QString &name : {QString("impact.ttf"), QString("TwilySFX.ttf")})
            for (bool miter : {false, true}) {
                QImage back(400, 190, QImage::Format_RGBA8888);
                for (int y = 0; y < back.height(); ++y)
                    for (int x = 0; x < back.width(); ++x)
                        back.setPixelColor(x, y, ((x + y) / 16) % 2 ? QColor(96, 142, 190) : QColor(120, 164, 208));
                const QString font = fonts + "/" + name;
                const auto lay = Typeset::layoutFrame("БА-БАХ!", font, QPointF(200, 95), QSizeF(310, 110));
                QVERIFY(lay);
                Typeset::Style ts;
                ts.fill = "#ffd21f";
                const Typeset::Rendered r = Typeset::renderBubble(*lay, font, ts);
                E s1, s2;
                s1.type = s2.type = E::Type::Stroke;
                s1.size = 6;
                s1.color = QColor("#2a0a00");
                s1.miter = miter;
                s2.size = 5;
                s2.color = Qt::white;
                s2.second = true;
                s2.miter = miter;
                Effects::Style st;
                st.effects << s1 << s2;
                QElapsedTimer timer;
                timer.start();
                for (int i = 0; i < 10; ++i)
                    Effects::render(r.layer, QPoint(r.left, r.top), st);
                qInfo().noquote() << QString("%1, углы %2: две обводки за %3 мс (слой %4×%5)").arg(name, miter ? "острые" : "скруглённые").arg(timer.elapsed() / 10.0, 0, 'f', 1)
                                         .arg(r.layer.width()).arg(r.layer.height());
                Compositor::flatten({raster("bg", back), Effects::expand(raster("t", r.layer, QPoint(r.left, r.top)), st)}, back.size()).save(QString("%1/mi_%2.png").arg(outDir).arg(n++));
            }
    }

    // ---- Словарные переносы русских слов ----
    void hyphenDictionary() {
        auto cut = [](const QString &w) {
            QString out;
            const QList<int> at = Typeset::hyphenPointsDict(w);
            for (int k = 0; k < w.size(); ++k) {
                if (at.contains(k))
                    out += '-';
                out += w[k];
            }
            return out;
        };
        const QStringList words{"достопримечательности", "восхитительные", "подъезд", "разыскать", "объяснить", "невероятно", "ДОСТОПРИМЕЧАТЕЛЬНОСТИ",
                                "приключение", "безусловно", "расстояние", "майка", "большой", "сёстры", "hello", "привет", "какая", "красота"};
        QStringList shown;
        for (const QString &w : words)
            shown << cut(w);
        qInfo().noquote() << "Переносы:" << shown.join("  ");
        QCOMPARE(cut("достопримечательности"), QString("до-сто-при-ме-ча-тель-но-сти"));
        QCOMPARE(cut("ДОСТОПРИМЕЧАТЕЛЬНОСТИ"), QString("ДО-СТО-ПРИ-МЕ-ЧА-ТЕЛЬ-НО-СТИ"));
        QCOMPARE(cut("подъезд"), QString("подъ-езд"));   // твёрдый знак остаётся с приставкой
        QCOMPARE(cut("чайник"), QString("чай-ник"));     // «й» не уходит на новую строку
        QCOMPARE(cut("майка"), QString("майка"));        // «ка» — две буквы, меньше трёх не переносим
        QCOMPARE(cut("hello"), QString("hello"));        // нерусские слова не рвём
        // на строке не меньше двух букв, переносится не меньше трёх, в каждой части есть гласная, «ь ъ й ы» не начинают часть
        for (const QString &w : words)
            for (int p : Typeset::hyphenPointsDict(w)) {
                QVERIFY(p >= 2 && w.size() - p >= 3);
                QVERIFY(!QString("ьъйы").contains(w.toLower()[p]));
            }
    }

    // ---- Сдвоенные пузыри: половинки находятся, фраза делится между ними ----
    void bubbleLobes() {
        const QString font = QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf");
        auto draw = [](auto paint) {
            QImage img(420, 300, QImage::Format_Grayscale8);
            img.fill(0);
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            paint(p);
            p.end();
            Typeset::Mask m;
            m.w = img.width();
            m.h = img.height();
            m.bits.resize(size_t(m.w) * m.h);
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
            return m;
        };
        const Typeset::Mask circles = draw([](QPainter &p) { p.drawEllipse(QPointF(120, 110), 95, 90); p.drawEllipse(QPointF(280, 190), 100, 95); });
        const Typeset::Mask ellipses = draw([](QPainter &p) { p.drawEllipse(QPointF(140, 90), 125, 55); p.drawEllipse(QPointF(270, 175), 135, 60); });
        const Typeset::Mask bridge = draw([](QPainter &p) { p.drawEllipse(QPointF(90, 90), 80, 70); p.drawEllipse(QPointF(320, 210), 85, 75); p.drawRect(150, 130, 120, 30); });
        const Typeset::Mask tailed = draw([](QPainter &p) { p.drawEllipse(QPointF(210, 120), 170, 100); p.drawPolygon(QPolygonF{{180, 200}, {240, 205}, {150, 295}}); });
        const Typeset::Mask box = draw([](QPainter &p) { p.drawRect(30, 30, 360, 240); });
        const Typeset::Mask cloud = draw([](QPainter &p) {
            p.drawEllipse(QPointF(210, 150), 150, 90);
            for (int k = 0; k < 12; ++k)
                p.drawEllipse(QPointF(210 + 150 * std::cos(k * 0.5236), 150 + 90 * std::sin(k * 0.5236)), 32, 32);
        });
        QCOMPARE(int(Typeset::splitLobes(circles).size()), 2);
        QCOMPARE(int(Typeset::splitLobes(ellipses).size()), 2);
        QCOMPARE(int(Typeset::splitLobes(bridge).size()), 2);
        QCOMPARE(int(Typeset::splitLobes(tailed).size()), 1); // хвостик — не половинка
        QCOMPARE(int(Typeset::splitLobes(box).size()), 1);
        QCOMPARE(int(Typeset::splitLobes(cloud).size()), 1);  // бугорки «облака» — не половинки
        // половинки не пересекаются и вместе дают весь пузырь; первая — верхняя левая
        for (const Typeset::Mask *m : {&circles, &ellipses, &bridge}) {
            const std::vector<Typeset::Mask> lobes = Typeset::splitLobes(*m);
            for (size_t k = 0; k < m->bits.size(); ++k)
                QCOMPARE(int(lobes[0].bits[k]) + int(lobes[1].bits[k]), int(m->bits[k]));
            QVERIFY(lobes[0].at(100, 90) && lobes[1].at(300, 200));
            // фраза из двух предложений: по предложению в половинку, буквы одного размера, текст внутри своей половинки
            const QString text = "ТЫ ЭТО ВИДЕЛ? ВОТ ЭТО ДА!";
            const QList<Typeset::BubblePart> parts = Typeset::layoutBubbleParts(text, font, *m);
            QCOMPARE(int(parts.size()), 2);
            QCOMPARE(parts[0].text, QString("ТЫ ЭТО ВИДЕЛ?"));
            QCOMPARE(parts[1].text, QString("ВОТ ЭТО ДА!"));
            QCOMPARE(parts[0].layout.layout.font->size(), parts[1].layout.layout.font->size());
            for (int i = 0; i < 2; ++i) {
                QVERIFY(parts[i].layout.fits);
                const Typeset::Rendered r = Typeset::renderBubble(parts[i].layout, font, Typeset::Style());
                for (int y = 0; y < r.layer.height(); ++y)
                    for (int x = 0; x < r.layer.width(); ++x)
                        if (r.layer.constScanLine(y)[x * 4 + 3] >= 128)
                            QVERIFY(lobes[size_t(i)].at(x + r.left, y + r.top));
            }
            // одно слово не делится; то же самое при повторе
            QCOMPARE(int(Typeset::layoutBubbleParts("НЕТ", font, *m).size()), 1);
            const QList<Typeset::BubblePart> again = Typeset::layoutBubbleParts(text, font, *m);
            QCOMPARE(again[0].layout.layout.lines, parts[0].layout.layout.lines);
            // фраза со своим местом в оригинале ложится в ту половинку, где это место
            Typeset::BubbleOptions o;
            o.anchor = QPointF(300, 200);
            const auto own = Typeset::layoutBubble("ПРИВЕТ!", font, *m, o);
            QVERIFY(own && lobes[1].at(int(own->layout.center->x()), int(own->layout.center->y())));
        }
        // обычный пузырь — одна часть со всей фразой
        const QList<Typeset::BubblePart> one = Typeset::layoutBubbleParts("ТЫ ЭТО ВИДЕЛ? ВОТ ЭТО ДА!", font, tailed);
        QCOMPARE(int(one.size()), 1);
        QElapsedTimer t;
        t.start();
        for (int k = 0; k < 10; ++k)
            Typeset::splitLobes(circles);
        qInfo().noquote() << QString("Поиск половинок пузыря: %1 мс").arg(t.nsecsElapsed() / 1e7, 0, 'f', 2);
    }

    // Картинка «жирный утолщением / жирный настоящим шрифтом» для показа (только у разработчика)
    void boldDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        QImage img(430, 250, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(215, 125), 205, 115);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        const QString marked = QString("Я ЖЕ ГОВОРИЛ: ") + QChar(Typeset::kBoldOn) + "НИКОГДА" + QChar(Typeset::kBoldOff) + " НЕ ТРОГАЙ ЭТУ " + QChar(Typeset::kBoldOn) + "КНОПКУ!" + QChar(Typeset::kBoldOff);
        int n = 0;
        for (const QString &name : {QString("comic.ttf"), QString("TransbikDialog-Regular.ttf")}) {
            // тот же шрифт без жирного файла рядом — в отдельной папке
            const QString lone = QDir::tempPath() + "/tb-lone-font";
            QDir().mkpath(lone);
            QFile::remove(lone + "/" + name);
            QVERIFY(QFile::copy(fonts + "/" + name, lone + "/" + name));
            for (const QString &font : {lone + "/" + name, fonts + "/" + name}) {
                const auto lay = Typeset::layoutBubble(marked, font, m);
                QVERIFY(lay);
                Typeset::Style st;
                st.fill = "#2f0002";
                const Typeset::Rendered r = Typeset::renderBubble(*lay, font, st);
                QImage shot(m.w, m.h, QImage::Format_RGB32);
                shot.fill(QColor(150, 160, 180));
                for (int y = 0; y < m.h; ++y)
                    for (int x = 0; x < m.w; ++x)
                        if (m.at(x, y))
                            shot.setPixel(x, y, qRgb(255, 255, 255));
                QPainter p(&shot);
                p.drawImage(r.left, r.top, r.layer);
                p.end();
                shot.save(QString("%1/bold_%2.png").arg(outDir).arg(n++));
                qInfo().noquote() << name << (lay->boldPath.isEmpty() ? "утолщением" : "файлом " + QFileInfo(lay->boldPath).fileName()) << "размер" << lay->layout.font->size();
            }
        }
    }

    // Картинка «наклон: поворот картинки / буквы сразу повёрнутыми» для показа (только у разработчика)
    void tiltDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilyComic.ttf";
        const double angle = 14;
        QImage img(380, 300, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.translate(190, 150);
            p.rotate(-angle);
            p.drawEllipse(QPointF(0, 0), 175, 95);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        Typeset::BubbleOptions o;
        o.angle = angle;
        const auto lay = Typeset::layoutBubble("ЭЙ! ТЫ КУДА ЭТО СОБРАЛСЯ? А НУ СТОЙ!", font, m, o);
        QVERIFY(lay);
        Typeset::Style st;
        st.fill = "#2f0002";
        Typeset::BubbleLayout straight = *lay;
        straight.angle = 0;
        const Typeset::Rendered up = Typeset::renderBubble(straight, font, st);
        const QImage turned = Typeset::rotateLikePillow(up.layer, angle);
        const Typeset::Rendered now = Typeset::renderBubble(*lay, font, st);
        auto shot = [&](const QImage &layer, int left, int top, const QString &name) {
            QImage s(m.w, m.h, QImage::Format_RGB32);
            s.fill(QColor(150, 160, 180));
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    if (m.at(x, y))
                        s.setPixel(x, y, qRgb(255, 255, 255));
            QPainter p(&s);
            p.drawImage(left, top, layer);
            p.end();
            s.save(outDir + "/" + name);
        };
        // повёрнутая картинка ставится центром в центр блока
        shot(turned, int(std::lround(lay->layout.center->x() - turned.width() / 2.0)), int(std::lround(lay->layout.center->y() - turned.height() / 2.0)), "tilt_old.png");
        shot(now.layer, now.left, now.top, "tilt_new.png");
        qInfo() << "размер" << lay->layout.font->size();
    }

    // Картинка «волнистая черта: было / стало» для показа (только у разработчика)
    void waveDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilyComic.ttf";
        QImage img(380, 250, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(190, 125), 178, 112);
        }
        Typeset::Mask m;
        m.w = img.width();
        m.h = img.height();
        m.bits.resize(size_t(m.w) * m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
        const QString text = "АХ, КАК ЖЕ ТУТ ХОРОШО~";
        Typeset::Style st;
        st.fill = "#2f0002";
        auto shot = [&](const Typeset::Rendered &r, const QString &name) {
            QImage s(m.w, m.h, QImage::Format_RGB32);
            s.fill(QColor(150, 160, 180));
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    if (m.at(x, y))
                        s.setPixel(x, y, qRgb(255, 255, 255));
            QPainter p(&s);
            p.drawImage(r.left, r.top, r.layer);
            p.end();
            s.save(outDir + "/" + name);
        };
        const auto lay = Typeset::layoutBubble(text, font, m);
        QVERIFY(lay);
        const Typeset::Rendered now = Typeset::renderBubble(*lay, font, st);
        // старый способ — тем же размером букв, что вышел у нового
        Typeset::Geom g;
        g.cx = 190;
        g.cy = 125;
        g.w = 250;
        g.h = 150;
        g.cap = lay->layout.cap;
        shot(Typeset::render(text, font, g, st, QPoint(0, 0), &m, true), "wave_old.png");
        shot(now, "wave_new.png");
        qInfo() << "размер" << lay->layout.font->size() << "строки" << lay->layout.lines;
    }

    // Картинка «оформление текста» для показа (только у разработчика)
    void stylesDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        int n = 0;
        for (const QString &name : {QString("comic.ttf"), QString("TwilyComic.ttf")})
            for (double angle : {0.0, 10.0}) {
                QImage img(460, 300, QImage::Format_Grayscale8);
                img.fill(0);
                {
                    QPainter p(&img);
                    p.setRenderHint(QPainter::Antialiasing);
                    p.setPen(Qt::NoPen);
                    p.setBrush(Qt::white);
                    p.translate(230, 150);
                    p.rotate(-angle);
                    p.drawEllipse(QPointF(0, 0), 215, 128);
                }
                Typeset::Mask m;
                m.w = img.width();
                m.h = img.height();
                m.bits.resize(size_t(m.w) * m.h);
                for (int y = 0; y < m.h; ++y)
                    for (int x = 0; x < m.w; ++x)
                        m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
                const Typeset::Marked mk = Typeset::markStyles("ЭТО //ОЧЕНЬ// __ВАЖНО__, {s}НЕ{/s} {#d0102a}ОПАСНО{/} И **СОВСЕМ** //**ПРОСТО**//~");
                Typeset::BubbleOptions o;
                o.angle = angle;
                const QString font = fonts + "/" + name;
                const auto lay = Typeset::layoutBubble(mk.text, font, m, o);
                QVERIFY(lay);
                Typeset::Style st;
                st.fill = "#2f0002";
                st.wordColors = mk.colors;
                const Typeset::Rendered r = Typeset::renderBubble(*lay, font, st);
                QImage s2(m.w, m.h, QImage::Format_RGB32);
                s2.fill(QColor(150, 160, 180));
                for (int y = 0; y < m.h; ++y)
                    for (int x = 0; x < m.w; ++x)
                        if (m.at(x, y))
                            s2.setPixel(x, y, qRgb(255, 255, 255));
                QPainter p(&s2);
                p.drawImage(r.left, r.top, r.layer);
                p.end();
                s2.save(QString("%1/style_%2.png").arg(outDir).arg(n++));
                qInfo().noquote() << name << angle << "размер" << lay->layout.font->size();
            }
    }

    // Картинка «надпись поверх рисунка» для показа (только у разработчика)
    void frameDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilyComic.ttf";
        struct Case { QString text; QSizeF size; int align; double angle; };
        const QList<Case> cases{{"ПЯТЬ ЛЕТ СПУСТЯ, ГДЕ-ТО НА ОКРАИНЕ ГОРОДА...", QSizeF(300, 90), -1, 0},
                                {"ПЯТЬ ЛЕТ СПУСТЯ, ГДЕ-ТО НА ОКРАИНЕ ГОРОДА...", QSizeF(300, 90), 0, 0},
                                {"ПЯТЬ ЛЕТ СПУСТЯ, ГДЕ-ТО НА ОКРАИНЕ ГОРОДА...", QSizeF(300, 90), 1, 0},
                                {"БА-БАХ!", QSizeF(260, 110), 0, 18},
                                {"ТЕМ ВРЕМЕНЕМ НА ДРУГОМ КОНЦЕ СВЕТА", QSizeF(170, 150), -1, 0},
                                {"А ПОТОМ ВСЁ ВДРУГ СТИХЛО", QSizeF(280, 70), 0, -8}};
        for (int n = 0; n < cases.size(); ++n) {
            const Case &c = cases[n];
            QImage shot(380, 240, QImage::Format_RGB32);
            // «рисунок»: полосатый фон, чтобы было видно, что перевод закрывает только место оригинала
            for (int y = 0; y < shot.height(); ++y)
                for (int x = 0; x < shot.width(); ++x)
                    shot.setPixel(x, y, ((x + y) / 14) % 2 ? qRgb(232, 214, 170) : qRgb(222, 200, 150));
            const QPointF center(190, 120);
            Typeset::BubbleOptions o;
            o.angle = c.angle;
            o.stroke = 3;
            const auto lay = Typeset::layoutFrame(c.text, font, center, c.size, c.align, o);
            QVERIFY(lay);
            Typeset::Style st;
            st.fill = "#2f0002";
            st.stroke = "#ffffff";
            st.strokeW = 3;
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, st);
            QPainter p(&shot);
            p.setRenderHint(QPainter::Antialiasing);
            p.drawImage(r.left, r.top, r.layer);
            p.translate(center);
            p.rotate(-c.angle);
            p.setPen(QPen(QColor(30, 110, 220), 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(-c.size.width() / 2, -c.size.height() / 2, c.size.width(), c.size.height()));
            p.end();
            shot.save(QString("%1/frame_%2.png").arg(outDir).arg(n));
        }
    }

    // Картинка «правка отдельных букв» для показа (только у разработчика)
    void lettersDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilyComic.ttf";
        const QStringList texts{"ЭТО БЫЛО {=160%}ОЧЕНЬ{/=} ГРОМКО!",
                                "ЭТО БЫЛО {=140%,0°,0px,8°}ОЧЕНЬ{/=} ГРОМКО!",
                                "МНЕ {=115%,14°}С{/=}{=115%,-12°}Т{/=}{=115%,10°}Р{/=}{=115%,-14°}А{/=}{=115%,12°}Ш{/=}{=115%,-10°}Н{/=}{=115%,13°}О{/=}, ПОНЯТНО?",
                                "ПЛОЩАДЬ 20 М{=60%,0°,14px}2{/=}, А ЦЕНА КАК ЗА {=130%,0°,-5px}ДВОРЕЦ{/=}"};
        for (int n = 0; n < texts.size(); ++n) {
            QImage img(430, 270, QImage::Format_Grayscale8);
            img.fill(0);
            {
                QPainter p(&img);
                p.setPen(Qt::NoPen);
                p.setBrush(Qt::white);
                p.drawEllipse(QPointF(215, 135), 205, 125);
            }
            Typeset::Mask m;
            m.w = img.width();
            m.h = img.height();
            m.bits.resize(size_t(m.w) * m.h);
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    m.bits[size_t(y) * m.w + x] = img.constScanLine(y)[x] > 127;
            const Typeset::Marked mk = Typeset::markStyles(texts[n]);
            Typeset::BubbleOptions o;
            o.letterAdj = mk.letters;
            const auto lay = Typeset::layoutBubble(mk.text, font, m, o);
            QVERIFY(lay);
            Typeset::Style st;
            st.fill = "#2f0002";
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, st);
            QImage shot(m.w, m.h, QImage::Format_RGB32);
            shot.fill(QColor(150, 160, 180));
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    if (m.at(x, y))
                        shot.setPixel(x, y, qRgb(255, 255, 255));
            QPainter p(&shot);
            p.drawImage(r.left, r.top, r.layer);
            p.end();
            shot.save(QString("%1/let_%2.png").arg(outDir).arg(n));
            qInfo() << n << "размер" << lay->layout.font->size() << lay->fits;
        }
    }

    // Картинка «эффекты, шаг 1» для показа (только у разработчика)
    void effectsDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilySFX.ttf";
        using E = Effects::Effect;
        auto stroke = [](double size, QColor c, E::Position pos = E::Position::Outside, bool second = false) {
            E e;
            e.type = E::Type::Stroke;
            e.size = size;
            e.color = c;
            e.position = pos;
            e.second = second;
            return e;
        };
        auto shadow = [](double size, double dx, double dy, double opacity, double spread = 0, QColor c = Qt::black) {
            E e;
            e.type = E::Type::DropShadow;
            e.size = size;
            e.dx = dx;
            e.dy = dy;
            e.opacity = opacity;
            e.spread = spread;
            e.color = c;
            return e;
        };
        auto glow = [](double size, QColor c, double opacity = 1, double spread = 0) {
            E e;
            e.type = E::Type::OuterGlow;
            e.size = size;
            e.color = c;
            e.opacity = opacity;
            e.spread = spread;
            return e;
        };
        auto overlay = [](QColor c) {
            E e;
            e.type = E::Type::ColorOverlay;
            e.color = c;
            return e;
        };
        struct Case { QString fill; double fillOpacity; QList<E> fx; };
        const QList<Case> cases{
            {"#ffd21f", 1, {stroke(5, QColor("#2a0a00")), shadow(6, 5, 5, 0.6)}},
            {"#ffffff", 1, {stroke(4, QColor("#d0102a"), E::Position::Inside), shadow(0, 4, 4, 1.0)}},
            {"#ff5a1f", 1, {stroke(4, QColor("#ffffff")), stroke(4, QColor("#2a0a00"), E::Position::Outside, true), glow(16, QColor("#ffe600"), 0.9)}},
            {"#2a0a00", 1, {shadow(18, 0, 8, 0.75, 0.5, QColor("#5a2ad0")), stroke(3, QColor("#ffffff"))}},
            {"#000000", 0, {stroke(4, QColor("#ffffff"), E::Position::Center), shadow(8, 4, 4, 0.7)}},
            {"#000000", 1, {overlay(QColor("#19c2a0")), glow(14, QColor("#ffffff"), 1.0, 0.35), stroke(3, QColor("#063a30"))}}};
        for (int n = 0; n < cases.size(); ++n) {
            const Case &c = cases[n];
            QImage back(400, 190, QImage::Format_RGBA8888);
            for (int y = 0; y < back.height(); ++y)
                for (int x = 0; x < back.width(); ++x)
                    back.setPixelColor(x, y, ((x + y) / 16) % 2 ? QColor(96, 142, 190) : QColor(120, 164, 208));
            const auto lay = Typeset::layoutFrame("БА-БАХ!", font, QPointF(200, 95), QSizeF(330, 120));
            QVERIFY(lay);
            Typeset::Style ts;
            ts.fill = c.fill;
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, ts);
            Layer text = raster("t", r.layer, QPoint(r.left, r.top));
            Effects::Style st;
            st.fillOpacity = c.fillOpacity;
            st.effects = c.fx;
            const QImage page = Compositor::flatten({raster("bg", back), Effects::expand(text, st)}, back.size());
            page.save(QString("%1/fx_%2.png").arg(outDir).arg(n));
        }
    }

    // Картинка «эффекты, шаг 2» для показа (только у разработчика)
    void gradientDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilySFX.ttf";
        using E = Effects::Effect;
        using G = Effects::Gradient;
        auto grad = [](G::Kind kind, double angle, QList<G::Stop> stops, double scale = 1.0) {
            E e;
            e.type = E::Type::GradientOverlay;
            e.gradient.kind = kind;
            e.gradient.angle = angle;
            e.gradient.stops = stops;
            e.gradient.scale = scale;
            return e;
        };
        auto stroke = [](double size, QColor c) {
            E e;
            e.type = E::Type::Stroke;
            e.size = size;
            e.color = c;
            return e;
        };
        const QList<G::Stop> fire{{0.0, QColor("#ffe45c")}, {0.55, QColor("#ff7a18")}, {1.0, QColor("#c4101f")}};
        const QList<G::Stop> ice{{0.0, QColor("#ffffff")}, {0.5, QColor("#7fd4ff")}, {1.0, QColor("#1d4fd6")}};
        const QList<G::Stop> rainbow{{0.0, QColor("#ff2d55")}, {0.25, QColor("#ffcc00")}, {0.5, QColor("#34c759")}, {0.75, QColor("#00a2ff")}, {1.0, QColor("#af52de")}};
        // узор-плитка: косые полосы
        QImage tile(12, 12, QImage::Format_RGBA8888);
        for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 12; ++x)
                tile.setPixelColor(x, y, ((x + y) % 12) < 6 ? QColor("#ffd21f") : QColor("#2a0a00"));
        E pat;
        pat.type = E::Type::PatternOverlay;
        pat.pattern = tile;
        E gs = stroke(6, Qt::black);
        gs.useGradient = true;
        gs.gradient.angle = 0;
        gs.gradient.stops = rainbow;
        QList<QList<E>> cases{
            {grad(G::Kind::Linear, 270, fire), stroke(4, QColor("#2a0a00"))},
            {grad(G::Kind::Radial, 0, ice), stroke(4, QColor("#0b1f5c"))},
            {grad(G::Kind::Reflected, 90, {{0.0, QColor("#ffffff")}, {1.0, QColor("#8a8f98")}}), stroke(4, QColor("#20242c"))},
            {grad(G::Kind::Angle, 0, rainbow), stroke(4, QColor("#ffffff"))},
            {pat, stroke(4, QColor("#2a0a00"))},
            {grad(G::Kind::Linear, 90, {{0.0, QColor("#ffffff")}, {1.0, QColor("#ffffff")}}), gs}};
        for (int n = 0; n < cases.size(); ++n) {
            QImage back(400, 190, QImage::Format_RGBA8888);
            for (int y = 0; y < back.height(); ++y)
                for (int x = 0; x < back.width(); ++x)
                    back.setPixelColor(x, y, ((x + y) / 16) % 2 ? QColor(96, 142, 190) : QColor(120, 164, 208));
            const auto lay = Typeset::layoutFrame("БА-БАХ!", font, QPointF(200, 95), QSizeF(330, 120));
            QVERIFY(lay);
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, Typeset::Style());
            Effects::Style st;
            st.effects = cases[n];
            const QImage page = Compositor::flatten({raster("bg", back), Effects::expand(raster("t", r.layer, QPoint(r.left, r.top)), st)}, back.size());
            page.save(QString("%1/gr_%2.png").arg(outDir).arg(n));
        }
    }

    // Картинка «эффекты, шаг 3» для показа (только у разработчика)
    void innerDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        if (outDir.isEmpty() || fonts.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const QString font = fonts + "/TwilySFX.ttf";
        using E = Effects::Effect;
        auto fx = [](E::Type type, QColor c, double size, double opacity, Blend::Mode blend = Blend::Mode::Normal) {
            E e;
            e.type = type;
            e.color = c;
            e.size = size;
            e.opacity = opacity;
            e.blend = blend;
            return e;
        };
        auto stroke = [&](double size, QColor c) { return fx(E::Type::Stroke, c, size, 1); };
        E innerShadow = fx(E::Type::InnerShadow, Qt::black, 6, 0.7, Blend::Mode::Multiply);
        innerShadow.dx = 3;
        innerShadow.dy = 4;
        E innerGlow = fx(E::Type::InnerGlow, QColor("#fff7b0"), 9, 0.9, Blend::Mode::Screen);
        E centreGlow = fx(E::Type::InnerGlow, QColor("#ffffff"), 12, 0.8, Blend::Mode::Screen);
        centreGlow.fromCenter = true;
        E satin = fx(E::Type::Satin, QColor("#3a0010"), 10, 0.6, Blend::Mode::Multiply);
        satin.dx = 7;
        satin.dy = -7;
        E hardInner = fx(E::Type::InnerShadow, QColor("#ffffff"), 4, 0.85);
        hardInner.dx = -2;
        hardInner.dy = -3;
        hardInner.spread = 1;
        E shadow = fx(E::Type::DropShadow, Qt::black, 6, 0.6);
        shadow.dx = shadow.dy = 4;
        struct Case { QString fill; double fillOpacity; QList<E> fx; };
        const QList<Case> cases{{"#ffd21f", 1, {innerShadow, stroke(4, QColor("#2a0a00"))}},
                                {"#e0442a", 1, {innerGlow, stroke(4, QColor("#2a0a00"))}},
                                {"#2a62d0", 1, {centreGlow, stroke(4, QColor("#081a4a"))}},
                                {"#ff5a8a", 1, {satin, stroke(4, QColor("#3a0010"))}},
                                {"#19c2a0", 1, {hardInner, innerShadow, stroke(4, QColor("#063a30")), shadow}},
                                {"#000000", 0, {innerShadow, stroke(3, QColor("#ffffff")), shadow}}};
        for (int n = 0; n < cases.size(); ++n) {
            QImage back(400, 190, QImage::Format_RGBA8888);
            for (int y = 0; y < back.height(); ++y)
                for (int x = 0; x < back.width(); ++x)
                    back.setPixelColor(x, y, ((x + y) / 16) % 2 ? QColor(96, 142, 190) : QColor(120, 164, 208));
            const auto lay = Typeset::layoutFrame("БА-БАХ!", font, QPointF(200, 95), QSizeF(330, 120));
            QVERIFY(lay);
            Typeset::Style ts;
            ts.fill = cases[n].fill;
            const Typeset::Rendered r = Typeset::renderBubble(*lay, font, ts);
            Effects::Style st;
            st.fillOpacity = cases[n].fillOpacity;
            st.effects = cases[n].fx;
            Compositor::flatten({raster("bg", back), Effects::expand(raster("t", r.layer, QPoint(r.left, r.top)), st)}, back.size()).save(QString("%1/in_%2.png").arg(outDir).arg(n));
        }
    }

    // Картинки «старая раскладка / новая» для показа (только у разработчика: TRANSBIK_BUBBLE_DEMO — куда класть)
    void bubbleDemo() {
        const QString outDir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO"), fonts = qEnvironmentVariable("TRANSBIK_TEST_FONTS");
        const QString dir = qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO_CASES");
        if (outDir.isEmpty() || fonts.isEmpty() || dir.isEmpty())
            QSKIP("показ не заказан");
        QDir().mkpath(outDir);
        const std::vector<Typeset::Mask> masks = readMasks(dir + "/masks.bin");
        QFile jf(dir + "/cases.json");
        QVERIFY(jf.open(QIODevice::ReadOnly));
        const QJsonArray cases = QJsonDocument::fromJson(jf.readAll()).object()["cases"].toArray();
        const QString font = fonts + "/" + qEnvironmentVariable("TRANSBIK_BUBBLE_DEMO_FONT", "TwilyComic.ttf");
        int n = 0;
        QJsonArray info;
        for (int i = 0; i < cases.size(); ++i) {
            const QJsonObject c = cases[i].toObject();
            if (c["kind"].toString() != "shape" || !c["bubble"].toBool() || c["geom"].toObject()["align"].toString() != "center")
                continue;
            const Typeset::Mask &m = masks[size_t(c["mask"].toInt())];
            const QJsonObject g = c["geom"].toObject();
            Typeset::Geom geom;
            geom.cx = g["cx"].toDouble();
            geom.cy = g["cy"].toDouble();
            geom.w = g["w"].toDouble();
            geom.h = g["h"].toDouble();
            geom.cap = g["cap"].toDouble();
            geom.hasSpacing = true;
            geom.spacing = g["spacing"].toDouble(1.25);
            geom.nLines = g["n_lines"].toInt();
            const QString text = kBubbleTexts[n % kBubbleTexts.size()];
            Typeset::Style st;
            st.fill = "#2f0002";
            const Typeset::Rendered oldR = Typeset::render(text, font, geom, st, QPoint(0, 0), &m, true);
            const QList<Typeset::BubblePart> parts = Typeset::layoutBubbleParts(text, font, m);
            QList<Typeset::Rendered> newR;
            for (const Typeset::BubblePart &part : parts) {
                newR.append(Typeset::renderBubble(part.layout, font, st));
            }
            // обрезаем по пузырю с полями
            int x0 = m.w, y0 = m.h, x1 = 0, y1 = 0;
            for (int y = 0; y < m.h; ++y)
                for (int x = 0; x < m.w; ++x)
                    if (m.at(x, y)) {
                        x0 = qMin(x0, x);
                        x1 = qMax(x1, x);
                        y0 = qMin(y0, y);
                        y1 = qMax(y1, y);
                    }
            const QRect box = QRect(QPoint(x0, y0), QPoint(x1, y1)).adjusted(-12, -12, 12, 12);
            auto shot = [&](const QList<Typeset::Rendered> &rs) {
                QImage img(box.size(), QImage::Format_RGB32);
                img.fill(QColor(150, 160, 180));
                for (int y = 0; y < img.height(); ++y)
                    for (int x = 0; x < img.width(); ++x) {
                        const int mx = x + box.left(), my = y + box.top();
                        if (mx >= 0 && my >= 0 && mx < m.w && my < m.h && m.at(mx, my))
                            img.setPixel(x, y, qRgb(255, 255, 255));
                    }
                QPainter p(&img);
                for (const Typeset::Rendered &r : rs)
                    if (!r.layer.isNull())
                        p.drawImage(r.left - box.left(), r.top - box.top(), r.layer);
                return img;
            };
            shot({oldR}).save(QString("%1/%2_old.png").arg(outDir).arg(n));
            shot(newR).save(QString("%1/%2_new.png").arg(outDir).arg(n));
            info.append(QJsonObject{{"n", n}, {"old", oldR.size}, {"new", parts.isEmpty() ? 0 : parts[0].layout.layout.font->size()}, {"oldLines", int(oldR.lines.size())},
                                    {"newLines", int(parts.size())}});
            if (++n >= 24)
                break;
        }
        QFile jo(outDir + "/info.json");
        QVERIFY(jo.open(QIODevice::WriteOnly));
        jo.write(QJsonDocument(info).toJson());
        qInfo() << "картинок для показа:" << n;
    }
};

QTEST_MAIN(TestEngine)
#include "test_engine.moc"
