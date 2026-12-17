#pragma once
#include "core/ViewMath.h"
#include <QElapsedTimer>
#include <atomic>
#include <QFutureWatcher>
#include <QImage>
#include "engine/Layer.h"
#include <QQuickRhiItem>
#include <QTimer>
#include <QVariantAnimation>

// Страница посередине — рисует видеокарта. Масштаб как в Photoshop: 100% — настоящий размер, точка в точку;
// приблизить до 3200%; «Целиком» — вся страница в окне; отдалять можно и меньше. Колесо — шаг ×1,2 к месту
// под мышью, Shift+колесо — прокрутка. Двойной щелчок — 250% к этому месту или обратно «Целиком».
// Средняя кнопка цепляет страницу и тянет её за мышью. Переход масштаба плавный.
class PageView : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int zoomPercent READ zoomPercent NOTIFY viewChanged)
    Q_PROPERTY(bool fitMode READ fitMode NOTIFY viewChanged)
    Q_PROPERTY(QSize pageSize READ pageSize NOTIFY pageLoaded)
    Q_PROPERTY(bool panning READ panning NOTIFY panningChanged)
    // Где страница внутри элемента (в его точках, то есть в точках экрана): точка страницы (x, y) лежит в
    // (originX + x·scale, originY + y·scale) — для рамок фраз поверх страницы
    Q_PROPERTY(double originX READ originX NOTIFY viewChanged)
    Q_PROPERTY(double originY READ originY NOTIFY viewChanged)
    Q_PROPERTY(double scale READ pageScale NOTIFY viewChanged)
public:
    explicit PageView(QQuickItem *parent = nullptr);
    ~PageView() override;

    QString source() const { return m_source; }
    void setSource(const QString &s);
    int zoomPercent() const { return qRound(m_view.zoom * 100); }
    bool fitMode() const { return m_fit; }
    QSize pageSize() const { return m_image.size(); }
    bool panning() const { return m_panning; }
    double originX() const { return ViewMath::snapOffset(m_view.offset.x(), dpr()); }
    double originY() const { return ViewMath::snapOffset(m_view.offset.y(), dpr()); }
    double pageScale() const { return m_view.zoom; }

    Q_INVOKABLE void fit(bool animated = true);
    Q_INVOKABLE void actualSize();
    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomOut();
    Q_INVOKABLE void setZoomPercent(double percent);

    // Слои страницы поверх оригинала (снизу вверх). Сам оригинал — картинка из папки главы.
    void setExtraLayers(std::vector<Layer> layers);
    std::vector<Layer> layers() const;          // вся стопка: оригинал и слои поверх
    ViewMath::View view() const { return m_view; }
    quint64 docStamp() const { return m_docStamp; }
    // Масштаб, на котором вид остановился: для него страница пересчитывается точно (резко). −1 — масштаб ещё меняется.
    double settledZoom() const { return m_settledZoom; }
    QQuickRhiItemRenderer *createRenderer() override;

signals:
    void sourceChanged();
    void viewChanged();
    void pageLoaded();
    void panningChanged();

protected:
    void geometryChange(const QRectF &g, const QRectF &old) override;
    void fitBuffer();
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
    // Элемент стоит на точках экрана и меряется в них (PixelSnap); расчёты вида идут в логических точках
    QSizeF vw() const { return size() / dpr(); }
    QPointF mid() const { return QPointF(vw().width() / 2, vw().height() / 2); }
    void apply(ViewMath::View v);
    void animateTo(ViewMath::View target, bool toFit);
    void zoomTo(double zoom, QPointF anchor, bool animated);

    QString m_source;
    QImage m_image;
    std::vector<Layer> m_extra;
    quint64 m_docStamp = 0;   // растёт при каждой смене слоёв — видеокарта пересобирает страницу
    ViewMath::View m_view;
    bool m_fit = true;
    bool m_panning = false;
    QPointF m_panFrom;
    ViewMath::View m_panView;
    QVariantAnimation m_anim;
    ViewMath::View m_animFrom, m_animTo;
    QFutureWatcher<Loaded> m_loader;
    QElapsedTimer m_readTimer;
    QTimer m_settle;
    double m_settledZoom = -1;
    void zoomTouched();
    friend class PageRenderer;
    std::atomic_bool m_freshFrame{false};   // новая страница отдана видеокарте — следующий кадр её покажет
    QMetaObject::Connection m_swapConn;
};
