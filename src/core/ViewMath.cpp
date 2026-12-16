#include "ViewMath.h"
#include <algorithm>
#include <cmath>

namespace ViewMath {
double fitZoom(QSizeF page, QSizeF view, double dpr) {
    if (page.isEmpty() || view.isEmpty())
        return 1;
    const double w = std::max(1.0, view.width() - 2 * kPadX), h = std::max(1.0, view.height() - 2 * kPadY);
    return std::clamp(std::min(w / page.width(), h / page.height()) * dpr, kMinZoom, kMaxZoom);
}

QSizeF shownSize(QSizeF page, double zoom, double dpr) { return page * (zoom / dpr); }

QPointF clampOffset(QSizeF page, QSizeF view, double dpr, double zoom, QPointF o) {
    const QSizeF s = shownSize(page, zoom, dpr);
    auto axis = [](double size, double room, double pad, double v) {
        if (size <= room)
            return (room - size) / 2;
        return std::clamp(v, room - size - pad, pad);
    };
    return QPointF(axis(s.width(), view.width(), kPadX, o.x()), axis(s.height(), view.height(), kPadX, o.y()));
}

View fit(QSizeF page, QSizeF view, double dpr) {
    const double z = fitZoom(page, view, dpr);
    return {z, clampOffset(page, view, dpr, z, QPointF())};
}

View zoomAbout(QSizeF page, QSizeF view, double dpr, View from, double zoom, QPointF anchor) {
    zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    const QPointF off = anchor - (anchor - from.offset) * (zoom / from.zoom);
    return {zoom, clampOffset(page, view, dpr, zoom, off)};
}

View pan(QSizeF page, QSizeF view, double dpr, View from, QPointF delta) {
    return {from.zoom, clampOffset(page, view, dpr, from.zoom, from.offset + delta)};
}
double snapOffset(double logical, double dpr) { return std::floor(logical * dpr + 0.5 + 1e-7); }

double axisScale(int devicePx, double dpr) {
    if (dpr <= 0)
        return 1;
    const double logical = std::round(devicePx / dpr);
    return devicePx > 0 && logical > 0 ? devicePx / logical : dpr;
}

Snapped snapToPixels(QPointF o, QSizeF size, double kx, double ky) {
    if (kx <= 0)
        kx = 1;
    if (ky <= 0)
        ky = 1;
    const double eps = 1e-6;
    // Левый верхний угол — на ближайшую точку экрана внутрь рамки, правый нижний — тоже внутрь
    const double x0 = std::ceil(o.x() * kx - eps), y0 = std::ceil(o.y() * ky - eps);
    const double x1 = std::floor((o.x() + size.width()) * kx + eps), y1 = std::floor((o.y() + size.height()) * ky + eps);
    return {x0 / kx - o.x(), y0 / ky - o.y(), int(std::max(0.0, x1 - x0)), int(std::max(0.0, y1 - y0))};
}
}
