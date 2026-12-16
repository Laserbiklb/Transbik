#pragma once
#include "core/ViewMath.h"
#include <QElapsedTimer>
#include <atomic>
#include <QFutureWatcher>
#include <QImage>
#include <QQuickItem>
#include <QVariantAnimation>

// Страница посередине — рисует видеокарта. Масштаб как в Photoshop: 100% — настоящий размер, точка в точку;
// приблизить до 3200%; «Целиком» — вся страница в окне; отдалять можно и меньше. Колесо — шаг ×1,2 к месту
// под мышью, Shift+колесо — прокрутка. Двойной щелчок — 250% к этому месту или обратно «Целиком».
// Средняя кнопка цепляет страницу и тянет её за мышью. Переход масштаба плавный.
class PageView : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int zoomPercent READ zoomPercent NOTIFY viewChanged)
    Q_PROPERTY(bool fitMode READ fitMode NOTIFY viewChanged)
    Q_PROPERTY(QSize pageSize READ pageSize NOTIFY pageLoaded)
    Q_PROPERTY(bool panning READ panning NOTIFY panningChanged)
public:
    explicit PageView(QQuickItem *parent = nullptr);
    ~PageView() override;

    QString source() const { return m_source; }
    void setSource(const QString &s);
    int zoomPercent() const { return qRound(m_view.zoom * 100); }
    bool fitMode() const { return m_fit; }
    QSize pageSize() const { return m_image.size(); }
    bool panning() const { return m_panning; }

    Q_INVOKABLE void fit(bool animated = true);
    Q_INVOKABLE void actualSize();
    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomOut();
    Q_INVOKABLE void setZoomPercent(double percent);

signals:
    void sourceChanged();
    void viewChanged();
    void pageLoaded();
    void panningChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;
    void geometryChange(const QRectF &g, const QRectF &old) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;

private:
    struct Loaded { QString path; QImage image; };
    double dpr() const;
    QSizeF pg() const { return m_image.size(); }
    QSizeF vw() const { return size(); }
    void apply(ViewMath::View v);
    void animateTo(ViewMath::View target, bool toFit);
    void zoomTo(double zoom, QPointF anchor, bool animated);

    QString m_source;
    QImage m_image;
    bool m_newTexture = false;
    ViewMath::View m_view;
    bool m_fit = true;
    bool m_panning = false;
    QPointF m_panFrom;
    ViewMath::View m_panView;
    QVariantAnimation m_anim;
    ViewMath::View m_animFrom, m_animTo;
    QFutureWatcher<Loaded> m_loader;
    QElapsedTimer m_readTimer;
    std::atomic_bool m_freshFrame{false};   // новая страница отдана видеокарте — следующий кадр её покажет
    QMetaObject::Connection m_swapConn;
};
