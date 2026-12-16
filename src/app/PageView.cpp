#include "PageView.h"
#include "App.h"
#include <QImageReader>
#include <QQuickWindow>
#include "engine/GpuCompositor.h"
#include <QtConcurrent>
#include <cmath>
#include <rhi/qrhi.h>

PageView::PageView(QQuickItem *parent) : QQuickRhiItem(parent) {
    setAlphaBlending(true);
    setClip(true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton);
    // Масштаб перестал меняться — через мгновение страница пересчитывается точно под размер на экране
    m_settle.setSingleShot(true);
    m_settle.setInterval(140);
    connect(&m_settle, &QTimer::timeout, this, [this] {
        m_settledZoom = m_view.zoom;
        update();
    });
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
        if (t >= 1.0)
            m_view = m_animTo; // конец перехода — ровно заданный масштаб (100% — это точно 1, а не 0,99999…)
        zoomTouched();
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
        ++m_docStamp;
        if (m_fit || !sameSize)
            m_anim.stop(); // иначе идущий переход масштаба доходит до конца на новой странице
        // Та же страница после правки меняется без сдвига; новая — «Целиком», если так и смотрели,
        // иначе в том же масштабе.
        if (m_fit || !sameSize)
            apply(m_fit ? ViewMath::fit(pg(), vw(), dpr())
                        : ViewMath::View{m_view.zoom, ViewMath::clampOffset(pg(), vw(), dpr(), m_view.zoom,
                              QPointF((vw().width() - m_image.width() * m_view.zoom / dpr()) / 2, ViewMath::kPadX))});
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
        ++m_docStamp;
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
            img = img.convertToFormat(QImage::Format_RGBA8888); // слои хранятся без умножения на прозрачность
        return Loaded{s, img};
    }));
}

void PageView::zoomTouched() {
    if (m_view.zoom == m_settledZoom)
        return; // масштаб тот же (страницу только двигают) — точная картинка остаётся
    m_settledZoom = -1;
    if (m_view.zoom < 1.0)
        m_settle.start();
    else
        m_settle.stop();
}

void PageView::apply(ViewMath::View v) {
    m_view = v;
    zoomTouched();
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

void PageView::actualSize() { zoomTo(1.0, mid(), true); }
void PageView::zoomIn() { zoomTo((m_anim.state() == QAbstractAnimation::Running ? m_animTo.zoom : m_view.zoom) * ViewMath::kWheelStep, mid(), true); }
void PageView::zoomOut() { zoomTo((m_anim.state() == QAbstractAnimation::Running ? m_animTo.zoom : m_view.zoom) / ViewMath::kWheelStep, mid(), true); }
void PageView::setZoomPercent(double percent) {
    if (percent > 0)
        zoomTo(percent / 100.0, mid(), true);
}

// Кадр с новой страницей показан на экране — записать время от щелчка по главе (один раз на открытие)
// Холст просмотра — ровно столько точек экрана, сколько занимает элемент. Иначе при масштабе Windows
// 125% или 175% холст выходит на точку больше или меньше и растягивается: страница мылится.
void PageView::fitBuffer() {
    // Элемент меряется прямо в точках экрана (см. PixelSnap): холст — один к одному
    const int w = qMax(1, int(std::lround(width()))), h = qMax(1, int(std::lround(height())));
    if (fixedColorBufferWidth() != w)
        setFixedColorBufferWidth(w);
    if (fixedColorBufferHeight() != h)
        setFixedColorBufferHeight(h);
}

void PageView::itemChange(ItemChange change, const ItemChangeData &data) {
    QQuickRhiItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange)
        fitBuffer();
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
    QQuickRhiItem::geometryChange(g, old);
    fitBuffer();
    if (m_image.isNull() || g.size() == old.size())
        return;
    m_anim.stop();
    if (m_fit)
        apply(ViewMath::fit(pg(), vw(), dpr()));
    else // окно растёт во все стороны от центра страницы
        apply(ViewMath::pan(pg(), vw(), dpr(), m_view, QPointF((g.width() - old.width()) / 2, (g.height() - old.height()) / 2) / dpr()));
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
        zoomTo(from * std::pow(ViewMath::kWheelStep, d.y() / 120.0), (e->position() / dpr()), true);
    }
    e->accept();
}

void PageView::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::MiddleButton && !m_image.isNull()) {
        m_anim.stop();
        m_panning = true;
        m_panFrom = (e->position() / dpr());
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
    apply(ViewMath::pan(pg(), vw(), dpr(), m_panView, (e->position() / dpr()) - m_panFrom));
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
        zoomTo(2.5, (e->position() / dpr()), true);
    else
        fit(true);
}

void PageView::setExtraLayers(std::vector<Layer> layers) {
    m_extra = std::move(layers);
    ++m_docStamp;
    update();
}

std::vector<Layer> PageView::layers() const {
    std::vector<Layer> all;
    if (!m_image.isNull()) {
        Layer original;
        original.id = QStringLiteral("original");
        original.role = QStringLiteral("original");
        original.name = QStringLiteral("Оригинал");
        original.image = m_image;
        all.push_back(std::move(original));
    }
    all.insert(all.end(), m_extra.begin(), m_extra.end());
    return all;
}

// ---------------------------------------------------------------------------------------------------------
// Показ: слои складываются на видеокарте в картинку страницы (только когда слои менялись), а каждый кадр
// эта картинка просто рисуется с нужным масштабом и сдвигом.
// Очень высокие страницы (длинные ленты) не влезают в одну картинку видеокарты — они собираются полосами.
namespace {
struct ViewUbo {
    float mvp[16];
    float rect[4];
    float bias;
    float pad[3];
};
struct ResampleUbo { // блок buf в shaders/resample.frag
    float levelSize[2];
    float step[2];
    float startRow;
    qint32 level;
    float pad[2];
};

// Кусок слоя, попадающий в полосу страницы [y0, y0 + h): картинка обрезается, место пересчитывается
void cropInto(const Layer &src, int y0, int h, int pageW, Layer &dst, QHash<QPair<qint64, int>, QImage> &cache, QSet<QPair<qint64, int>> &used) {
    dst = src;
    auto crop = [&](QImage &img, QPoint &pos) {
        if (img.isNull())
            return;
        const QRect have(pos, img.size());
        const QRect want = have.intersected(QRect(0, y0, qMax(pageW, have.right() + 1), h));
        if (want.isEmpty()) {
            img = QImage();
            return;
        }
        if (want != have) {
            const QPair<qint64, int> key(img.cacheKey(), y0);
            used.insert(key);
            auto it = cache.find(key);
            if (it == cache.end())
                it = cache.insert(key, img.copy(want.translated(-pos)));
            img = *it;
        }
        pos = QPoint(want.x(), want.y() - y0);
    };
    crop(dst.image, dst.pos);
    QPoint mp = dst.maskPos;
    crop(dst.mask, mp);
    if (dst.mask.isNull() && !src.mask.isNull()) { // маска целиком вне полосы: действует её «остальное»
        dst.mask = QImage(1, 1, QImage::Format_Grayscale8);
        dst.mask.fill(src.maskOutside);
        mp = QPoint(-10, -10);
    }
    dst.maskPos = mp;
    dst.children.clear();
    for (const Layer &c : src.children) {
        Layer cc;
        cropInto(c, y0, h, pageW, cc, cache, used);
        dst.children.push_back(std::move(cc));
    }
}
}

class PageRenderer : public QQuickRhiItemRenderer {
public:
    void initialize(QRhiCommandBuffer *) override {
        if (m_rhi != rhi()) { // видеокарта сменилась или окно пересоздано — всё своё собираем заново
            m_rhi = rhi();
            m_bands.clear();
            m_pipe.reset();
            m_resamplePipe.reset();
            m_resampleLayout.reset();
            m_triBuf.reset();
            m_srbLayout.reset();
            m_vbuf.reset();
            for (auto &s : m_samplers)
                s.reset();
            m_composed = 0;
        }
        if (!m_vbuf) {
            static const float quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
            m_vbuf.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof quad));
            m_vbuf->create();
            m_initial = m_rhi->nextResourceUpdateBatch();
            m_initial->uploadStaticBuffer(m_vbuf.get(), quad);
            using S = QRhiSampler;
            m_samplers[0].reset(m_rhi->newSampler(S::Linear, S::Linear, S::Linear, S::ClampToEdge, S::ClampToEdge));   // мельче 100%
            m_samplers[1].reset(m_rhi->newSampler(S::Linear, S::Linear, S::None, S::ClampToEdge, S::ClampToEdge));     // 100–200%
            m_samplers[2].reset(m_rhi->newSampler(S::Nearest, S::Nearest, S::None, S::ClampToEdge, S::ClampToEdge));   // крупнее 200% — точки квадратиками
            for (auto &s : m_samplers)
                s->create();
        }
        if (m_pipe && m_pipeRp != renderTarget()->renderPassDescriptor()->serializedFormat()) {
            m_pipe.reset();
        }
    }

    void synchronize(QQuickRhiItem *rhiItem) override {
        auto *item = static_cast<PageView *>(rhiItem);
        m_view = item->view();
        m_settledZoom = item->settledZoom();
        m_itemSize = item->size() / (item->window() ? item->window()->effectiveDevicePixelRatio() : 1.0); // в логических точках
        m_dpr = item->window() ? item->window()->effectiveDevicePixelRatio() : 1.0;
        if (item->docStamp() != m_stamp) {
            m_stamp = item->docStamp();
            m_layers = item->layers();
            m_page = item->pageSize();
            m_item = item;
        }
    }

    void render(QRhiCommandBuffer *cb) override {
        QRhiResourceUpdateBatch *u = m_initial ? m_initial : m_rhi->nextResourceUpdateBatch();
        m_initial = nullptr;
        if (m_composed != m_stamp)
            compose(cb);
        // Точная картинка для масштаба мельче 100%: когда масштаб остановился
        const bool exact = m_view.zoom < 1.0 && m_settledZoom == m_view.zoom && !m_bands.empty();
        if (exact)
            for (Band &b : m_bands)
                if (b.texture && (b.exactZoom != m_view.zoom || b.exactStamp != m_composed))
                    resample(cb, b, u);
        const QSize out = renderTarget()->pixelSize();
        if (!m_pipe && !m_bands.empty())
            makePipeline();
        // Вид: страница в точках окна; сдвиг — на целую точку экрана, чтобы на 100% картинка была точка в точку
        const double k = m_dpr;
        const double ox = ViewMath::snapOffset(m_view.offset.x(), k) / k, oy = ViewMath::snapOffset(m_view.offset.y(), k) / k;
        const double scale = m_view.zoom / k;
        const int filter = m_view.zoom < 1.0 ? 0 : m_view.zoom < 2.0 ? 1 : 2;
        QMatrix4x4 mvp = m_rhi->clipSpaceCorrMatrix();
        mvp.ortho(0, float(m_itemSize.width()), float(m_itemSize.height()), 0, -1, 1);
        for (Band &b : m_bands) {
            if (!b.texture)
                continue;
            ViewUbo ubo;
            memcpy(ubo.mvp, mvp.constData(), sizeof ubo.mvp);
            const bool useExact = exact && b.exact && b.exactZoom == m_view.zoom && b.exactStamp == m_composed;
            QRhiTexture *tex = useExact ? b.exact.get() : b.texture;
            const int f = useExact ? 2 : filter; // точная картинка кладётся точка в точку
            ubo.rect[0] = float(ox);
            if (useExact) {
                ubo.rect[1] = float(oy + b.exactRow / k);
                ubo.rect[2] = float(b.exact->pixelSize().width() / k);
                ubo.rect[3] = float(b.exact->pixelSize().height() / k);
            } else {
                ubo.rect[1] = float(oy + b.y0 * scale);
                ubo.rect[2] = float(m_page.width() * scale);
                ubo.rect[3] = float(b.h * scale);
            }
            ubo.bias = !useExact && filter == 0 ? -0.5f : 0.0f;
            u->updateDynamicBuffer(b.ubo.get(), 0, sizeof ubo, &ubo);
            if (b.boundTexture != tex || b.boundFilter != f) {
                b.srb->setBindings({
                    QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, b.ubo.get()),
                    QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, tex, m_samplers[f].get()),
                });
                b.srb->create();
                b.boundTexture = tex;
                b.boundFilter = f;
            }
        }
        cb->beginPass(renderTarget(), QColor(0, 0, 0, 0), {1.0f, 0}, u);
        if (m_pipe) {
            cb->setGraphicsPipeline(m_pipe.get());
            cb->setViewport(QRhiViewport(0, 0, float(out.width()), float(out.height())));
            const QRhiCommandBuffer::VertexInput vb(m_vbuf.get(), 0);
            cb->setVertexInput(0, 1, &vb);
            for (Band &b : m_bands) {
                if (!b.texture)
                    continue;
                cb->setShaderResources(b.srb.get());
                cb->draw(4);
            }
        }
        cb->endPass();
        if (m_fresh && m_item) { // новая страница нарисована — следующий показанный кадр её содержит
            m_fresh = false;
            m_item->m_freshFrame = true;
        }
    }

private:
    struct Band {
        int y0 = 0, h = 0;
        std::unique_ptr<GpuCompositor> gpu;
        QRhiTexture *texture = nullptr;
        std::unique_ptr<QRhiBuffer> ubo;
        std::unique_ptr<QRhiShaderResourceBindings> srb;
        QRhiTexture *boundTexture = nullptr;
        int boundFilter = -1;
        // Точная картинка полосы для масштаба мельче 100%
        std::unique_ptr<QRhiTexture> exact;
        std::unique_ptr<QRhiTextureRenderTarget> exactRt;
        std::unique_ptr<QRhiRenderPassDescriptor> exactRp;
        std::unique_ptr<QRhiBuffer> exactUbo;
        std::unique_ptr<QRhiShaderResourceBindings> exactSrb;
        double exactZoom = -1;
        quint64 exactStamp = 0;
        int exactRow = 0;   // с какой строки экрана (от верха страницы) начинается полоса
    };

    void resample(QRhiCommandBuffer *cb, Band &b, QRhiResourceUpdateBatch *&u) {
        const double z = m_view.zoom;
        const int row0 = int(std::lround(b.y0 * z)), row1 = int(std::lround((b.y0 + b.h) * z));
        const QSize size(qMax(1, int(std::lround(m_page.width() * z))), qMax(1, row1 - row0));
        const QSize full = b.texture->pixelSize();
        // Копия, которая не мельче нужного размера: уменьшать приходится меньше чем вдвое
        int level = qMax(0, int(std::floor(std::log2(1.0 / z))));
        const int maxLevel = int(std::floor(std::log2(double(qMax(full.width(), full.height())))));
        level = qMin(level, maxLevel);
        QSize ls(qMax(1, full.width() >> level), qMax(1, full.height() >> level));
        while (level > 0 && (ls.width() < size.width() || ls.height() < size.height())) {
            --level;
            ls = QSize(qMax(1, full.width() >> level), qMax(1, full.height() >> level));
        }
        if (!b.exact || b.exact->pixelSize() != size) {
            b.exact.reset(m_rhi->newTexture(QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget));
            if (!b.exact->create()) { b.exact.reset(); return; }
            QRhiTextureRenderTargetDescription d{QRhiColorAttachment(b.exact.get())};
            b.exactRt.reset(m_rhi->newTextureRenderTarget(d));
            b.exactRp.reset(b.exactRt->newCompatibleRenderPassDescriptor());
            b.exactRt->setRenderPassDescriptor(b.exactRp.get());
            b.exactRt->create();
            b.boundTexture = nullptr;
        }
        if (!b.exactUbo) {
            b.exactUbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ResampleUbo)));
            b.exactUbo->create();
            b.exactSrb.reset(m_rhi->newShaderResourceBindings());
        }
        if (!m_resamplePipe) {
            QFile vf(QStringLiteral(":/shaders/full.vert.qsb")), ff(QStringLiteral(":/shaders/resample.frag.qsb"));
            if (!vf.open(QIODevice::ReadOnly) || !ff.open(QIODevice::ReadOnly)) {
                qWarning("Шейдер точного уменьшения не загрузился");
                return;
            }
            static const float tri[] = {-1, -1, 3, -1, -1, 3};
            m_triBuf.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof tri));
            m_triBuf->create();
            u->uploadStaticBuffer(m_triBuf.get(), tri);
            m_resampleLayout.reset(m_rhi->newShaderResourceBindings());
            m_resampleLayout->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, nullptr),
                QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, nullptr, nullptr),
            });
            m_resampleLayout->create();
            m_resamplePipe.reset(m_rhi->newGraphicsPipeline());
            m_resamplePipe->setShaderStages({{QRhiShaderStage::Vertex, QShader::fromSerialized(vf.readAll())},
                                             {QRhiShaderStage::Fragment, QShader::fromSerialized(ff.readAll())}});
            QRhiVertexInputLayout il;
            il.setBindings({{2 * sizeof(float)}});
            il.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
            m_resamplePipe->setVertexInputLayout(il);
            m_resamplePipe->setShaderResourceBindings(m_resampleLayout.get());
            m_resamplePipe->setRenderPassDescriptor(b.exactRp.get());
            if (!m_resamplePipe->create()) {
                qWarning("Видеокарта не собрала шейдер точного уменьшения");
                m_resamplePipe.reset();
                return;
            }
        }
        ResampleUbo ubo{};
        ubo.levelSize[0] = float(ls.width());
        ubo.levelSize[1] = float(ls.height());
        // точка экрана → точка страницы (÷ масштаб) → точка копии (× размер копии ÷ размер полосы)
        ubo.step[0] = float(double(ls.width()) / full.width() / z);
        ubo.step[1] = float(double(ls.height()) / full.height() / z);
        ubo.startRow = float(row0 - b.y0 * z); // сдвиг полосы: её первая строка экрана относительно её же начала
        ubo.level = level;
        u->updateDynamicBuffer(b.exactUbo.get(), 0, sizeof ubo, &ubo);
        b.exactSrb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, b.exactUbo.get()),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, b.texture, m_samplers[0].get()),
        });
        b.exactSrb->create();
        cb->beginPass(b.exactRt.get(), QColor(0, 0, 0, 0), {1.0f, 0}, u);
        u = m_rhi->nextResourceUpdateBatch();
        cb->setGraphicsPipeline(m_resamplePipe.get());
        cb->setViewport(QRhiViewport(0, 0, float(size.width()), float(size.height())));
        cb->setShaderResources(b.exactSrb.get());
        const QRhiCommandBuffer::VertexInput vb(m_triBuf.get(), 0);
        cb->setVertexInput(0, 1, &vb);
        cb->draw(3);
        cb->endPass();
        b.exactZoom = z;
        b.exactStamp = m_composed;
        b.exactRow = row0;
    }

    void compose(QRhiCommandBuffer *cb) {
        m_composed = m_stamp;
        m_fresh = !m_page.isEmpty();
        const int maxSize = m_rhi->resourceLimit(QRhi::TextureSizeMax);
        int limit = maxSize;
        const int forced = qEnvironmentVariableIntValue("TRANSBIK_BAND_HEIGHT"); // для проверки полос на обычных страницах
        if (forced > 0)
            limit = qMin(limit, forced);
        if (m_page.isEmpty() || m_page.width() > maxSize) {
            if (!m_page.isEmpty())
                qWarning("Страница шире, чем умеет видеокарта (%d точек) — не показана", maxSize);
            m_bands.clear();
            return;
        }
        const int count = (m_page.height() + limit - 1) / limit;
        if (int(m_bands.size()) != count) {
            m_bands.clear();
            m_bands.resize(size_t(count));
        }
        QSet<QPair<qint64, int>> used;
        for (int i = 0; i < count; ++i) {
            Band &b = m_bands[size_t(i)];
            b.y0 = i * limit;
            b.h = qMin(limit, m_page.height() - b.y0);
            if (!b.gpu) {
                b.gpu = std::make_unique<GpuCompositor>(m_rhi);
                b.ubo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ViewUbo)));
                b.ubo->create();
                b.srb.reset(m_rhi->newShaderResourceBindings());
            }
            if (count == 1) {
                b.texture = b.gpu->compose(cb, m_layers, m_page);
            } else {
                std::vector<Layer> part;
                for (const Layer &l : m_layers) {
                    Layer c;
                    cropInto(l, b.y0, b.h, m_page.width(), c, m_crops, used);
                    part.push_back(std::move(c));
                }
                b.texture = b.gpu->compose(cb, part, QSize(m_page.width(), b.h));
            }
            if (!b.texture)
                qWarning("Видеокарта не собрала страницу (полоса %d)", i);
        }
        for (auto it = m_crops.begin(); it != m_crops.end();)
            it = used.contains(it.key()) ? std::next(it) : m_crops.erase(it);
    }

    void makePipeline() {
        QFile vf(QStringLiteral(":/shaders/view.vert.qsb")), ff(QStringLiteral(":/shaders/view.frag.qsb"));
        if (!vf.open(QIODevice::ReadOnly) || !ff.open(QIODevice::ReadOnly)) {
            qWarning("Шейдеры показа страницы не загрузились");
            return;
        }
        m_srbLayout.reset(m_rhi->newShaderResourceBindings());
        m_srbLayout->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, nullptr),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, nullptr, nullptr),
        });
        m_srbLayout->create();
        m_pipe.reset(m_rhi->newGraphicsPipeline());
        m_pipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        m_pipe->setShaderStages({{QRhiShaderStage::Vertex, QShader::fromSerialized(vf.readAll())},
                                 {QRhiShaderStage::Fragment, QShader::fromSerialized(ff.readAll())}});
        QRhiVertexInputLayout il;
        il.setBindings({{2 * sizeof(float)}});
        il.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
        m_pipe->setVertexInputLayout(il);
        m_pipe->setShaderResourceBindings(m_srbLayout.get());
        m_pipe->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        m_pipeRp = renderTarget()->renderPassDescriptor()->serializedFormat();
        if (!m_pipe->create()) {
            qWarning("Видеокарта не собрала шейдер показа страницы");
            m_pipe.reset();
        }
    }

    QRhi *m_rhi = nullptr;
    PageView *m_item = nullptr;
    std::vector<Layer> m_layers;
    QSize m_page;
    ViewMath::View m_view;
    QSizeF m_itemSize;
    double m_dpr = 1;
    quint64 m_stamp = 0, m_composed = 0;
    bool m_fresh = false;
    std::vector<Band> m_bands;
    QHash<QPair<qint64, int>, QImage> m_crops;
    std::unique_ptr<QRhiBuffer> m_vbuf;
    std::unique_ptr<QRhiSampler> m_samplers[3];
    std::unique_ptr<QRhiShaderResourceBindings> m_srbLayout;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipe;
    QVector<quint32> m_pipeRp;
    std::unique_ptr<QRhiBuffer> m_triBuf;
    std::unique_ptr<QRhiShaderResourceBindings> m_resampleLayout;
    std::unique_ptr<QRhiGraphicsPipeline> m_resamplePipe;
    double m_settledZoom = -1;
    QRhiResourceUpdateBatch *m_initial = nullptr;
};

QQuickRhiItemRenderer *PageView::createRenderer() { return new PageRenderer; }
