// Показ на видеокарте должен давать ту же картинку, что эталон (Compositor::flatten).
#include "engine/Compositor.h"
#include "engine/Adjust.h"
#include "engine/Effects.h"
#include "engine/GpuCompositor.h"
#include <QOffscreenSurface>
#include <QtTest>
#include <rhi/qrhi.h>

using Blend::Mode;

namespace {
QImage solid(int w, int h, QColor c) {
    QImage img(w, h, QImage::Format_RGBA8888);
    img.fill(c);
    return img;
}
// Картинка без симметрии: любая перевёрнутость или сдвиг сразу видны
QImage pattern(int w, int h, int k) {
    QImage img(w, h, QImage::Format_RGBA8888);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img.setPixelColor(x, y, QColor((x * 7 + k * 40) % 256, (y * 5 + x * k) % 256, (x * y + k * 90) % 256,
                                           k % 3 == 0 ? 255 : (40 + (x * 3 + y * 2 + k * 30) % 216)));
    return img;
}
Layer raster(const QString &id, QImage img, QPoint pos = {}) {
    Layer l;
    l.id = id;
    l.image = std::move(img);
    l.pos = pos;
    return l;
}
Layer group(const QString &id, std::vector<Layer> kids, bool passThrough) {
    Layer g;
    g.kind = Layer::Kind::Group;
    g.id = id;
    g.children = std::move(kids);
    g.passThrough = passThrough;
    return g;
}
QImage maskImage(int w, int h) {
    QImage m(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            m.scanLine(y)[x] = uchar((x * 9 + y * 13) % 256);
    return m;
}
struct Diff { int max = 0; qint64 over1 = 0; QPoint at; };
// У почти прозрачных точек (прозрачность 0 или 1 из 255 у обеих картинок) цвет не сравнивается — только прозрачность.
// Видеокарта переводит итог в 8 бит сама, и Direct3D разрешает ей ошибиться до 0,6 ступени: точка 0,53/255
// у эталона становится 1/255, а на NVIDIA — 0, и тогда её цвет обнуляется. На экране такая точка не видна.
Diff compare(const QImage &a, const QImage &b) {
    Diff d;
    for (int y = 0; y < a.height(); ++y) {
        const uchar *pa = a.constScanLine(y), *pb = b.constScanLine(y);
        for (int x = 0; x < a.width() * 4; ++x) {
            const int px = x - x % 4;
            if (x % 4 != 3 && pa[px + 3] <= 1 && pb[px + 3] <= 1)
                continue;
            const int v = qAbs(int(pa[x]) - int(pb[x]));
            if (v > d.max) { d.max = v; d.at = QPoint(x / 4, y); }
            d.over1 += v > 1;
        }
    }
    return d;
}
}

class TestGpu : public QObject {
    Q_OBJECT
    std::unique_ptr<QOffscreenSurface> m_surface;
    std::unique_ptr<QRhi> m_rhi;
    std::unique_ptr<GpuCompositor> m_gpu;

    QImage gpuFlatten(const std::vector<Layer> &layers, QSize page, QColor bg = Qt::transparent) {
        QRhiCommandBuffer *cb = nullptr;
        if (m_rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
            return {};
        QRhiReadbackResult rb;
        QImage out;
        if (m_gpu->compose(cb, layers, page, bg))
            m_gpu->readBack(cb, &rb);
        m_rhi->endOffscreenFrame();
        if (rb.data.isEmpty())
            return {};
        out = QImage(reinterpret_cast<const uchar *>(rb.data.constData()), rb.pixelSize.width(), rb.pixelSize.height(),
                     QImage::Format_RGBA8888).copy();
        // у полностью прозрачных точек цвет не важен — приводим к нулю, как эталон
        for (int y = 0; y < out.height(); ++y) {
            uchar *p = out.scanLine(y);
            for (int x = 0; x < out.width(); ++x, p += 4)
                if (p[3] == 0)
                    p[0] = p[1] = p[2] = 0;
        }
        return out;
    }
    void same(const char *what, const std::vector<Layer> &layers, QSize page, QColor bg = Qt::transparent, int tolerance = 1) {
        const QImage cpu = Compositor::flatten(layers, page, bg);
        const QImage gpu = gpuFlatten(layers, page, bg);
        QVERIFY2(!gpu.isNull(), what);
        QCOMPARE(gpu.size(), cpu.size());
        const Diff d = compare(cpu, gpu);
        QVERIFY2(d.max <= tolerance, qPrintable(QStringLiteral("%1: отличие до %2 в точке (%3, %4); эталон %5, видеокарта %6")
                 .arg(QString::fromUtf8(what)).arg(d.max).arg(d.at.x()).arg(d.at.y())
                 .arg(QString::number(cpu.pixel(d.at), 16), QString::number(gpu.pixel(d.at), 16))));
    }

private slots:
    void initTestCase() {
        QRhi::Implementation impl = QRhi::Null;
#if defined(Q_OS_WIN)
        QRhiD3D11InitParams params;
        impl = QRhi::D3D11;
        m_rhi.reset(QRhi::create(impl, &params));
#else
        m_surface.reset(QRhiGles2InitParams::newFallbackSurface());
        QRhiGles2InitParams params;
        params.fallbackSurface = m_surface.get();
        impl = QRhi::OpenGLES2;
        if (m_surface && m_surface->isValid())
            m_rhi.reset(QRhi::create(impl, &params));
#endif
        if (!m_rhi)
            QSKIP("Видеокарта (или её замена) здесь недоступна — сверка показа с эталоном не выполнена");
        qInfo().noquote() << "Видеокарта:" << m_rhi->driverInfo().deviceName << "·" << m_rhi->backendName();
        m_gpu = std::make_unique<GpuCompositor>(m_rhi.get());
        QVERIFY(m_gpu->isValid());
    }
    void cleanupTestCase() {
        m_gpu.reset();
        m_rhi.reset();
    }

    void basics() {
        const QSize page(37, 23);
        same("пустая страница", {}, page);
        same("пустая страница на белом", {}, page, Qt::white);
        same("одна картинка", {raster("a", pattern(37, 23, 0))}, page);
        same("полупрозрачная на прозрачном", {raster("a", pattern(37, 23, 1))}, page);
        same("полупрозрачная на белом", {raster("a", pattern(37, 23, 1))}, page, Qt::white);
        same("со сдвигом и за краем", {raster("bg", pattern(37, 23, 0)), raster("a", pattern(20, 30, 2), QPoint(25, -9)),
                                       raster("b", pattern(9, 9, 4), QPoint(-4, 18))}, page);
        Layer half = raster("h", pattern(37, 23, 1));
        half.opacity = 0.37f;
        Layer hidden = raster("x", solid(37, 23, Qt::red));
        hidden.visible = false;
        same("непрозрачность и спрятанный слой", {raster("bg", pattern(37, 23, 3)), half, hidden}, page);
    }

    void allBlendModes() {
        const QSize page(64, 48);
        for (int m = 0; m < int(Mode::Count); ++m) {
            for (int variant = 0; variant < 3; ++variant) {
                Layer top = raster("top", pattern(64, 48, variant == 0 ? 3 : 1));
                top.blend = Mode(m);
                top.opacity = variant == 2 ? 0.6f : 1.0f;
                const Layer bg = raster("bg", pattern(64, 48, variant == 1 ? 2 : 6).mirrored(true, false));
                // «Жёсткое смешение» и «Темнее/Светлее» решают «или — или» на границе: там последний знак может лечь иначе
                const bool edge = Mode(m) == Mode::HardMix || Mode(m) == Mode::DarkerColor || Mode(m) == Mode::LighterColor;
                const QImage cpu = Compositor::flatten({bg, top}, page), gpu = gpuFlatten({bg, top}, page);
                QVERIFY(!gpu.isNull());
                const Diff d = compare(cpu, gpu);
                const QString what = QStringLiteral("%1, вариант %2: отличие до %3, точек с отличием больше 1 — %4")
                                         .arg(Blend::name(Mode(m))).arg(variant).arg(d.max).arg(d.over1);
                if (edge)
                    QVERIFY2(d.over1 <= 64 * 48 * 4 / 200, qPrintable(what)); // не больше полупроцента точек
                else
                    QVERIFY2(d.max <= 1, qPrintable(what));
            }
        }
    }

    void masksClipGroups() {
        const QSize page(50, 40);
        const Layer bg = raster("bg", pattern(50, 40, 6));
        Layer masked = raster("m", pattern(50, 40, 3));
        masked.mask = maskImage(30, 20);
        masked.maskPos = QPoint(8, 5);
        masked.maskOutside = 60;
        same("маска", {bg, masked}, page);
        masked.maskEnabled = false;
        same("выключенная маска", {bg, masked}, page);
        masked.maskEnabled = true;

        Layer base = raster("base", pattern(30, 25, 1), QPoint(5, 7));
        Layer c1 = raster("c1", pattern(50, 40, 3));
        c1.clip = true;
        Layer c2 = raster("c2", pattern(50, 40, 4));
        c2.clip = true;
        c2.blend = Mode::Multiply;
        c2.opacity = 0.7f;
        same("обтравка, два слоя", {bg, base, c1, c2}, page);
        same("обтравка на прозрачном", {base, c1, c2}, page);
        base.opacity = 0.5f;
        base.blend = Mode::Screen;
        same("обтравка, нижний с наложением", {bg, base, c1}, page);

        Layer mul = raster("mul", pattern(50, 40, 2));
        mul.blend = Mode::Multiply;
        Layer scr = raster("scr", pattern(25, 25, 4), QPoint(10, 10));
        scr.blend = Mode::Overlay;
        same("сквозная группа", {bg, group("g", {mul, scr}, true)}, page);
        same("обычная группа", {bg, group("g", {mul, scr}, false)}, page);
        Layer g = group("g", {mul, scr}, true);
        g.opacity = 0.45f;
        same("сквозная группа с непрозрачностью", {bg, g}, page);
        g.mask = maskImage(50, 40);
        same("сквозная группа с маской", {bg, g}, page);
        same("сквозная группа с маской на прозрачном", {g}, page);
        g.passThrough = false;
        g.blend = Mode::Difference;
        same("обычная группа с маской и наложением", {bg, g}, page);
        same("группа в группе", {bg, group("outer", {group("inner", {mul}, true), scr}, false)}, page);
        Layer tint = raster("tint", solid(50, 40, QColor(0, 200, 90, 150)));
        tint.clip = true;
        same("обтравка по группе", {bg, group("g2", {raster("r", pattern(20, 20, 3), QPoint(15, 10))}, true), tint}, page);
        Layer cg = group("cg", {raster("r2", pattern(50, 40, 4))}, true);
        cg.clip = true;
        cg.opacity = 0.8f;
        same("группа с обтравкой по слою", {bg, raster("b2", pattern(30, 30, 1), QPoint(10, 5)), cg}, page);
        same("пустая группа", {bg, group("empty", {}, true), group("empty2", {}, false)}, page);
    }

    // Слой с эффектами на экране — тот же, что в готовом файле; пока слой не менялся, эффекты заново не считаются
    void layerEffects() {
        const QSize page(90, 70);
        const Layer bg = raster("bg", pattern(90, 70, 6));
        Layer fx = raster("fx", pattern(40, 30, 4), QPoint(22, 18));
        fx.opacity = 0.8f;
        fx.blend = Mode::Screen;
        Effects::Effect stroke, stroke2, shadow, glow, over;
        stroke.type = stroke2.type = Effects::Effect::Type::Stroke;
        stroke.size = 3;
        stroke.color = QColor(20, 0, 60);
        stroke2.second = true;
        stroke2.size = 2;
        stroke2.color = Qt::white;
        stroke2.opacity = 0.7;
        shadow.type = Effects::Effect::Type::DropShadow;
        shadow.dx = 4;
        shadow.dy = 5;
        shadow.size = 5;
        shadow.opacity = 0.65;
        shadow.blend = Mode::Multiply;
        glow.type = Effects::Effect::Type::OuterGlow;
        glow.size = 7;
        glow.color = QColor(255, 240, 120);
        glow.blend = Mode::Screen;
        over.type = Effects::Effect::Type::InnerShadow;
        over.size = 4;
        over.dx = 2;
        over.dy = 2;
        over.blend = Mode::Multiply;
        fx.effects.effects << over << stroke << stroke2 << shadow << glow;
        fx.effects.fillOpacity = 0.9;
        const int before = m_gpu->effectsComputed();
        same("слой с эффектами", {bg, fx}, page);
        QCOMPARE(m_gpu->effectsComputed(), before + 1);
        Layer tex = raster("tex", pattern(90, 70, 3));
        tex.clip = true;
        tex.blend = Mode::Overlay;
        same("обтравка по слою с эффектами", {bg, fx, tex}, page);
        fx.pos += QPoint(6, 4);
        same("слой с эффектами сдвинут", {bg, fx, tex}, page);
        QCOMPARE(m_gpu->effectsComputed(), before + 1); // три показа — один расчёт
        fx.mask = maskImage(30, 20);
        fx.maskPos = QPoint(30, 22);
        fx.maskOutside = 255;
        same("слой с эффектами и маской", {bg, group("g", {fx}, false)}, page);
        QCOMPARE(m_gpu->effectsComputed(), before + 2);
        same("после слоёв с эффектами — обычные", {bg}, page);
    }

    // Корректирующие слои на экране — те же, что в готовом файле
    // Слои с трансформацией: видеокарта показывает то же, что готовый файл; готовая картинка помнится
    void layerTransforms() {
        const QSize page(96, 64);
        const Layer bg = raster("bg", pattern(96, 64, 6));
        Layer img = raster("img", pattern(40, 30, 4), QPoint(25, 15));
        img.transform.matrix = Transform::affine(1.3, 0.85, 20, 6, 0, QPointF(20, 15));
        same("поворот, масштаб и наклон", {bg, img}, page);
        img.opacity = 0.75f;
        img.blend = Mode::Multiply;
        img.mask = maskImage(60, 40);
        img.maskPos = QPoint(10, 12);
        img.maskOutside = 40;
        same("с маской, непрозрачностью и наложением", {bg, img}, page);
        Layer warped = raster("warp", pattern(50, 36, 5), QPoint(30, 20));
        warped.transform.mesh = Transform::identityMesh(QSize(50, 36), 3, 2);
        warped.transform.mesh.at(1, 1) += QPointF(7, -5);
        warped.transform.mesh.at(2, 0) += QPointF(0, -8);
        QTransform m;
        QVERIFY(Transform::fromCorners(QSize(50, 36), {QPointF(3, 0), QPointF(48, 5), QPointF(52, 36), QPointF(-4, 30)}, m));
        warped.transform.matrix = m;
        Effects::Effect stroke;
        stroke.type = Effects::Effect::Type::Stroke;
        stroke.size = 3;
        stroke.color = QColor(20, 0, 60);
        warped.effects.effects.append(stroke);
        same("сетка, четыре угла и обводка", {bg, warped}, page);
        Layer group;
        group.kind = Layer::Kind::Group;
        group.id = "g";
        group.passThrough = false;
        group.opacity = 0.8f;
        group.children = {img, warped};
        same("в группе", {bg, group}, page);
        // второй показ той же стопки: трансформации заново не считаются
        const int before = m_gpu->transformsComputed();
        QVERIFY(!gpuFlatten({bg, group}, page).isNull());
        QVERIFY(!gpuFlatten({bg, group}, page).isNull());
        QCOMPARE(m_gpu->transformsComputed(), before);
        group.children[0].transform.matrix = Transform::affine(1.3, 0.85, 21, 6, 0, QPointF(20, 15));
        QVERIFY(!gpuFlatten({bg, group}, page).isNull());
        QCOMPARE(m_gpu->transformsComputed(), before + 1); // поменялся один слой — пересчитан один
    }

    void adjustmentLayers() {
        using P = Adjust::Params;
        const QSize page(96, 64);
        const Layer bg = raster("bg", pattern(96, 64, 6));          // непрозрачная пёстрая картинка
        const Layer part = raster("part", pattern(50, 40, 4), QPoint(20, 10)); // с полупрозрачными точками
        auto adj = [](const QString &id, P::Type type) {
            Layer l;
            l.kind = Layer::Kind::Adjustment;
            l.id = id;
            l.adjust.type = type;
            return l;
        };
        QList<Layer> kinds;
        Layer l = adj("levels", P::Type::Levels);
        l.adjust.levels[0] = {30, 200, 1.8, 10, 240};
        l.adjust.levels[2] = {0, 180, 0.7, 0, 255};
        kinds << l;
        l = adj("curves", P::Type::Curves);
        l.adjust.curves[0] = {QPointF(0, 0), QPointF(70, 40), QPointF(180, 215), QPointF(255, 255)};
        l.adjust.curves[3] = {QPointF(0, 30), QPointF(255, 200)};
        kinds << l;
        l = adj("hue", P::Type::HueSaturation);
        l.adjust.hue = 47;
        l.adjust.saturation = 35;
        l.adjust.lightness = -15;
        kinds << l;
        l = adj("desat", P::Type::HueSaturation);
        l.adjust.hue = -120;
        l.adjust.saturation = -60;
        l.adjust.lightness = 25;
        kinds << l;
        l = adj("colorize", P::Type::HueSaturation);
        l.adjust.colorize = true;
        l.adjust.hue = 200;
        l.adjust.saturation = 40;
        l.adjust.lightness = 10;
        kinds << l;
        l = adj("balance", P::Type::ColorBalance);
        l.adjust.balance = {{{-30, 0, 40}, {20, -40, 60}, {40, 0, -30}}};
        kinds << l;
        l = adj("balance-free", P::Type::ColorBalance);
        l.adjust.balance = {{{-30, 0, 40}, {20, -40, 60}, {40, 0, -30}}};
        l.adjust.preserveLuminosity = false;
        kinds << l;
        l = adj("bw", P::Type::BlackWhite);
        l.adjust.bwReds = 70;
        l.adjust.bwBlues = -20;
        l.adjust.bwCyans = 130;
        kinds << l;
        kinds << adj("invert", P::Type::Invert);
        l = adj("bright", P::Type::BrightnessContrast);
        l.adjust.brightness = 60;
        l.adjust.contrast = 40;
        kinds << l;
        l = adj("dark", P::Type::BrightnessContrast);
        l.adjust.brightness = -130;
        l.adjust.contrast = -30;
        kinds << l;
        for (const Layer &k : std::as_const(kinds)) {
            const QByteArray name = k.id.toUtf8();
            same(("коррекция на всю страницу: " + name).constData(), {bg, part, k}, page);
            same(("коррекция над полупрозрачным: " + name).constData(), {part, k}, page);
        }
        // непрозрачность, маска, наложение, обтравка, группы — на двух разных коррекциях
        for (int n : {0, 2, 7}) {
            Layer k = kinds[n];
            const QByteArray name = k.id.toUtf8();
            k.opacity = 0.6f;
            same(("непрозрачность: " + name).constData(), {bg, k}, page);
            k.mask = maskImage(60, 40);
            k.maskPos = QPoint(10, 12);
            k.maskOutside = 40;
            same(("маска: " + name).constData(), {bg, part, k}, page);
            k.blend = Mode::Multiply;
            same(("умножение: " + name).constData(), {bg, part, k}, page);
            k.blend = Mode::Luminosity;
            same(("свечение: " + name).constData(), {bg, part, k}, page);
            k.blend = Mode::Normal;
            k.clip = true;
            same(("обтравка: " + name).constData(), {bg, part, k}, page);
            Layer k2 = kinds[8];
            k2.clip = true;
            same(("две коррекции с обтравкой: " + name).constData(), {bg, part, k, k2}, page);
            k.clip = false;
            same(("в обычной группе: " + name).constData(), {bg, group("g", {part, k}, false)}, page);
            same(("в сквозной группе: " + name).constData(), {bg, group("g", {part, k}, true)}, page);
            Layer g = group("g", {part, k}, true);
            g.opacity = 0.5f;
            same(("в полупрозрачной сквозной группе: " + name).constData(), {bg, g}, page);
        }
        same("несколько коррекций подряд", {bg, part, kinds[0], kinds[2], kinds[5], kinds[9]}, page, Qt::transparent, 2);
        // спрятанная коррекция и слой с обтравкой по коррекции
        Layer hidden = kinds[8];
        hidden.visible = false;
        same("спрятанная коррекция", {bg, hidden}, page);
        Layer over = raster("over", pattern(96, 64, 3));
        over.clip = true;
        same("слой с обтравкой по коррекции не рисуется", {bg, kinds[8], over}, page);
    }

    void dissolveIsExact() {
        const QSize page(120, 90);
        Layer d = raster("dis", pattern(120, 90, 1));
        d.blend = Mode::Dissolve;
        d.opacity = 0.5f;
        same("растворение", {raster("bg", solid(120, 90, Qt::white)), d}, page, Qt::transparent, 0); // точка в точку
        Layer c = raster("cd", solid(120, 90, QColor(255, 0, 0, 120)));
        c.clip = true;
        c.blend = Mode::Dissolve;
        same("растворение с обтравкой", {raster("b", solid(60, 90, Qt::blue)), c}, page, Qt::transparent, 0);
    }

    void fullPageAndSpeed() {
        const QSize page(1200, 1800);
        std::vector<Layer> stack{raster("bg", pattern(1200, 1800, 0))};
        const Mode modes[] = {Mode::Normal, Mode::Multiply, Mode::Screen, Mode::Overlay, Mode::SoftLight,
                              Mode::Color, Mode::Luminosity, Mode::Difference, Mode::LinearLight};
        for (int i = 0; i < 9; ++i) {
            Layer l = raster(QString::number(i), pattern(1200, 1800, i + 1));
            l.blend = modes[i];
            l.opacity = 0.8f;
            stack.push_back(l);
        }
        same("страница 1200 × 1800, 10 слоёв", stack, page);
        // Повторная сборка тех же слоёв: картинки уже на видеокарте
        QElapsedTimer t;
        t.start();
        QVERIFY(!gpuFlatten(stack, page).isNull());
        qInfo() << "Сборка 1200×1800 из 10 слоёв на видеокарте с чтением обратно:" << t.elapsed() << "мс ·" << m_gpu->passCount() << "проходов";
        // Смена размера страницы
        same("другая страница после большой", {raster("a", pattern(33, 21, 2))}, QSize(33, 21));
    }
};

QTEST_MAIN(TestGpu)
#include "test_gpu.moc"
