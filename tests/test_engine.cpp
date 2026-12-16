#include "engine/Blend.h"
#include "engine/Compositor.h"
#include "engine/PageDoc.h"
#include "core/Project.h"
#include <QSqlDatabase>
#include <QSqlQuery>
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

    // ---- Страницы и слои в проекте главы ----
    void pageIds() {
        using P = Project::Page;
        const QByteArray h1("hash-1"), h2("hash-2"), h3("hash-3");
        const QList<P> known{{"1.png", 10, 100, h1, "pid-a"}, {"2.png", 20, 200, h2, "pid-b"}, {"3.png", 30, 300, h3, "pid-c"}};
        // Ничего не менялось: номера и отпечатки прежние (отпечаток заново считать не нужно)
        QList<P> r = Project::reconcile({{"1.png", 10, 100, {}, {}}, {"2.png", 20, 200, {}, {}}, {"3.png", 30, 300, {}, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-a"));
        QCOMPARE(r[2].pid, QString("pid-c"));
        QCOMPARE(r[1].hash, h2);
        // Файл переименовали и страницы переставили: страница узнаётся по содержимому
        r = Project::reconcile({{"b.png", 20, 999, h2, {}}, {"a.png", 10, 998, h1, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-b"));
        QCOMPARE(r[1].pid, QString("pid-a"));
        // Файл заменили другим с тем же именем (пересохранили): страница та же, отпечаток — новый (пустой до пересчёта)
        r = Project::reconcile({{"1.png", 11, 555, {}, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-a"));
        QVERIFY(r[0].hash.isEmpty());
        // Новая страница получает новый номер, старые его не теряют
        r = Project::reconcile({{"0.png", 5, 50, {}, {}}, {"1.png", 10, 100, {}, {}}}, known);
        QVERIFY(!r[0].pid.isEmpty() && r[0].pid != "pid-a" && r[0].pid != "pid-b" && r[0].pid != "pid-c");
        QCOMPARE(r[1].pid, QString("pid-a"));
        // Два одинаковых по содержимому файла не получают один номер
        r = Project::reconcile({{"x.png", 10, 1, h1, {}}, {"y.png", 10, 2, h1, {}}}, known);
        QCOMPARE(r[0].pid, QString("pid-a"));
        QVERIFY(r[1].pid != r[0].pid && !r[1].pid.isEmpty());
        // Проект без номеров (сделан прошлой версией): все страницы получают номера
        r = Project::reconcile({{"1.png", 10, 100, {}, {}}}, {{"1.png", 10, 100, h1, {}}});
        QVERIFY(!r[0].pid.isEmpty());
        QCOMPARE(r[0].hash, h1);
    }

    void oldProjectOpens() {
        // Проект прошлой версии (схема 1, без номеров страниц и без слоёв) открывается и дополняется на месте
        QTemporaryDir dir;
        const QString file = dir.filePath("project.sqlite");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "old");
            db.setDatabaseName(file);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("CREATE TABLE meta (key TEXT PRIMARY KEY, value)"));
            QVERIFY(q.exec("CREATE TABLE pages (idx INTEGER PRIMARY KEY, file TEXT NOT NULL, size INTEGER, mtime INTEGER, hash BLOB)"));
            QVERIFY(q.exec("INSERT INTO meta VALUES('schema', 1), ('page', 4)"));
            QVERIFY(q.exec("INSERT INTO pages VALUES(0, '1.png', 10, 100, x'aabb')"));
            db.close();
        }
        QSqlDatabase::removeDatabase("old");
        Project p;
        QString err;
        QVERIFY2(p.open(dir.path(), &err), qPrintable(err));
        QCOMPARE(p.meta("schema").toInt(), Project::kSchema);
        QCOMPARE(p.meta("page").toInt(), 4);                 // прежнее на месте
        QCOMPARE(p.pages().size(), 1);
        QCOMPARE(p.pages()[0].hash, QByteArray::fromHex("aabb"));
        QVERIFY(p.pages()[0].pid.isEmpty());
        QVERIFY(p.setDoc("pid", "{}"));                      // новые таблицы появились
    }

    void docRoundTrip() {
        QTemporaryDir dir;
        PageDoc::Doc doc;
        doc.size = QSize(40, 30);
        QImage pic(7, 5, QImage::Format_RGBA8888);           // ширина не кратна 4 — проверка построчной записи
        for (int y = 0; y < 5; ++y)
            for (int x = 0; x < 7; ++x)
                pic.setPixelColor(x, y, QColor(x * 30, y * 50, x * y, 255 - x * 20));
        Layer orig = raster("orig", solid(40, 30, Qt::white));
        orig.role = "original";
        orig.name = "Оригинал";
        Layer img = raster("img", pic, QPoint(-3, 12));
        img.role = "image";
        img.name = "Картинка 1";
        img.opacity = 0.35f;
        img.blend = Mode::SoftLight;
        img.clip = true;
        img.visible = false;
        img.mask = QImage(3, 3, QImage::Format_Grayscale8);
        img.mask.fill(77);
        img.maskPos = QPoint(2, -1);
        img.maskOutside = 0;
        img.maskEnabled = false;
        Layer g;
        g.kind = Layer::Kind::Group;
        g.id = "g";
        g.name = "Группа";
        g.role = "group";
        g.passThrough = false;
        g.children = {raster("twin", pic), img};
        doc.layers = {orig, g};
        QSet<QByteArray> used;
        {
            Project p;
            QVERIFY(p.open(dir.path()));
            QVERIFY(PageDoc::save(p, "page-1", doc, &used));
            QCOMPARE(used.size(), 2);                        // одна картинка на два слоя + маска; оригинал не хранится
            QVERIFY(PageDoc::save(p, "page-1", doc));        // повторное сохранение ничего не дублирует
        }
        Project p;
        QVERIFY(p.open(dir.path()));
        PageDoc::Doc back;
        QString err;
        QVERIFY2(PageDoc::load(p, "page-1", back, &err), qPrintable(err));
        QCOMPARE(back.size, QSize(40, 30));
        QCOMPARE(back.layers.size(), size_t(2));
        QCOMPARE(back.layers[0].role, QString("original"));
        QVERIFY(back.layers[0].image.isNull());              // оригинал берётся из папки главы
        const Layer &bg = back.layers[1];
        QCOMPARE(bg.kind, Layer::Kind::Group);
        QVERIFY(!bg.passThrough);
        QCOMPARE(bg.children.size(), size_t(2));
        const Layer &bi = bg.children[1];
        QCOMPARE(bi.name, QString("Картинка 1"));
        QCOMPARE(bi.image, pic);                             // точка в точку
        QCOMPARE(bi.pos, QPoint(-3, 12));
        QVERIFY(feq(bi.opacity, 0.35f));
        QCOMPARE(bi.blend, Mode::SoftLight);
        QVERIFY(bi.clip && !bi.visible && !bi.maskEnabled);
        QCOMPARE(bi.mask, img.mask);
        QCOMPARE(bi.maskPos, QPoint(2, -1));
        QCOMPARE(bi.maskOutside, quint8(0));
        QCOMPARE(PageDoc::usedBlobs(p, "page-1"), used);
        // Собранная картинка до и после записи одна и та же
        back.layers[0].image = orig.image;
        QCOMPARE(Compositor::flatten(back.layers, back.size), Compositor::flatten(doc.layers, doc.size));
        // Уборка: слой удалили — его картинка уходит, остальное остаётся
        back.layers[1].children.clear();
        QSet<QByteArray> now;
        QVERIFY(PageDoc::save(p, "page-1", back, &now));
        QCOMPARE(p.dropBlobsExcept(now), 2);
        QCOMPARE(p.dropBlobsExcept(now), 0);
        // Нет документа и испорченный документ — понятный отказ, без падения
        PageDoc::Doc none;
        QVERIFY(!PageDoc::load(p, "нет", none, &err));
        QVERIFY(p.setDoc("bad", "не json"));
        QVERIFY(!PageDoc::load(p, "bad", none, &err));
        QVERIFY(PageDoc::unpackImage("мусор").isNull());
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
