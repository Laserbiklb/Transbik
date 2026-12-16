#pragma once
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtQml/qqmlregistration.h>

// Ставит просмотр страницы ровно на точки экрана. При масштабе Windows 125%, 150%, 175% края элемента
// попадают между точками, а Qt ещё и слегка растягивает всё окно, если его размер в точках экрана
// не делится нацело, — картинка страницы рисуется со сдвигом в долю точки, то есть размытой.
// Элемент считает для вложенного просмотра: место (childX, childY), размер в точках экрана
// (childWidth, childHeight) и обратное растяжение (xScale, yScale). Просмотр тогда занимает
// целое число точек экрана и каждая точка холста попадает ровно в одну точку экрана.
class PixelSnap : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(qreal childX READ childX NOTIFY changed)
    Q_PROPERTY(qreal childY READ childY NOTIFY changed)
    Q_PROPERTY(qreal childWidth READ childWidth NOTIFY changed)
    Q_PROPERTY(qreal childHeight READ childHeight NOTIFY changed)
    Q_PROPERTY(qreal xScale READ xScale NOTIFY changed)
    Q_PROPERTY(qreal yScale READ yScale NOTIFY changed)
public:
    explicit PixelSnap(QQuickItem *parent = nullptr);
    qreal childX() const { return m_rect.x(); }
    qreal childY() const { return m_rect.y(); }
    qreal childWidth() const { return m_rect.width(); }
    qreal childHeight() const { return m_rect.height(); }
    qreal xScale() const { return m_sx; }
    qreal yScale() const { return m_sy; }
    // Сколько точек экрана в логической точке по каждой оси на самом деле (с учётом округления Qt)
    static QPointF realScale(QQuickWindow *window);

signals:
    void changed();

protected:
    void geometryChange(const QRectF &now, const QRectF &old) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;

private:
    void snap();
    QPointer<QQuickWindow> m_window;
    QRectF m_rect;
    qreal m_sx = 1, m_sy = 1;
};
