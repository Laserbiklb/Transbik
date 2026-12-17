#include "GpuCompositor.h"
#include "Compositor.h"
#include "Effects.h"
#include <QFile>

namespace {
QShader loadShader(const QString &name) {
    QFile f(name);
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

// То же, что блок buf в shaders/blend.frag (std140)
struct Ubo {
    float srcRect[4];
    float maskRect[4];
    float opacity;
    float maskOutside;
    qint32 mode;
    qint32 op;
    qint32 hasMask;
    qint32 seed;
    qint32 adjust;
    qint32 adjustFlag;
    float adjA[4];
    float adjB[4];
};
static_assert(sizeof(Ubo) == 96);
}

GpuCompositor::GpuCompositor(QRhi *rhi) : m_rhi(rhi), m_fx(std::make_unique<Effects::Cache>()), m_tr(std::make_unique<Transform::Cache>()) {
    m_vs = loadShader(QStringLiteral(":/shaders/full.vert.qsb"));
    m_fs = loadShader(QStringLiteral(":/shaders/blend.frag.qsb"));
    if (!m_vs.isValid() || !m_fs.isValid()) {
        qWarning("Шейдеры наложения не загрузились");
        return;
    }
    m_format = rhi->isTextureFormatSupported(QRhiTexture::RGBA32F, QRhiTexture::RenderTarget) ? QRhiTexture::RGBA32F : QRhiTexture::RGBA16F;
    static const float tri[] = {-1, -1, 3, -1, -1, 3};
    m_vbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof tri));
    m_sampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                    QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_dummy.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    m_dummyMask.reset(rhi->newTexture(QRhiTexture::R8, QSize(1, 1)));
    m_ok = m_vbuf->create() && m_sampler->create() && m_dummy->create() && m_dummyMask->create();
    if (!m_ok) {
        qWarning("Видеокарта не дала создать основу для наложения слоёв");
        return;
    }
    QRhiResourceUpdateBatch *u = rhi->nextResourceUpdateBatch();
    u->uploadStaticBuffer(m_vbuf.get(), tri);
    QImage one(1, 1, QImage::Format_RGBA8888);
    one.fill(Qt::transparent);
    u->uploadTexture(m_dummy.get(), one);
    QImage white(1, 1, QImage::Format_Grayscale8);
    white.fill(255);
    u->uploadTexture(m_dummyMask.get(), white);
    m_updates = u;
}

int GpuCompositor::effectsComputed() const { return m_fx->computed(); }
int GpuCompositor::transformsComputed() const { return m_tr->computed(); }

GpuCompositor::~GpuCompositor() {
    if (m_updates)
        m_updates->release();
}

bool GpuCompositor::ensure(QSize page) {
    if (page == m_page && m_out)
        return true;
    m_page = page;
    m_targets.clear();
    m_pipe.reset();
    m_outPipe.reset();
    m_out.reset(m_rhi->newTexture(QRhiTexture::RGBA8, page, 1,
                                  QRhiTexture::RenderTarget | QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips | QRhiTexture::UsedAsTransferSource));
    if (!m_out->create())
        return false;
    QRhiTextureRenderTargetDescription d{QRhiColorAttachment(m_out.get())};
    m_outRt.reset(m_rhi->newTextureRenderTarget(d));
    m_outRp.reset(m_outRt->newCompatibleRenderPassDescriptor());
    m_outRt->setRenderPassDescriptor(m_outRp.get());
    return m_outRt->create();
}

GpuCompositor::Target *GpuCompositor::acquire() {
    for (auto &t : m_targets)
        if (!t->busy) {
            t->busy = true;
            return t.get();
        }
    auto t = std::make_unique<Target>();
    t->tex.reset(m_rhi->newTexture(m_format, m_page, 1, QRhiTexture::RenderTarget));
    if (!t->tex->create())
        return nullptr;
    QRhiTextureRenderTargetDescription d{QRhiColorAttachment(t->tex.get())};
    t->rt.reset(m_rhi->newTextureRenderTarget(d));
    t->rp.reset(t->rt->newCompatibleRenderPassDescriptor());
    t->rt->setRenderPassDescriptor(t->rp.get());
    if (!t->rt->create())
        return nullptr;
    t->busy = true;
    m_targets.push_back(std::move(t));
    return m_targets.back().get();
}

QRhiTexture *GpuCompositor::textureFor(const QImage &image, bool gray) {
    const qint64 key = image.cacheKey();
    auto it = m_textures.find(key);
    if (it == m_textures.end()) {
        Cached c;
        c.tex.reset(m_rhi->newTexture(gray ? QRhiTexture::R8 : QRhiTexture::RGBA8, image.size()));
        if (!c.tex->create())
            return gray ? m_dummyMask.get() : m_dummy.get();
        if (!m_updates)
            m_updates = m_rhi->nextResourceUpdateBatch();
        const QImage::Format want = gray ? QImage::Format_Grayscale8 : QImage::Format_RGBA8888;
        m_updates->uploadTexture(c.tex.get(), image.format() == want ? image : image.convertToFormat(want));
        it = m_textures.emplace(key, std::move(c)).first;
    }
    it->second.used = m_frame;
    return it->second.tex.get();
}

void GpuCompositor::draw(QRhiTextureRenderTarget *rt, QRhiGraphicsPipeline *pipe, QRhiTexture *backdrop, QRhiTexture *src,
                         const Params &p, const QColor *clear) {
    if (size_t(m_passes) >= m_passRes.size()) {
        PassRes r;
        r.ubo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Ubo)));
        r.ubo->create();
        r.srb.reset(m_rhi->newShaderResourceBindings());
        m_passRes.push_back(std::move(r));
    }
    PassRes &res = m_passRes[size_t(m_passes++)];
    Ubo u{};
    u.srcRect[0] = float(p.srcRect.x()); u.srcRect[1] = float(p.srcRect.y());
    u.srcRect[2] = float(p.srcRect.width()); u.srcRect[3] = float(p.srcRect.height());
    QRhiTexture *mask = m_dummyMask.get();
    if (p.maskOf && p.maskOf->hasMask()) {
        const Layer &l = *p.maskOf;
        mask = textureFor(l.mask, true);
        u.maskRect[0] = float(l.maskPos.x()); u.maskRect[1] = float(l.maskPos.y());
        u.maskRect[2] = float(l.mask.width()); u.maskRect[3] = float(l.mask.height());
        u.maskOutside = l.maskOutside / 255.0f;
        u.hasMask = 1;
    }
    u.opacity = p.opacity;
    u.mode = p.mode;
    u.op = p.op;
    u.seed = qint32(p.seed);
    u.adjust = p.adjust;
    u.adjustFlag = p.adjustFlag;
    for (int i = 0; i < 4; ++i) {
        u.adjA[i] = p.adjA[i];
        u.adjB[i] = p.adjB[i];
    }
    if (!m_updates)
        m_updates = m_rhi->nextResourceUpdateBatch();
    m_updates->updateDynamicBuffer(res.ubo.get(), 0, sizeof u, &u);
    res.srb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, res.ubo.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, backdrop ? backdrop : m_dummy.get(), m_sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, src ? src : m_dummy.get(), m_sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, mask, m_sampler.get()),
    });
    res.srb->create();
    const QColor c = clear ? *clear : QColor(0, 0, 0, 0);
    m_cb->beginPass(rt, c, {1.0f, 0}, m_updates);
    m_updates = nullptr;
    if (pipe) {
        m_cb->setGraphicsPipeline(pipe);
        m_cb->setViewport(QRhiViewport(0, 0, float(m_page.width()), float(m_page.height())));
        m_cb->setShaderResources(res.srb.get());
        const QRhiCommandBuffer::VertexInput vb(m_vbuf.get(), 0);
        m_cb->setVertexInput(0, 1, &vb);
        m_cb->draw(3);
    }
    m_cb->endPass();
}

GpuCompositor::Target *GpuCompositor::pass(QRhiTexture *backdrop, QRhiTexture *src, const Params &p) {
    Target *out = acquire();
    if (!out)
        return nullptr;
    if (!m_pipe) {
        m_layoutSrb.reset(m_rhi->newShaderResourceBindings());
        m_layoutSrb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, nullptr),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, nullptr, nullptr),
            QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, nullptr, nullptr),
            QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, nullptr, nullptr),
        });
        m_layoutSrb->create();
        auto make = [&](QRhiRenderPassDescriptor *rp) {
            QRhiGraphicsPipeline *g = m_rhi->newGraphicsPipeline();
            g->setShaderStages({{QRhiShaderStage::Vertex, m_vs}, {QRhiShaderStage::Fragment, m_fs}});
            QRhiVertexInputLayout il;
            il.setBindings({{2 * sizeof(float)}});
            il.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
            g->setVertexInputLayout(il);
            g->setShaderResourceBindings(m_layoutSrb.get());
            g->setRenderPassDescriptor(rp);
            if (!g->create())
                qWarning("Видеокарта не собрала шейдер наложения");
            return g;
        };
        m_pipe.reset(make(out->rp.get()));
        m_outPipe.reset(make(m_outRp.get()));
    }
    draw(out->rt.get(), m_pipe.get(), backdrop, src, p);
    return out;
}

GpuCompositor::Target *GpuCompositor::cleared(QColor c) {
    Target *t = acquire();
    if (t)
        draw(t->rt.get(), nullptr, nullptr, nullptr, {}, &c);
    return t;
}

// Корректирующий слой: один проход — перекрасить то, что уже сложено в backdrop. Табличные коррекции отдают
// видеокарте таблицу 256×1 (дробные числа), остальные — свои числа.
GpuCompositor::Target *GpuCompositor::adjustPass(QRhiTexture *backdrop, const Layer &l, Params p) {
    using T = Adjust::Params::Type;
    p.op = 4;
    QRhiTexture *table = nullptr;
    const Adjust::Params &a = l.adjust;
    if (a.type == T::HueSaturation) {
        p.adjust = 1;
        p.adjustFlag = a.colorize ? 1 : 0;
        p.adjA[0] = a.colorize ? float(std::fmod(std::fmod(a.hue, 360.0) + 360.0, 360.0) / 360.0) : float(a.hue / 360.0);
        p.adjA[1] = float(a.colorize ? std::clamp(a.saturation, 0.0, 100.0) / 100.0 : std::clamp(a.saturation, -100.0, 100.0) / 100.0);
        p.adjA[2] = float(std::clamp(a.lightness, -100.0, 100.0) / 100.0);
    } else if (a.type == T::BlackWhite) {
        p.adjust = 2;
        p.adjA[0] = float(a.bwReds / 100.0);
        p.adjA[1] = float(a.bwYellows / 100.0);
        p.adjA[2] = float(a.bwGreens / 100.0);
        p.adjB[0] = float(a.bwCyans / 100.0);
        p.adjB[1] = float(a.bwBlues / 100.0);
        p.adjB[2] = float(a.bwMagentas / 100.0);
    } else {
        p.adjust = 0;
        // таблица строится один раз на настройки и живёт, пока ими пользуются
        const QByteArray key = Adjust::fingerprint(a);
        auto it = m_adjustTables.find(key);
        if (it == m_adjustTables.end()) {
            const Adjust::Applier ap(a);
            QImage img(256, 1, QImage::Format_RGBA32FPx4);
            float *row = reinterpret_cast<float *>(img.scanLine(0));
            for (int v = 0; v < 256; ++v) {
                for (size_t c = 0; c < 3; ++c)
                    row[v * 4 + int(c)] = ap.table()[c][size_t(v)];
                row[v * 4 + 3] = 1.0f;
            }
            if (m_adjustTables.size() > 64)
                m_adjustTables.clear();
            it = m_adjustTables.insert(key, img);
        }
        const QImage &img = it.value();
        auto found = m_textures.find(img.cacheKey());
        if (found == m_textures.end()) {
            Cached c;
            c.tex.reset(m_rhi->newTexture(QRhiTexture::RGBA32F, img.size()));
            if (c.tex->create()) {
                if (!m_updates)
                    m_updates = m_rhi->nextResourceUpdateBatch();
                m_updates->uploadTexture(c.tex.get(), img);
                found = m_textures.emplace(img.cacheKey(), std::move(c)).first;
            }
        }
        if (found == m_textures.end())
            return nullptr;
        found->second.used = m_frame;
        table = found->second.tex.get();
    }
    return pass(backdrop, table, p);
}

// Содержимое слоя без его непрозрачности, наложения и маски — в свою цель
GpuCompositor::Target *GpuCompositor::content(const Layer &l) {
    if (l.kind == Layer::Kind::Group)
        return renderList(l.children, cleared(Qt::transparent), true);
    if (l.image.isNull())
        return cleared(Qt::transparent);
    Params p;
    p.srcRect = QRect(l.pos, l.image.size());
    p.op = 3;
    return pass(nullptr, textureFor(l.image, false), p);
}

// Тот же порядок действий, что в эталоне (Compositor.cpp, renderList)
GpuCompositor::Target *GpuCompositor::renderList(const std::vector<Layer> &layers, Target *dst, bool ownsDst) {
    auto replace = [&](Target *next) {
        if (ownsDst)
            release(dst);
        dst = next;
        ownsDst = true;
    };
    const QRect whole(QPoint(0, 0), m_page);
    for (size_t i = 0; i < layers.size() && dst; ++i) {
        const Layer &base = layers[i];
        size_t j = i + 1;
        while (j < layers.size() && layers[j].clip)
            ++j;
        const bool hasClipped = j > i + 1;
        if (!base.visible || base.opacity <= 0) {
            i = j - 1;
            continue;
        }
        Params bp;
        bp.opacity = base.opacity;
        bp.mode = int(base.blend);
        bp.seed = Compositor::seedOf(base);
        bp.maskOf = &base;

        if (base.kind == Layer::Kind::Adjustment) {
            // слои с обтравкой по корректирующему слою не рисуются — как в эталоне
            if (Target *out = adjustPass(dst->tex.get(), base, bp))
                replace(out);
            i = j - 1;
            continue;
        }
        if (base.kind == Layer::Kind::Group && base.passThrough && !hasClipped) {
            if (base.opacity >= 1 && !base.hasMask()) {
                Target *r = renderList(base.children, dst, ownsDst);
                dst = r;
                ownsDst = true;
            } else {
                Target *after = renderList(base.children, dst, false);
                if (after && after != dst) {
                    bp.srcRect = whole;
                    bp.op = 2;
                    Target *out = pass(dst->tex.get(), after->tex.get(), bp);
                    release(after);
                    replace(out);
                }
            }
            i = j - 1;
            continue;
        }
        if (base.kind == Layer::Kind::Raster && !hasClipped) {
            // обычный слой — одним проходом, прямо из его картинки
            if (!base.image.isNull()) {
                bp.srcRect = QRect(base.pos, base.image.size());
                replace(pass(dst->tex.get(), textureFor(base.image, false), bp));
            }
            continue;
        }
        Target *buf = content(base);
        for (size_t c = i + 1; c < j && buf; ++c) {
            const Layer &cl = layers[c];
            if (!cl.visible || cl.opacity <= 0)
                continue;
            Params cp;
            cp.opacity = cl.opacity;
            cp.mode = int(cl.blend);
            cp.seed = Compositor::seedOf(cl);
            cp.maskOf = &cl;
            cp.op = 1;
            Target *next = nullptr;
            if (cl.kind == Layer::Kind::Adjustment) {
                next = adjustPass(buf->tex.get(), cl, cp);
                if (!next)
                    continue;
            } else if (cl.kind == Layer::Kind::Raster) {
                if (cl.image.isNull())
                    continue;
                cp.srcRect = QRect(cl.pos, cl.image.size());
                next = pass(buf->tex.get(), textureFor(cl.image, false), cp);
            } else {
                Target *cc = content(cl);
                if (!cc)
                    break;
                cp.srcRect = whole;
                next = pass(buf->tex.get(), cc->tex.get(), cp);
                release(cc);
            }
            release(buf);
            buf = next;
        }
        if (buf) {
            bp.srcRect = whole;
            Target *out = pass(dst->tex.get(), buf->tex.get(), bp);
            release(buf);
            replace(out);
        }
        i = j - 1;
    }
    return dst;
}

QRhiTexture *GpuCompositor::compose(QRhiCommandBuffer *cb, const std::vector<Layer> &layers, QSize page, QColor background) {
    if (!m_ok || page.isEmpty() || !ensure(page))
        return nullptr;
    m_cb = cb;
    m_passes = 0;
    ++m_frame;
    for (auto &t : m_targets)
        t->busy = false;
    // Запас пайплайнов создаётся при первом проходе: нужен хотя бы один
    // слои с эффектами раскладываются на обычные слои; готовые эффекты помнятся, пока слой и настройки те же
    m_fx->nextRound();
    // сначала трансформации (готовые помнятся, пока исходная картинка и настройки те же), потом эффекты
    m_tr->nextRound();
    const bool moved = Transform::anyTransforms(layers);
    m_placed = moved ? Transform::resolveAll(layers, m_tr.get()) : std::vector<Layer>();
    const std::vector<Layer> &base = moved ? m_placed : layers;
    const bool fx = Effects::anyEffects(base);
    m_expanded = fx ? Effects::expandAll(base, m_fx.get()) : std::vector<Layer>();
    Target *start = cleared(background);
    Target *result = start ? renderList(fx ? m_expanded : base, start, true) : nullptr;
    if (!result)
        return nullptr;
    if (!m_outPipe) { // слоёв не было — проходов наложения не было, пайплайны ещё не созданы
        Params none;
        none.op = 3;
        release(pass(nullptr, nullptr, none));
    }
    Params p;
    p.srcRect = QRect(QPoint(0, 0), page);
    p.op = 3;
    draw(m_outRt.get(), m_outPipe.get(), nullptr, result->tex.get(), p);
    release(result);
    QRhiResourceUpdateBatch *u = m_rhi->nextResourceUpdateBatch();
    u->generateMips(m_out.get());
    cb->resourceUpdate(u);
    // Картинки слоёв, которые не понадобились уже 30 сборок подряд, освобождаются
    for (auto it = m_textures.begin(); it != m_textures.end();)
        it = m_frame - it->second.used > 30 ? m_textures.erase(it) : std::next(it);
    return m_out.get();
}

void GpuCompositor::readBack(QRhiCommandBuffer *cb, QRhiReadbackResult *result) {
    QRhiResourceUpdateBatch *u = m_rhi->nextResourceUpdateBatch();
    u->readBackTexture(QRhiReadbackDescription(m_out.get()), result);
    cb->resourceUpdate(u);
}
