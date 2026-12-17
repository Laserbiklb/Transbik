#include "LayerTransform.h"
#include <QDataStream>
#include <QIODevice>

namespace Transform {

QByteArray fingerprint(const Params &p) {
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setFloatingPointPrecision(QDataStream::DoublePrecision);
    const QTransform &m = p.matrix;
    s << m.m11() << m.m12() << m.m13() << m.m21() << m.m22() << m.m23() << m.m31() << m.m32() << m.m33();
    if (p.mesh.isNull()) {
        s << qint32(0);
    } else {
        s << qint32(p.mesh.cols) << qint32(p.mesh.rows);
        for (const QPointF &n : p.mesh.nodes)
            s << n.x() << n.y();
    }
    return out;
}

void Cache::nextRound() {
    ++m_round;
    for (auto it = m_items.begin(); it != m_items.end();) {
        if (m_round - it->used > 30)
            it = m_items.erase(it);
        else
            ++it;
    }
}

Result Cache::get(const QImage &image, const Params &params) {
    QByteArray key = fingerprint(params);
    key.append(QByteArray::number(image.cacheKey()));
    auto it = m_items.find(key);
    if (it != m_items.end()) {
        it->used = m_round;
        return it->result;
    }
    Item item;
    item.result = apply(image, params);
    item.used = m_round;
    ++m_computed;
    m_items.insert(key, item);
    return item.result;
}

bool anyTransforms(const std::vector<Layer> &layers) {
    for (const Layer &l : layers) {
        if (l.kind == Layer::Kind::Raster && !l.transform.isIdentity() && !l.image.isNull())
            return true;
        if (l.kind == Layer::Kind::Group && anyTransforms(l.children))
            return true;
    }
    return false;
}

Layer resolved(const Layer &layer, Cache *cache) {
    Layer out = layer;
    if (layer.kind == Layer::Kind::Group) {
        out.children = resolveAll(layer.children, cache);
        return out;
    }
    if (layer.kind != Layer::Kind::Raster || layer.transform.isIdentity() || layer.image.isNull())
        return out;
    const Result r = cache ? cache->get(layer.image, layer.transform) : apply(layer.image, layer.transform);
    out.transform = Params();
    if (r.image.isNull())
        return out; // трансформация невозможна — слой как без неё
    out.image = r.image;
    out.pos = layer.pos + r.offset;
    return out;
}

std::vector<Layer> resolveAll(const std::vector<Layer> &layers, Cache *cache) {
    std::vector<Layer> out;
    out.reserve(layers.size());
    for (const Layer &l : layers)
        out.push_back(resolved(l, cache));
    return out;
}

}
