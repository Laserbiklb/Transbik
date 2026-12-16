#include "PixelSnap.h"
#include "core/ViewMath.h"
#include <qpa/qplatformwindow.h>

PixelSnap::PixelSnap(QQuickItem *parent) : QQuickItem(parent) {}

QPointF PixelSnap::realScale(QQuickWindow *window) {
    if (!window)
        return QPointF(1, 1);
    const double dpr = window->effectiveDevicePixelRatio();
    // Настоящий размер окна в точках экрана; Qt рисует в него «логический» размер, округлённый до целого
    const QSize px = window->handle() ? window->handle()->geometry().size() : QSize();
    return QPointF(ViewMath::axisScale(px.width(), dpr), ViewMath::axisScale(px.height(), dpr));
}

void PixelSnap::snap() {
    if (!window())
        return;
    const QPointF k = realScale(window());
    const ViewMath::Snapped s = ViewMath::snapToPixels(mapToScene(QPointF(0, 0)), size(), k.x(), k.y());
    const QRectF r(s.x, s.y, s.widthPx, s.heightPx);
    const qreal sx = 1.0 / k.x(), sy = 1.0 / k.y();
    if (r == m_rect && sx == m_sx && sy == m_sy)
        return;
    m_rect = r;
    m_sx = sx;
    m_sy = sy;
    emit changed();
}

void PixelSnap::geometryChange(const QRectF &now, const QRectF &old) {
    QQuickItem::geometryChange(now, old);
    snap();
}

void PixelSnap::itemChange(ItemChange change, const ItemChangeData &data) {
    QQuickItem::itemChange(change, data);
    if (change == ItemSceneChange) {
        if (m_window)
            disconnect(m_window, nullptr, this, nullptr);
        m_window = data.window;
        // Перед каждым кадром: рамку мог сдвинуть любой внешний элемент, мог смениться размер окна или масштаб экрана
        if (m_window)
            connect(m_window, &QQuickWindow::afterAnimating, this, &PixelSnap::snap);
    }
    if (change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged)
        snap();
}
