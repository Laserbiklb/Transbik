#include "PageDoc.h"
#include "core/Project.h"
#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace PageDoc {
namespace {
constexpr quint32 kMagic = 0x54424931; // «TBI1»

QImage normalized(const QImage &img, bool gray) {
    const QImage::Format want = gray ? QImage::Format_Grayscale8 : QImage::Format_RGBA8888;
    return img.format() == want ? img : img.convertToFormat(want);
}

QByteArray rawBytes(const QImage &img) {
    // построчно: в конце строки могут быть лишние байты выравнивания, в запись они не идут
    const int bpl = img.width() * (img.format() == QImage::Format_Grayscale8 ? 1 : 4);
    QByteArray raw;
    raw.resize(qsizetype(bpl) * img.height());
    for (int y = 0; y < img.height(); ++y)
        memcpy(raw.data() + qsizetype(y) * bpl, img.constScanLine(y), size_t(bpl));
    return raw;
}

QByteArray storeImage(Project &project, const QImage &image, bool gray, bool *ok) {
    QByteArray key;
    const QImage img = normalized(image, gray);
    // Сначала только отпечаток: если такая картинка уже записана, сжимать и писать её заново не нужно
    QCryptographicHash h(QCryptographicHash::Sha1);
    const quint32 head[3] = {quint32(img.width()), quint32(img.height()), quint32(gray ? 1 : 4)};
    h.addData(QByteArrayView(reinterpret_cast<const char *>(head), sizeof head));
    const QByteArray raw = rawBytes(img);
    h.addData(raw);
    key = h.result();
    if (!project.hasBlob(key)) {
        QByteArray data;
        QDataStream out(&data, QIODevice::WriteOnly);
        out << kMagic << head[0] << head[1] << head[2];
        data.append(qCompress(raw, 1));
        if (!project.putBlob(key, data))
            *ok = false;
    }
    return key;
}

QJsonObject toJson(Project &project, const Layer &l, QSet<QByteArray> *used, bool *ok) {
    QJsonObject o{{"id", l.id}, {"name", l.name}, {"role", l.role},
                  {"kind", l.kind == Layer::Kind::Group ? "group" : "raster"},
                  {"visible", l.visible}, {"opacity", double(l.opacity)}, {"blend", Blend::key(l.blend)}, {"clip", l.clip}};
    if (l.kind == Layer::Kind::Group) {
        o["passThrough"] = l.passThrough;
        QJsonArray kids;
        for (const Layer &c : l.children)
            kids << toJson(project, c, used, ok);
        o["children"] = kids;
    } else if (!l.image.isNull() && l.role != QLatin1String("original")) {
        const QByteArray key = storeImage(project, l.image, false, ok);
        o["image"] = QString::fromLatin1(key.toHex());
        o["x"] = l.pos.x();
        o["y"] = l.pos.y();
        if (used)
            used->insert(key);
    }
    if (!l.mask.isNull()) {
        const QByteArray key = storeImage(project, l.mask, true, ok);
        o["mask"] = QJsonObject{{"image", QString::fromLatin1(key.toHex())}, {"x", l.maskPos.x()}, {"y", l.maskPos.y()},
                                {"outside", int(l.maskOutside)}, {"enabled", l.maskEnabled}};
        if (used)
            used->insert(key);
    }
    return o;
}

bool fromJson(const Project &project, const QJsonObject &o, Layer &l, QString *error) {
    l.id = o["id"].toString();
    l.name = o["name"].toString();
    l.role = o["role"].toString();
    l.kind = o["kind"].toString() == QLatin1String("group") ? Layer::Kind::Group : Layer::Kind::Raster;
    l.visible = o["visible"].toBool(true);
    l.opacity = float(qBound(0.0, o["opacity"].toDouble(1.0), 1.0));
    l.blend = Blend::fromKey(o["blend"].toString());
    l.clip = o["clip"].toBool(false);
    auto readImage = [&](const QString &hex, QImage &img) {
        img = unpackImage(project.blob(QByteArray::fromHex(hex.toLatin1())));
        if (img.isNull()) {
            if (error)
                *error = QStringLiteral("не читается картинка слоя «%1»").arg(l.name);
            return false;
        }
        return true;
    };
    if (l.kind == Layer::Kind::Group) {
        l.passThrough = o["passThrough"].toBool(true);
        const QJsonArray kids = o["children"].toArray();
        for (const QJsonValue &v : kids) {
            Layer c;
            if (!fromJson(project, v.toObject(), c, error))
                return false;
            l.children.push_back(std::move(c));
        }
    } else if (o.contains("image")) {
        if (!readImage(o["image"].toString(), l.image))
            return false;
        l.pos = QPoint(o["x"].toInt(), o["y"].toInt());
    }
    if (o.contains("mask")) {
        const QJsonObject m = o["mask"].toObject();
        if (!readImage(m["image"].toString(), l.mask))
            return false;
        l.maskPos = QPoint(m["x"].toInt(), m["y"].toInt());
        l.maskOutside = quint8(qBound(0, m["outside"].toInt(255), 255));
        l.maskEnabled = m["enabled"].toBool(true);
    }
    return true;
}

void collect(const QJsonObject &o, QSet<QByteArray> &used) {
    if (o.contains("image"))
        used.insert(QByteArray::fromHex(o["image"].toString().toLatin1()));
    if (o.contains("mask"))
        used.insert(QByteArray::fromHex(o["mask"].toObject()["image"].toString().toLatin1()));
    const QJsonArray kids = o["children"].toArray();
    for (const QJsonValue &v : kids)
        collect(v.toObject(), used);
}
}

QByteArray packImage(const QImage &image, QByteArray *key) {
    const bool gray = image.format() == QImage::Format_Grayscale8;
    const QImage img = normalized(image, gray);
    const quint32 head[3] = {quint32(img.width()), quint32(img.height()), quint32(gray ? 1 : 4)};
    const QByteArray raw = rawBytes(img);
    if (key) {
        QCryptographicHash h(QCryptographicHash::Sha1);
        h.addData(QByteArrayView(reinterpret_cast<const char *>(head), sizeof head));
        h.addData(raw);
        *key = h.result();
    }
    QByteArray data;
    QDataStream out(&data, QIODevice::WriteOnly);
    out << kMagic << head[0] << head[1] << head[2];
    data.append(qCompress(raw, 1));
    return data;
}

QImage unpackImage(const QByteArray &data) {
    if (data.size() < 16)
        return {};
    QDataStream in(data);
    quint32 magic = 0, w = 0, h = 0, ch = 0;
    in >> magic >> w >> h >> ch;
    if (magic != kMagic || w == 0 || h == 0 || w > 65535 || h > 65535 || (ch != 1 && ch != 4))
        return {};
    const QByteArray raw = qUncompress(data.mid(16));
    const qsizetype bpl = qsizetype(w) * ch;
    if (raw.size() != bpl * h)
        return {};
    QImage img(int(w), int(h), ch == 1 ? QImage::Format_Grayscale8 : QImage::Format_RGBA8888);
    if (img.isNull())
        return {};
    for (quint32 y = 0; y < h; ++y)
        memcpy(img.scanLine(int(y)), raw.constData() + bpl * y, size_t(bpl));
    return img;
}

bool save(Project &project, const QString &pid, const Doc &doc, QSet<QByteArray> *used) {
    if (!project.transaction())
        return false;
    bool ok = true;
    QJsonArray layers;
    for (const Layer &l : doc.layers)
        layers << toJson(project, l, used, &ok);
    const QJsonObject root{{"version", 1}, {"w", doc.size.width()}, {"h", doc.size.height()}, {"layers", layers}};
    ok = ok && project.setDoc(pid, QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!ok) {
        project.rollback();
        return false;
    }
    return project.commit();
}

bool load(const Project &project, const QString &pid, Doc &doc, QString *error) {
    const QByteArray json = project.doc(pid);
    if (json.isEmpty()) {
        if (error)
            *error = QStringLiteral("документа страницы нет");
        return false;
    }
    QJsonParseError pe;
    const QJsonObject root = QJsonDocument::fromJson(json, &pe).object();
    if (pe.error != QJsonParseError::NoError || !root.contains("layers")) {
        if (error)
            *error = QStringLiteral("документ страницы испорчен");
        return false;
    }
    Doc out;
    out.size = QSize(root["w"].toInt(), root["h"].toInt());
    const QJsonArray layers = root["layers"].toArray();
    for (const QJsonValue &v : layers) {
        Layer l;
        if (!fromJson(project, v.toObject(), l, error))
            return false;
        out.layers.push_back(std::move(l));
    }
    doc = std::move(out);
    return true;
}

QSet<QByteArray> usedBlobs(const Project &project, const QString &pid) {
    QSet<QByteArray> used;
    const QJsonArray layers = QJsonDocument::fromJson(project.doc(pid)).object()["layers"].toArray();
    for (const QJsonValue &v : layers)
        collect(v.toObject(), used);
    return used;
}

}
