#include "engine/Blend.h"
#include "engine/Compositor.h"
#include <QtTest>

using Blend::Mode;

namespace {
QImage solid(int w, int h, QColor c) {
    QImage img(w, h, QImage::Format_RGBA8888);
    img.fill(c);
    return img;
}
Layer raster(const QString &id, QImage img, QPoint pos = {}) {
    Layer l;
    l.id = id;
    l.image = std::move(img);
    l.pos = pos;
    return l;
}
QColor at(const QImage &img, int x, int y) { return img.pixelColor(x, y); }
bool near(QColor a, int r, int g, int b, int al, int tol = 1) {
    return qAbs(a.red() - r) <= tol && qAbs(a.green() - g) <= tol && qAbs(a.blue() - b) <= tol && qAbs(a.alpha() - al) <= tol;
}
#define NEAR(color, r, g, b, a) \
    QVERIFY2(near(color, r, g, b, a), qPrintable(QString("получилось %1 %2 %3 %4").arg((color).red()).arg((color).green()).arg((color).blue()).arg((color).alpha())))
bool feq(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }
}

class TestEngine : public QObject {
    Q_OBJECT
private slots:
    // ---- Режимы наложения: числа, которые даёт Photoshop ----
    void blendChannels() {
        using Blend::channel;
        QVERIFY(feq(channel(Mode::Multiply, 0.5f, 0.5f), 0.25f));
        QVERIFY(feq(channel(Mode::Screen, 0.5f, 0.5f), 0.75f));
        QVERIFY(feq(channel(Mode::Darken, 0.2f, 0.7f), 0.2f));
        QVERIFY(feq(channel(Mode::Lighten, 0.2f, 0.7f), 0.7f));
        QVERIFY(feq(channel(Mode::LinearBurn, 0.6f, 0.7f), 0.3f));
        QVERIFY(feq(channel(Mode::LinearBurn, 0.2f, 0.3f), 0.0f));
        QVERIFY(feq(channel(Mode::LinearDodge, 0.6f, 0.7f), 1.0f));
        QVERIFY(feq(channel(Mode::LinearDodge, 0.2f, 0.3f), 0.5f));
        QVERIFY(feq(channel(Mode::ColorDodge, 0.25f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::ColorDodge, 0.0f, 1.0f), 0.0f));   // чёрное остаётся чёрным
        QVERIFY(feq(channel(Mode::ColorDodge, 0.3f, 1.0f), 1.0f));
        QVERIFY(feq(channel(Mode::ColorBurn, 0.75f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::ColorBurn, 1.0f, 0.0f), 1.0f));    // белое остаётся белым
        QVERIFY(feq(channel(Mode::ColorBurn, 0.6f, 0.0f), 0.0f));
        QVERIFY(feq(channel(Mode::Overlay, 0.25f, 0.5f), 0.25f));    // серый 50% сверху ничего не меняет
        QVERIFY(feq(channel(Mode::Overlay, 0.75f, 0.5f), 0.75f));
        QVERIFY(feq(channel(Mode::Overlay, 0.25f, 1.0f), 0.5f));
        QVERIFY(feq(channel(Mode::HardLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::HardLight, 0.5f, 0.25f), 0.25f));
        QVERIFY(feq(channel(Mode::SoftLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::SoftLight, 0.5f, 0.0f), 0.25f));
        QVERIFY(feq(channel(Mode::SoftLight, 0.25f, 1.0f), 0.5f));   // корень из 0,25
        QVERIFY(feq(channel(Mode::VividLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::LinearLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::LinearLight, 0.3f, 0.75f), 0.8f));
        QVERIFY(feq(channel(Mode::PinLight, 0.3f, 0.5f), 0.3f));
        QVERIFY(feq(channel(Mode::PinLight, 0.8f, 0.2f), 0.4f));
        QVERIFY(feq(channel(Mode::PinLight, 0.2f, 0.8f), 0.6f));
        QVERIFY(feq(channel(Mode::HardMix, 0.4f, 0.5f), 0.0f));
        QVERIFY(feq(channel(Mode::HardMix, 0.6f, 0.5f), 1.0f));
        QVERIFY(feq(channel(Mode::Difference, 0.2f, 0.7f), 0.5f));
        QVERIFY(feq(channel(Mode::Exclusion, 0.5f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::Exclusion, 0.2f, 1.0f), 0.8f));
        QVERIFY(feq(channel(Mode::Subtract, 0.7f, 0.2f), 0.5f));
        QVERIFY(feq(channel(Mode::Subtract, 0.2f, 0.7f), 0.0f));
        QVERIFY(feq(channel(Mode::Divide, 0.25f, 0.5f), 0.5f));
        QVERIFY(feq(channel(Mode::Divide, 0.5f, 0.0f), 1.0f));
        QVERIFY(feq(channel(Mode::Normal, 0.2f, 0.7f), 0.7f));
        // Ни один режим не выходит за 0…1
        for (int m = 0; m < int(Mode::Count); ++m)
            for (float b = 0; b <= 1.0f; b += 0.125f)
                for (float s = 0; s <= 1.0f; s += 0.125f) {
                    const Blend::Rgb c = Blend::color(Mode(m), {b, 1 - b, b * 0.5f}, {s, s * 0.3f, 1 - s});
                    QVERIFY2(c.r >= -1e-4f && c.r <= 1.0001f && c.g >= -1e-4f && c.g <= 1.0001f && c.b >= -1e-4f && c.b <= 1.0001f,
                             qPrintable(Blend::name(Mode(m))));
                }
    }

    void blendColors() {
        using Blend::color; using Blend::lum; using Blend::sat; using Blend::Rgb;
        const Rgb cb{0.8f, 0.4f, 0.2f}, cs{0.1f, 0.3f, 0.9f};
        QVERIFY(feq(lum(color(Mode::Luminosity, cb, cs)), lum(cs)));  // яркость — от верхнего
        QVERIFY(feq(lum(color(Mode::Color, cb, cs)), lum(cb)));       // цветность: яркость — от нижнего
        QVERIFY(feq(lum(color(Mode::Hue, cb, cs)), lum(cb)));
        QVERIFY(feq(lum(color(Mode::Saturation, cb, cs)), lum(cb)));
        const Rgb gray{0.5f, 0.5f, 0.5f};
        const Rgb sg = color(Mode::Saturation, cb, gray);             // серый сверху обесцвечивает
        QVERIFY(feq(sat(sg), 0.0f));
        const Rgb hg = color(Mode::Hue, gray, cs);                    // у серого нет насыщенности — остаётся серым
        QVERIFY(feq(sat(hg), 0.0f));
        const Rgb dk = color(Mode::DarkerColor, cb, cs);
        QVERIFY(feq(dk.r, cs.r) && feq(dk.b, cs.b));                  // целиком более тёмный цвет
        const Rgb lt = color(Mode::LighterColor, cb, cs);
        QVERIFY(feq(lt.r, cb.r) && feq(lt.b, cb.b));
    }

    void blendNames() {
        QSet<QString> keys, names;
        QSet<QByteArray> psd;
        for (int m = 0; m < int(Mode::Count); ++m) {
            keys << Blend::key(Mode(m));
            names << Blend::name(Mode(m));
            psd << Blend::psdKey(Mode(m));
            QCOMPARE(Blend::psdKey(Mode(m)).size(), 4);
            QCOMPARE(Blend::fromKey(Blend::key(Mode(m))), Mode(m));
        }
        QCOMPARE(keys.size(), 27);    // все 27 режимов Photoshop, без повторов
        QCOMPARE(names.size(), 27);
        QCOMPARE(psd.size(), 27);
        QCOMPARE(Blend::fromKey("нет такого", Mode::Multiply), Mode::Multiply);
        QCOMPARE(Blend::name(Mode::Multiply), QString("Умножение"));
    }

    // ---- Сборка слоёв ----
    void normalAndAlpha() {
        const QSize page(4, 4);
        // Пустая страница прозрачна
        NEAR(at(Compositor::flatten({}, page), 1, 1), 0, 0, 0, 0);
        NEAR(at(Compositor::flatten({}, page, Qt::white), 1, 1), 255, 255, 255, 255);
        // Полупрозрачный красный на синем
        Layer red = raster("red", solid(4, 4, QColor(255, 0, 0, 128)));
        NEAR(at(Compositor::flatten({raster("blue", solid(4, 4, Qt::blue)), red}, page), 2, 2), 128, 0, 127, 255);
        // На прозрачном остаётся сам слой
        NEAR(at(Compositor::flatten({red}, page), 2, 2), 255, 0, 0, 128);
        // Непрозрачность слоя
        Layer half = raster("half", solid(4, 4, Qt::red));
        half.opacity = 0.5f;
        NEAR(at(Compositor::flatten({raster("blue", solid(4, 4, Qt::blue)), half}, page), 0, 0), 128, 0, 128, 255);
        // Два полупрозрачных слоя на прозрачном: 50% + 50% = 75%
        Layer a = raster("a", solid(4, 4, QColor(255, 0, 0, 128))), b = raster("b", solid(4, 4, QColor(0, 0, 255, 128)));
        const QColor c = at(Compositor::flatten({a, b}, page), 0, 0);
        NEAR(c, 85, 0, 170, 192);
        // Спрятанный слой не участвует
        half.visible = false;
        NEAR(at(Compositor::flatten({raster("blue", solid(4, 4, Qt::blue)), half}, page), 0, 0), 0, 0, 255, 255);
    }

    void positionAndBounds() {
        const QSize page(6, 6);
        // Картинка 2×2 в точке (4, 5): нижний ряд за краем страницы — не падает и не красит лишнего
        const QImage out = Compositor::flatten({raster("p", solid(2, 2, Qt::green), QPoint(4, 5))}, page, Qt::white);
        NEAR(at(out, 4, 5), 0, 255, 0, 255);
        NEAR(at(out, 5, 5), 0, 255, 0, 255);
        NEAR(at(out, 3, 5), 255, 255, 255, 255);
        NEAR(at(out, 4, 4), 255, 255, 255, 255);
        // Отрицательное место
        const QImage neg = Compositor::flatten({raster("n", solid(3, 3, Qt::green), QPoint(-2, -2))}, page, Qt::white);
        NEAR(at(neg, 0, 0), 0, 255, 0, 255);
        NEAR(at(neg, 1, 0), 255, 255, 255, 255);
        // Целиком за страницей
        NEAR(at(Compositor::flatten({raster("far", solid(3, 3, Qt::green), QPoint(100, 100))}, page, Qt::white), 5, 5), 255, 255, 255, 255);
    }

    void blendOnLayers() {
        const QSize page(2, 2);
        Layer top = raster("top", solid(2, 2, QColor(128, 128, 128)));
        top.blend = Mode::Multiply;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 100, 50, 25, 255);
        // Наложение на прозрачное: показывается сам слой (накладывать не на что)
        NEAR(at(Compositor::flatten({top}, page), 0, 0), 128, 128, 128, 255);
        // Умножение с непрозрачностью 50%: середина между «как было» и «умножено»
        top.opacity = 0.5f;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 150, 75, 38, 255);
        top.opacity = 1;
        top.blend = Mode::Screen;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 228, 178, 153, 255);
        top.blend = Mode::Difference;
        NEAR(at(Compositor::flatten({raster("b", solid(2, 2, QColor(200, 100, 50))), top}, page), 0, 0), 72, 28, 78, 255);
    }

    void masks() {
        const QSize page(4, 1);
        Layer top = raster("top", solid(4, 1, Qt::red));
        top.mask = QImage(2, 1, QImage::Format_Grayscale8);
        top.mask.scanLine(0)[0] = 255;
        top.mask.scanLine(0)[1] = 0;
        top.maskPos = QPoint(1, 0);
        top.maskOutside = 128;
        const std::vector<Layer> stack{raster("b", solid(4, 1, Qt::blue)), top};
        QImage out = Compositor::flatten(stack, page);
        NEAR(at(out, 0, 0), 128, 0, 127, 255);   // вне маски — её «остальное» (серое 50%)
        NEAR(at(out, 1, 0), 255, 0, 0, 255);     // белое показывает
        NEAR(at(out, 2, 0), 0, 0, 255, 255);     // чёрное прячет
        NEAR(at(out, 3, 0), 128, 0, 127, 255);
        // Выключенная маска не действует
        std::vector<Layer> off = stack;
        off[1].maskEnabled = false;
        NEAR(at(Compositor::flatten(off, page), 2, 0), 255, 0, 0, 255);
    }

    void clipping() {
        const QSize page(4, 1);
        // Нижний слой занимает только левую половину; красный слой с обтравкой красит только там
        Layer base = raster("base", solid(2, 1, Qt::white));
        Layer paint = raster("paint", solid(4, 1, Qt::red));
        paint.clip = true;
        QImage out = Compositor::flatten({raster("bg", solid(4, 1, Qt::blue)), base, paint}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 255);
        NEAR(at(out, 3, 0), 0, 0, 255, 255);
        // Полупрозрачный нижний: обтравка не делает его плотнее
        Layer soft = raster("soft", solid(4, 1, QColor(255, 255, 255, 128)));
        out = Compositor::flatten({soft, paint}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 128);
        // Спрятан нижний — спрятаны и слои с обтравкой
        base.visible = false;
        out = Compositor::flatten({raster("bg", solid(4, 1, Qt::blue)), base, paint}, page);
        NEAR(at(out, 0, 0), 0, 0, 255, 255);
        // Два слоя с обтравкой подряд, второй — умножением на первый
        base.visible = true;
        Layer shade = raster("shade", solid(4, 1, QColor(128, 128, 128)));
        shade.clip = true;
        shade.blend = Mode::Multiply;
        out = Compositor::flatten({raster("bg", solid(4, 1, Qt::blue)), base, paint, shade}, page);
        NEAR(at(out, 1, 0), 128, 0, 0, 255);
        NEAR(at(out, 2, 0), 0, 0, 255, 255);
        // Обтравка у самого нижнего слоя стопки — обычный слой
        Layer lonely = raster("lonely", solid(4, 1, Qt::green));
        lonely.clip = true;
        NEAR(at(Compositor::flatten({lonely}, page), 0, 0), 0, 255, 0, 255);
    }

    void groups() {
        const QSize page(2, 2);
        const Layer bg = raster("bg", solid(2, 2, QColor(200, 100, 50)));
        Layer mul = raster("mul", solid(2, 2, QColor(128, 128, 128)));
        mul.blend = Mode::Multiply;
        Layer g;
        g.kind = Layer::Kind::Group;
        g.id = "g";
        g.children = {mul};
        // Сквозная группа: умножение действует на то, что под группой
        g.passThrough = true;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 100, 50, 25, 255);
        // Обычная группа: внутри накладывать не на что, группа ложится как серая картинка
        g.passThrough = false;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 128, 128, 128, 255);
        // Непрозрачность сквозной группы: середина между «без группы» и «с группой»
        g.passThrough = true;
        g.opacity = 0.5f;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 150, 75, 38, 255);
        // Непрозрачность обычной группы
        g.passThrough = false;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 164, 114, 89, 255);
        // Спрятанная группа прячет всё внутри
        g.visible = false;
        NEAR(at(Compositor::flatten({bg, g}, page), 0, 0), 200, 100, 50, 255);
        // Маска группы действует на всё внутри; сквозная группа на прозрачном
        g.visible = true;
        g.opacity = 1;
        g.passThrough = true;
        g.children = {raster("r", solid(2, 2, Qt::red))};
        g.mask = QImage(2, 2, QImage::Format_Grayscale8);
        g.mask.fill(0);
        g.mask.scanLine(0)[0] = 255;
        QImage out = Compositor::flatten({g}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 255);
        NEAR(at(out, 1, 1), 0, 0, 0, 0);
        // Группа в группе
        Layer outer;
        outer.kind = Layer::Kind::Group;
        outer.id = "outer";
        outer.children = {g};
        out = Compositor::flatten({bg, outer}, page);
        NEAR(at(out, 0, 0), 255, 0, 0, 255);
        NEAR(at(out, 1, 1), 200, 100, 50, 255);
        // Слой с обтравкой по группе
        Layer tint = raster("tint", solid(2, 2, Qt::green));
        tint.clip = true;
        out = Compositor::flatten({bg, g, tint}, page);
        NEAR(at(out, 0, 0), 0, 255, 0, 255);
        NEAR(at(out, 1, 1), 200, 100, 50, 255);
    }

    void dissolve() {
        const QSize page(200, 200);
        Layer d = raster("d", solid(200, 200, Qt::red));
        d.blend = Mode::Dissolve;
        d.opacity = 0.3f;
        const QImage a = Compositor::flatten({raster("bg", solid(200, 200, Qt::blue)), d}, page);
        int red = 0;
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 200; ++x) {
                const QColor c = at(a, x, y);
                QVERIFY(c == QColor(Qt::red) || c == QColor(Qt::blue)); // только целые точки, без смешения
                red += c == QColor(Qt::red);
            }
        QVERIFY2(qAbs(red / 40000.0 - 0.3) < 0.02, qPrintable(QString::number(red / 40000.0)));
        // Узор один и тот же при каждом запуске
        QCOMPARE(Compositor::flatten({raster("bg", solid(200, 200, Qt::blue)), d}, page), a);
    }

    void threadsGiveSameResult() {
        const QSize page(301, 257);
        QImage grad(301, 257, QImage::Format_RGBA8888);
        for (int y = 0; y < 257; ++y)
            for (int x = 0; x < 301; ++x)
                grad.setPixelColor(x, y, QColor(x % 256, y % 256, (x * y) % 256, (x + y) % 256));
        Layer top = raster("top", grad.mirrored(true, true));
        top.blend = Mode::SoftLight;
        top.opacity = 0.7f;
        Layer dis = raster("dis", solid(100, 100, Qt::yellow), QPoint(50, 60));
        dis.blend = Mode::Dissolve;
        dis.opacity = 0.5f;
        const std::vector<Layer> stack{raster("g", grad), top, dis};
        const QImage one = Compositor::flatten(stack, page, Qt::white, 1);
        QCOMPARE(Compositor::flatten(stack, page, Qt::white, 8), one);
        QCOMPARE(Compositor::flatten(stack, page, Qt::white, 3), one);
    }

    void speed() {
        // Страница 1200 × 1800, десять слоёв с разными наложениями
        const QSize page(1200, 1800);
        std::vector<Layer> stack{raster("bg", solid(1200, 1800, QColor(230, 220, 200)))};
        const Mode modes[] = {Mode::Normal, Mode::Multiply, Mode::Screen, Mode::Overlay, Mode::SoftLight,
                              Mode::Color, Mode::Luminosity, Mode::Difference, Mode::LinearLight};
        for (int i = 0; i < 9; ++i) {
            Layer l = raster(QString::number(i), solid(1200, 1800, QColor(40 * i % 256, 200 - 20 * i, 30 + 25 * i, 160)));
            l.blend = modes[i];
            l.opacity = 0.8f;
            stack.push_back(l);
        }
        QElapsedTimer t;
        t.start();
        const QImage out = Compositor::flatten(stack, page);
        qInfo() << "Сборка страницы 1200×1800 из 10 слоёв:" << t.elapsed() << "мс";
        QCOMPARE(out.size(), page);
    }
};

QTEST_MAIN(TestEngine)
#include "test_engine.moc"
