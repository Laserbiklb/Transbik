#pragma once
#include "Layer.h"
#include "LayerTransform.h"
#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QImage>
#include <QSize>
#include <rhi/qrhi.h>
#include <memory>
#include <unordered_map>
#include <vector>

// Складывает слои страницы на видеокарте — для показа. Результат тот же, что у эталона (Compositor::flatten):
// это проверяет автотест. Работает внутри кадра QRhi (окно программы или кадр «за экраном» в тестах).
namespace Effects { class Cache; }

class GpuCompositor {
public:
    explicit GpuCompositor(QRhi *rhi);
    ~GpuCompositor();
    GpuCompositor(const GpuCompositor &) = delete;
    GpuCompositor &operator=(const GpuCompositor &) = delete;

    bool isValid() const { return m_ok; }
    // Сложить слои (снизу вверх). Возвращает картинку страницы на видеокарте: RGBA 8 бит без умножения
    // на прозрачность, с уменьшенными копиями (для показа мельче 100%). Живёт до следующего вызова.
    QRhiTexture *compose(QRhiCommandBuffer *cb, const std::vector<Layer> &layers, QSize page, QColor background = Qt::transparent);
    // Прочитать результат обратно в память (для тестов и сверки). Вызывать в том же кадре после compose;
    // картинка готова после конца кадра.
    void readBack(QRhiCommandBuffer *cb, QRhiReadbackResult *result);
    int passCount() const { return m_passes; }
    int transformsComputed() const;              // сколько раз трансформации слоёв считались заново (для проверок)
    int effectsComputed() const;                 // сколько раз эффекты слоёв считались заново (для проверок)   // сколько проходов занял последний compose

private:
    struct Target {
        std::unique_ptr<QRhiTexture> tex;
        std::unique_ptr<QRhiTextureRenderTarget> rt;
        std::unique_ptr<QRhiRenderPassDescriptor> rp;
        bool busy = false;
    };
    struct PassRes {
        std::unique_ptr<QRhiBuffer> ubo;
        std::unique_ptr<QRhiShaderResourceBindings> srb;
    };
    struct Cached {
        std::unique_ptr<QRhiTexture> tex;
        quint64 used = 0;
    };
    struct Params {
        QRect srcRect;
        float opacity = 1;
        int mode = 0, op = 0;
        quint32 seed = 0;
        const Layer *maskOf = nullptr;
        int adjust = 0, adjustFlag = 0;
        float adjA[4] = {0, 0, 0, 0}, adjB[4] = {0, 0, 0, 0};
    };

    bool ensure(QSize page);
    Target *acquire();
    void release(Target *t) { if (t) t->busy = false; }
    Target *cleared(QColor c);
    QRhiTexture *textureFor(const QImage &image, bool gray);
    Target *pass(QRhiTexture *backdrop, QRhiTexture *src, const Params &p);
    void draw(QRhiTextureRenderTarget *rt, QRhiGraphicsPipeline *pipe, QRhiTexture *backdrop, QRhiTexture *src, const Params &p,
              const QColor *clear = nullptr);
    Target *renderList(const std::vector<Layer> &layers, Target *dst, bool ownsDst);
    Target *content(const Layer &l);
    Target *adjustPass(QRhiTexture *backdrop, const Layer &l, Params p);

    QRhi *m_rhi;
    bool m_ok = false;
    QRhiCommandBuffer *m_cb = nullptr;
    QRhiResourceUpdateBatch *m_updates = nullptr;
    QSize m_page;
    QRhiTexture::Format m_format = QRhiTexture::RGBA16F;
    std::vector<std::unique_ptr<Target>> m_targets;
    std::vector<PassRes> m_passRes;
    int m_passes = 0;
    quint64 m_frame = 0;
    std::unordered_map<qint64, Cached> m_textures;
    std::unique_ptr<QRhiBuffer> m_vbuf;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiTexture> m_dummy, m_dummyMask;
    std::unique_ptr<QRhiShaderResourceBindings> m_layoutSrb;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipe, m_outPipe;
    std::unique_ptr<QRhiTexture> m_out;
    std::unique_ptr<QRhiTextureRenderTarget> m_outRt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_outRp;
    QShader m_vs, m_fs;
    std::unique_ptr<Effects::Cache> m_fx;
    std::vector<Layer> m_expanded;
    std::unique_ptr<Transform::Cache> m_tr;
    std::vector<Layer> m_placed;
    QHash<QByteArray, QImage> m_adjustTables;
};
