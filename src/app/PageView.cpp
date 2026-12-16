#include "PageView.h"
#include "App.h"
#include <QImageReader>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGTransformNode>
#include <QtConcurrent>
#include <cmath>

namespace {
constexpr int kTile = 4096; // большие страницы (длинные ленты) — кусками, чтобы влезть в текстуры видеокарты

class PageNode : public QSGTransformNode {
public:
    QList<QSGImageNode *> tiles;
};
}

PageView::PageView(QQuickItem *parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setClip(true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton);
    m_anim.setDuration(120);
    m_anim.setEasingCurve(QEasingCurve::OutCubic);
    m_anim.setStartValue(0.0);
    m_anim.setEndValue(1.0);
    connect(&m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        // Масштаб идёт по экспоненте (ровное ощущение), место страницы — вместе с ним:
        // точка под мышью при этом стоит на месте.
        const double t = v.toDouble();
        const double z = m_animFrom.zoom * std::pow(m_animTo.zoom / m_animFrom.zoom, t);
        const double k = std::abs(m_animTo.zoom - m_animFrom.zoom) < 1e-9 ? t : (z - m_animFrom.zoom) / (m_animTo.zoom - m_animFrom.zoom);
        m_view = {z, m_animFrom.offset + (m_animTo.offset - m_animFrom.offset) * k};
        emit viewChanged();
        update();
    });
    connect(&m_loader, &QFutureWatcher<Loaded>::finished, this, [this] {
        const Loaded r = m_loader.result();
        if (r.path != m_source)
            return; // пока читалась, уже открыли другую страницу
        if (r.image.isNull())
            qWarning().noquote() << "Страница не прочиталась:" << r.path;
        qInfo().noquote() << "Страница прочитана:" << m_readTimer.elapsed() << "мс ·" << r.image.width() << "×" << r.image.height();
        const bool sameSize = r.image.size() == m_image.size();
        m_image = r.image;
        m_newTexture = true;
        if (m_fit || !sameSize)
            m_anim.stop(); // иначе идущий переход масштаба доходит до конца на новой странице
        // Та же страница после правки меняется без сдвига; новая — «Целиком», если так и смотрели,
        // иначе в том же масштабе.
        if (m_fit || !sameSize)
            apply(m_fit ? ViewMath::fit(pg(), vw(), dpr())
                        : ViewMath::View{m_view.zoom, ViewMath::clampOffset(pg(), vw(), dpr(), m_view.zoom,
                              QPointF((width() - m_image.width() * m_view.zoom / dpr()) / 2, ViewMath::kPadX))});
        emit pageLoaded();
        update();
    });
}

PageView::~PageView() { m_loader.waitForFinished(); }

double PageView::dpr() const { return window() ? window()->effectiveDevicePixelRatio() : 1.0; }

void PageView::setSource(const QString &s) {
    if (s == m_source)
        return;
    m_source = s;
    emit sourceChanged();
    if (s.isEmpty()) {
        m_image = QImage();
        m_newTexture = true;
        emit pageLoaded();
        update();
        return;
    }
    m_readTimer.start();
    // Страница читается в фоне — окно не замирает
    m_loader.setFuture(QtConcurrent::run([s] {
        QImageReader r(s);
        r.setAutoTransform(true);
        QImage img = r.read();
        if (!img.isNull())
            img = img.convertToFormat(img.hasAlphaChannel() ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_RGBX8888);
        return Loaded{s, img};
    }));
}

void PageView::apply(ViewMath::View v) {
    m_view = v;
    emit viewChanged();
    update();
}

void PageView::animateTo(ViewMath::View target, bool toFit) {
    m_anim.stop();
    m_fit = toFit;
    m_animFrom = m_view;
    m_animTo = target;
    emit viewChanged();
    m_anim.start();
}

void PageView::zoomTo(double zoom, QPointF anchor, bool animated) {
    if (m_image.isNull())
        return;
    // Если переход ещё идёт, считаем от его конечной точки — быстрые щелчки колеса складываются.
    const ViewMath::View from = m_anim.state() == QAbstractAnimation::Running ? m_animTo : m_view;
    const ViewMath::View target = ViewMath::zoomAbout(pg(), vw(), dpr(), from, zoom, anchor);
    if (animated) {
        animateTo(target, false);
    } else {
        m_anim.stop();
        m_fit = false;
        apply(target);
    }
}

void PageView::fit(bool animated) {
    if (m_image.isNull())
        return;
    const ViewMath::View target = ViewMath::fit(pg(), vw(), dpr());
    if (animated) {
        animateTo(target, true);
    } else {
        m_anim.stop();
        m_fit = true;
        apply(target);
    }
}

void PageView::actualSize() { zoomTo(1.0, QPointF(width() / 2, height() / 2), true); }
void PageView::zoomIn() { zoomTo((m_anim.state() == QAbstractAnimation::Running ? m_animTo.zoom : m_view.zoom) * ViewMath::kWheelStep, QPointF(width() / 2, height() / 2), true); }
void PageView::zoomOut() { zoomTo((m_anim.state() == QAbstractAnimation::Running ? m_animTo.zoom : m_view.zoom) / ViewMath::kWheelStep, QPointF(width() / 2, height() / 2), true); }
void PageView::setZoomPercent(double percent) {
    if (percent > 0)
        zoomTo(percent / 100.0, QPointF(width() / 2, height() / 2), true);
}

// Кадр с новой страницей показан на экране — записать время от щелчка по главе (один раз на открытие)
void PageView::itemChange(ItemChange change, const ItemChangeData &data) {
    QQuickItem::itemChange(change, data);
    if (change != ItemSceneChange)
        return;
    disconnect(m_swapConn);
    if (data.window)
        m_swapConn = connect(data.window, &QQuickWindow::frameSwapped, this, [this] {
            if (!m_freshFrame.exchange(false))
                return;
            const qint64 ms = App::instance()->takeOpenMs();
            if (ms >= 0 && ms < 60000)
                qInfo().noquote() << QStringLiteral("Глава открыта, первая страница показана: %1 мс от щелчка").arg(ms);
        }, Qt::QueuedConnection);
}

void PageView::geometryChange(const QRectF &g, const QRectF &old) {
    QQuickItem::geometryChange(g, old);
    if (m_image.isNull() || g.size() == old.size())
        return;
    m_anim.stop();
    if (m_fit)
        apply(ViewMath::fit(pg(), vw(), dpr()));
    else // окно растёт во все стороны от центра страницы
        apply(ViewMath::pan(pg(), vw(), dpr(), m_view, QPointF((g.width() - old.width()) / 2, (g.height() - old.height()) / 2)));
}

void PageView::wheelEvent(QWheelEvent *e) {
    if (m_image.isNull())
        return;
    const QPoint d = e->angleDelta();
    if (e->modifiers() & Qt::ShiftModifier) { // Shift+колесо — обычная прокрутка
        m_anim.stop();
        m_fit = false;
        const double step = (d.y() != 0 ? d.y() : d.x()) / 120.0 * 80.0;
        apply(ViewMath::pan(pg(), vw(), dpr(), m_view, QPointF(0, step)));
    } else if (d.y() != 0) {
        const double from = m_anim.state() == QAbstractAnimation::Running ? m_animTo.zoom : m_view.zoom;
        zoomTo(from * std::pow(ViewMath::kWheelStep, d.y() / 120.0), e->position(), true);
    }
    e->accept();
}

void PageView::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::MiddleButton && !m_image.isNull()) {
        m_anim.stop();
        m_panning = true;
        m_panFrom = e->position();
        m_panView = m_view;
        setCursor(Qt::ClosedHandCursor); // курсор — «рука»
        emit panningChanged();
    }
    e->accept();
}

void PageView::mouseMoveEvent(QMouseEvent *e) {
    if (!m_panning)
        return;
    m_fit = false;
    apply(ViewMath::pan(pg(), vw(), dpr(), m_panView, e->position() - m_panFrom));
}

void PageView::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::MiddleButton && m_panning) {
        m_panning = false;
        unsetCursor();
        emit panningChanged();
    }
}

void PageView::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton || m_image.isNull())
        return;
    if (m_fit)
        zoomTo(2.5, e->position(), true);
    else
        fit(true);
}

QSGNode *PageView::updatePaintNode(QSGNode *old, UpdatePaintNodeData *) {
    auto *root = static_cast<PageNode *>(old);
    if (!root)
        root = new PageNode;
    if (m_newTexture) {
        m_newTexture = false;
        if (!m_image.isNull())
            m_freshFrame = true;
        for (QSGImageNode *t : std::as_const(root->tiles)) {
            root->removeChildNode(t);
            delete t;
        }
        root->tiles.clear();
        for (int y = 0; y < m_image.height(); y += kTile) {
            for (int x = 0; x < m_image.width(); x += kTile) {
                const QRect r(x, y, qMin(kTile, m_image.width() - x), qMin(kTile, m_image.height() - y));
                QSGTexture *tex = window()->createTextureFromImage(r.size() == m_image.size() ? m_image : m_image.copy(r),
                                                                   QQuickWindow::TextureHasMipmaps);
                auto *node = window()->createImageNode();
                node->setTexture(tex);
                node->setMipmapFiltering(QSGTexture::Linear);
                node->setOwnsTexture(true);
                node->setRect(r);
                root->appendChildNode(node);
                root->tiles << node;
            }
        }
    }
    // Мельче 100% — сглаживание с мип-картами (без ряби; на 100% и крупнее видеокарта сама берёт полный размер);
    // крупнее 200% — точки квадратиками, как в Photoshop.
    const bool pixels = m_view.zoom >= 2.0;
    for (QSGImageNode *t : std::as_const(root->tiles))
        t->setFiltering(pixels ? QSGTexture::Nearest : QSGTexture::Linear);
    const double k = dpr();
    QMatrix4x4 m;
    m.translate(float(std::round(m_view.offset.x() * k) / k), float(std::round(m_view.offset.y() * k) / k));
    m.scale(float(m_view.zoom / k));
    root->setMatrix(m);
    return root;
}
