#include "PageDoc.h"
#include <cmath>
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

// ---- Эффекты слоя: в описании слоя, текстом. Названия — словами, чтобы порядок значений в программе можно было менять. ----
using Effects::Effect;
using Effects::Gradient;

template <typename T> struct Named { T value; const char *key; };
const Named<Effect::Type> kTypes[] = {
    {Effect::Type::Wear, "wear"}, {Effect::Type::Bevel, "bevel"}, {Effect::Type::Satin, "satin"}, {Effect::Type::InnerGlow, "innerGlow"},
    {Effect::Type::InnerShadow, "innerShadow"}, {Effect::Type::PatternOverlay, "pattern"}, {Effect::Type::GradientOverlay, "gradient"},
    {Effect::Type::ColorOverlay, "color"}, {Effect::Type::Stroke, "stroke"}, {Effect::Type::DropShadow, "shadow"},
    {Effect::Type::OuterGlow, "glow"}, {Effect::Type::Volume, "volume"}};
const Named<Effect::Position> kPositions[] = {{Effect::Position::Outside, "outside"}, {Effect::Position::Inside, "inside"}, {Effect::Position::Center, "center"}};
const Named<Effect::WearKind> kWear[] = {{Effect::WearKind::Spots, "spots"}, {Effect::WearKind::Grain, "grain"}, {Effect::WearKind::Scratches, "scratches"}};
const Named<Gradient::Kind> kGradients[] = {{Gradient::Kind::Linear, "linear"}, {Gradient::Kind::Radial, "radial"}, {Gradient::Kind::Reflected, "reflected"},
                                            {Gradient::Kind::Diamond, "diamond"}, {Gradient::Kind::Angle, "angle"}};
template <typename T, size_t N> QString keyOf(const Named<T> (&table)[N], T v) {
    for (const auto &n : table)
        if (n.value == v)
            return QLatin1String(n.key);
    return {};
}
template <typename T, size_t N> bool valueOf(const Named<T> (&table)[N], const QString &key, T &out) {
    for (const auto &n : table)
        if (key == QLatin1String(n.key)) {
            out = n.value;
            return true;
        }
    return false;
}
QString colorKey(const QColor &c) { return c.name(QColor::HexArgb); }
QColor colorOf(const QJsonValue &v, const QColor &fallback) {
    const QColor c = QColor::fromString(v.toString());
    return c.isValid() ? c : fallback;
}

QJsonObject styleToJson(Project &project, const Effects::Style &style, QSet<QByteArray> *used, bool *ok) {
    QJsonArray list;
    for (const Effect &e : style.effects) {
        QJsonArray stops;
        for (const Gradient::Stop &st : e.gradient.stops)
            stops << QJsonObject{{"pos", st.pos}, {"color", colorKey(st.color)}};
        QJsonObject o{{"type", keyOf(kTypes, e.type)}, {"on", e.on}, {"color", colorKey(e.color)}, {"opacity", e.opacity},
                      {"blend", Blend::key(e.blend)}, {"size", e.size}, {"spread", e.spread}, {"dx", e.dx}, {"dy", e.dy},
                      {"position", keyOf(kPositions, e.position)}, {"second", e.second}, {"miter", e.miter}, {"knockout", e.knockout},
                      {"gradient", QJsonObject{{"kind", keyOf(kGradients, e.gradient.kind)}, {"stops", stops}, {"angle", e.gradient.angle},
                                               {"scale", e.gradient.scale}, {"reverse", e.gradient.reverse}}},
                      {"useGradient", e.useGradient}, {"patternScale", e.patternScale}, {"fromCenter", e.fromCenter}, {"invert", e.invert},
                      {"angle", e.angle}, {"altitude", e.altitude}, {"depth", e.depth}, {"soften", e.soften},
                      {"color2", colorKey(e.color2)}, {"opacity2", e.opacity2}, {"blend2", Blend::key(e.blend2)},
                      {"wearKind", keyOf(kWear, e.wearKind)}, {"strength", e.strength}, {"seed", qint64(e.seed)}};
        if (!e.pattern.isNull()) {
            const QByteArray key = storeImage(project, e.pattern, false, ok);
            o["pattern"] = QString::fromLatin1(key.toHex());
            if (used)
                used->insert(key);
        }
        list << o;
    }
    return QJsonObject{{"fill", style.fillOpacity}, {"list", list}};
}

bool styleFromJson(const Blobs &blob, const QJsonObject &o, Effects::Style &style, const QString &layerName, QString *error) {
    style.fillOpacity = qBound(0.0, o["fill"].toDouble(1.0), 1.0);
    const QJsonArray list = o["list"].toArray();
    for (const QJsonValue &v : list) {
        const QJsonObject j = v.toObject();
        Effect e;
        const Effect def;
        if (!valueOf(kTypes, j["type"].toString(), e.type))
            continue; // эффект из более новой версии программы: пропускаем, остальное читаем
        e.on = j["on"].toBool(def.on);
        e.color = colorOf(j["color"], def.color);
        e.opacity = qBound(0.0, j["opacity"].toDouble(def.opacity), 1.0);
        e.blend = Blend::fromKey(j["blend"].toString(), def.blend);
        e.size = j["size"].toDouble(def.size);
        e.spread = qBound(0.0, j["spread"].toDouble(def.spread), 1.0);
        e.dx = j["dx"].toDouble(def.dx);
        e.dy = j["dy"].toDouble(def.dy);
        valueOf(kPositions, j["position"].toString(), e.position);
        e.second = j["second"].toBool(def.second);
        e.miter = j["miter"].toBool(def.miter);
        e.knockout = j["knockout"].toBool(def.knockout);
        const QJsonObject g = j["gradient"].toObject();
        valueOf(kGradients, g["kind"].toString(), e.gradient.kind);
        e.gradient.angle = g["angle"].toDouble(def.gradient.angle);
        e.gradient.scale = g["scale"].toDouble(def.gradient.scale);
        e.gradient.reverse = g["reverse"].toBool(def.gradient.reverse);
        const QJsonArray stops = g["stops"].toArray();
        for (const QJsonValue &sv : stops)
            e.gradient.stops.append({sv.toObject()["pos"].toDouble(), colorOf(sv.toObject()["color"], Qt::black)});
        e.useGradient = j["useGradient"].toBool(def.useGradient);
        if (j.contains("pattern")) {
            e.pattern = unpackImage(blob(QByteArray::fromHex(j["pattern"].toString().toLatin1())));
            if (e.pattern.isNull()) {
                if (error)
                    *error = QStringLiteral("не читается узор эффекта у слоя «%1»").arg(layerName);
                return false;
            }
        }
        e.patternScale = j["patternScale"].toDouble(def.patternScale);
        e.fromCenter = j["fromCenter"].toBool(def.fromCenter);
        e.invert = j["invert"].toBool(def.invert);
        e.angle = j["angle"].toDouble(def.angle);
        e.altitude = j["altitude"].toDouble(def.altitude);
        e.depth = j["depth"].toDouble(def.depth);
        e.soften = j["soften"].toDouble(def.soften);
        e.color2 = colorOf(j["color2"], def.color2);
        e.opacity2 = qBound(0.0, j["opacity2"].toDouble(def.opacity2), 1.0);
        e.blend2 = Blend::fromKey(j["blend2"].toString(), def.blend2);
        valueOf(kWear, j["wearKind"].toString(), e.wearKind);
        e.strength = qBound(0.0, j["strength"].toDouble(def.strength), 1.0);
        e.seed = quint32(j["seed"].toInteger(def.seed));
        style.effects.append(e);
    }
    return true;
}

// ---- Корректирующий слой: все настройки текстом ----
const Named<Adjust::Params::Type> kAdjust[] = {
    {Adjust::Params::Type::Levels, "levels"}, {Adjust::Params::Type::Curves, "curves"}, {Adjust::Params::Type::HueSaturation, "hueSaturation"},
    {Adjust::Params::Type::ColorBalance, "colorBalance"}, {Adjust::Params::Type::BlackWhite, "blackWhite"},
    {Adjust::Params::Type::Invert, "invert"}, {Adjust::Params::Type::BrightnessContrast, "brightnessContrast"}};

QJsonObject adjustToJson(const Adjust::Params &p) {
    QJsonArray levels, curves, balance;
    for (const auto &l : p.levels)
        levels << QJsonObject{{"inBlack", l.inBlack}, {"inWhite", l.inWhite}, {"gamma", l.gamma}, {"outBlack", l.outBlack}, {"outWhite", l.outWhite}};
    for (const auto &c : p.curves) {
        QJsonArray pts;
        for (const QPointF &pt : c)
            pts << QJsonArray{pt.x(), pt.y()};
        curves << pts;
    }
    for (const auto &range : p.balance)
        balance << QJsonArray{range[0], range[1], range[2]};
    return QJsonObject{{"type", keyOf(kAdjust, p.type)}, {"levels", levels}, {"curves", curves}, {"hue", p.hue}, {"saturation", p.saturation},
                       {"lightness", p.lightness}, {"colorize", p.colorize}, {"balance", balance}, {"preserveLuminosity", p.preserveLuminosity},
                       {"bw", QJsonArray{p.bwReds, p.bwYellows, p.bwGreens, p.bwCyans, p.bwBlues, p.bwMagentas}},
                       {"brightness", p.brightness}, {"contrast", p.contrast}};
}

bool adjustFromJson(const QJsonObject &o, Adjust::Params &p) {
    const Adjust::Params def;
    if (!valueOf(kAdjust, o["type"].toString(), p.type))
        return false; // коррекция из более новой версии программы
    const QJsonArray levels = o["levels"].toArray(), curves = o["curves"].toArray(), balance = o["balance"].toArray(), bw = o["bw"].toArray();
    for (size_t i = 0; i < 4 && qsizetype(i) < levels.size(); ++i) {
        const QJsonObject l = levels[qsizetype(i)].toObject();
        p.levels[i] = {l["inBlack"].toInt(0), l["inWhite"].toInt(255), l["gamma"].toDouble(1.0), l["outBlack"].toInt(0), l["outWhite"].toInt(255)};
    }
    for (size_t i = 0; i < 4 && qsizetype(i) < curves.size(); ++i) {
        const QJsonArray pts = curves[qsizetype(i)].toArray();
        for (const QJsonValue &v : pts)
            p.curves[i].append(QPointF(v.toArray()[0].toDouble(), v.toArray()[1].toDouble()));
    }
    p.hue = o["hue"].toDouble(def.hue);
    p.saturation = o["saturation"].toDouble(def.saturation);
    p.lightness = o["lightness"].toDouble(def.lightness);
    p.colorize = o["colorize"].toBool(def.colorize);
    for (size_t i = 0; i < 3 && qsizetype(i) < balance.size(); ++i)
        for (size_t k = 0; k < 3; ++k)
            p.balance[i][k] = balance[qsizetype(i)].toArray()[qsizetype(k)].toDouble();
    p.preserveLuminosity = o["preserveLuminosity"].toBool(def.preserveLuminosity);
    if (bw.size() == 6) {
        p.bwReds = bw[0].toDouble();
        p.bwYellows = bw[1].toDouble();
        p.bwGreens = bw[2].toDouble();
        p.bwCyans = bw[3].toDouble();
        p.bwBlues = bw[4].toDouble();
        p.bwMagentas = bw[5].toDouble();
    }
    p.brightness = o["brightness"].toDouble(def.brightness);
    p.contrast = o["contrast"].toDouble(def.contrast);
    return true;
}

// Трансформация слоя: девять чисел матрицы (по строкам) и, если есть, сетка — размер и узлы (x, y подряд)
QJsonObject transformToJson(const Transform::Params &p) {
    const QTransform &m = p.matrix;
    QJsonObject o{{"m", QJsonArray{m.m11(), m.m12(), m.m13(), m.m21(), m.m22(), m.m23(), m.m31(), m.m32(), m.m33()}}};
    if (!p.mesh.isNull()) {
        QJsonArray nodes;
        for (const QPointF &n : p.mesh.nodes) {
            nodes << n.x();
            nodes << n.y();
        }
        o["mesh"] = QJsonObject{{"cols", p.mesh.cols}, {"rows", p.mesh.rows}, {"nodes", nodes}};
    }
    return o;
}

bool transformFromJson(const QJsonObject &o, Transform::Params &p) {
    const QJsonArray m = o["m"].toArray();
    if (m.size() != 9)
        return false;
    double v[9];
    for (int i = 0; i < 9; ++i) {
        if (!m[i].isDouble() || !std::isfinite(m[i].toDouble()))
            return false;
        v[i] = m[i].toDouble();
    }
    p.matrix = QTransform(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
    p.mesh = Transform::Mesh();
    if (o.contains("mesh")) {
        const QJsonObject g = o["mesh"].toObject();
        const int cols = g["cols"].toInt(), rows = g["rows"].toInt();
        const QJsonArray nodes = g["nodes"].toArray();
        if (cols < 1 || rows < 1 || cols > 64 || rows > 64 || nodes.size() != (cols + 1) * (rows + 1) * 2)
            return false;
        p.mesh.cols = cols;
        p.mesh.rows = rows;
        for (int i = 0; i < nodes.size(); i += 2) {
            if (!std::isfinite(nodes[i].toDouble()) || !std::isfinite(nodes[i + 1].toDouble()))
                return false;
            p.mesh.nodes.push_back(QPointF(nodes[i].toDouble(), nodes[i + 1].toDouble()));
        }
    }
    return true;
}

QJsonObject toJson(Project &project, const Layer &l, QSet<QByteArray> *used, bool *ok) {
    QJsonObject o{{"id", l.id}, {"name", l.name}, {"role", l.role},
                  {"kind", l.kind == Layer::Kind::Group ? "group" : l.kind == Layer::Kind::Adjustment ? "adjust" : "raster"},
                  {"visible", l.visible}, {"opacity", double(l.opacity)}, {"blend", Blend::key(l.blend)}, {"clip", l.clip}};
    if (l.phrase)
        o["phrase"] = l.phrase;
    if (l.kind == Layer::Kind::Group) {
        o["passThrough"] = l.passThrough;
        QJsonArray kids;
        for (const Layer &c : l.children)
            kids << toJson(project, c, used, ok);
        o["children"] = kids;
    } else if (l.kind == Layer::Kind::Adjustment) {
        o["adjust"] = adjustToJson(l.adjust);
    } else if (!l.image.isNull() && l.role != QLatin1String("original")) {
        const QByteArray key = storeImage(project, l.image, false, ok);
        o["image"] = QString::fromLatin1(key.toHex());
        o["x"] = l.pos.x();
        o["y"] = l.pos.y();
        if (used)
            used->insert(key);
    }
    if (l.kind == Layer::Kind::Raster && !l.transform.isIdentity())
        o["transform"] = transformToJson(l.transform);
    if (!l.effects.effects.isEmpty() || l.effects.fillOpacity < 1.0)
        o["effects"] = styleToJson(project, l.effects, used, ok);
    if (!l.mask.isNull()) {
        const QByteArray key = storeImage(project, l.mask, true, ok);
        o["mask"] = QJsonObject{{"image", QString::fromLatin1(key.toHex())}, {"x", l.maskPos.x()}, {"y", l.maskPos.y()},
                                {"outside", int(l.maskOutside)}, {"enabled", l.maskEnabled}};
        if (used)
            used->insert(key);
    }
    return o;
}

bool fromJson(const Blobs &blob, const QJsonObject &o, Layer &l, QString *error) {
    l.id = o["id"].toString();
    l.name = o["name"].toString();
    l.role = o["role"].toString();
    l.phrase = o["phrase"].toInt(0);
    l.visible = o["visible"].toBool(true);
    const QString kind = o["kind"].toString();
    l.kind = kind == QLatin1String("group") ? Layer::Kind::Group : kind == QLatin1String("adjust") ? Layer::Kind::Adjustment : Layer::Kind::Raster;
    if (l.kind == Layer::Kind::Adjustment && !adjustFromJson(o["adjust"].toObject(), l.adjust)) {
        // коррекция, которой эта версия программы не знает: слой остаётся в списке, но выключен — страница не портится
        l.adjust = Adjust::Params();
        l.adjust.type = Adjust::Params::Type::Levels;
        l.visible = false;
    }

    l.opacity = float(qBound(0.0, o["opacity"].toDouble(1.0), 1.0));
    l.blend = Blend::fromKey(o["blend"].toString());
    l.clip = o["clip"].toBool(false);
    auto readImage = [&](const QString &hex, QImage &img) {
        img = unpackImage(blob(QByteArray::fromHex(hex.toLatin1())));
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
            if (!fromJson(blob, v.toObject(), c, error))
                return false;
            l.children.push_back(std::move(c));
        }
    } else if (o.contains("image")) {
        if (!readImage(o["image"].toString(), l.image))
            return false;
        l.pos = QPoint(o["x"].toInt(), o["y"].toInt());
    }
    if (o.contains("transform") && !transformFromJson(o["transform"].toObject(), l.transform)) {
        if (error)
            *error = QStringLiteral("не читается трансформация слоя «%1»").arg(l.name);
        return false;
    }
    if (o.contains("effects") && !styleFromJson(blob, o["effects"].toObject(), l.effects, l.name, error))
        return false;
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
    const QJsonArray fx = o["effects"].toObject()["list"].toArray();
    for (const QJsonValue &v : fx)
        if (v.toObject().contains("pattern"))
            used.insert(QByteArray::fromHex(v.toObject()["pattern"].toString().toLatin1()));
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
    QJsonObject root{{"version", 1}, {"w", doc.size.width()}, {"h", doc.size.height()}, {"layers", layers}};
    if (!doc.info.isEmpty())
        root["info"] = doc.info;
    ok = ok && project.setDoc(pid, QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!ok) {
        project.rollback();
        return false;
    }
    return project.commit();
}

bool load(const Project &project, const QString &pid, Doc &doc, QString *error) {
    return parse(project.doc(pid), [&project](const QByteArray &key) { return project.blob(key); }, doc, error);
}

bool parse(const QByteArray &json, const Blobs &blob, Doc &doc, QString *error) {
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
    out.info = root["info"].toObject();
    const QJsonArray layers = root["layers"].toArray();
    for (const QJsonValue &v : layers) {
        Layer l;
        if (!fromJson(blob, v.toObject(), l, error))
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
