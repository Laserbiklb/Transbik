// Шаг 1 «Найти текст»: нейросети, поиск блоков, порядок чтения, распознавание, «простой» пузырь, звук или реплика
#include "engine/Ml.h"
#include "engine/TextFind.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QtTest>

using namespace TextFind;

class TestFind : public QObject {
    Q_OBJECT

    static QString modelsDir() { return qEnvironmentVariable("TRANSBIK_MODELS"); }

private slots:
    // Проверка дополнения CUDA: TRANSBIK_TEST_CUDA_DIR — папка установленного дополнения. Задаётся до первой
    // загрузки ONNX Runtime; дальше все проверки поиска идут через сборку с CUDA (без NVIDIA — на процессоре)
    void initTestCase() {
        const QString cuda = qEnvironmentVariable("TRANSBIK_TEST_CUDA_DIR");
        if (!cuda.isEmpty())
            Ml::setCudaDir(cuda);
    }

    // ---- Помощники без нейросетей ----
    void otsuAndGray() {
        // серое — по формуле cv2 (целые числа)
        QImage px(3, 1, QImage::Format_RGB888);
        px.setPixelColor(0, 0, QColor(255, 0, 0));
        px.setPixelColor(1, 0, QColor(0, 255, 0));
        px.setPixelColor(2, 0, QColor(10, 200, 30));
        const auto g = detail::gray(px);
        QCOMPARE(int(g[0]), 76);  // (255·4899 + 8192) >> 14
        QCOMPARE(int(g[1]), 150);
        QCOMPARE(int(g[2]), (10 * 4899 + 200 * 9617 + 30 * 1868 + 8192) >> 14);
        // порог Оцу делит два облака
        std::vector<uint8_t> v;
        for (int i = 0; i < 300; ++i)
            v.push_back(uint8_t(40 + i % 7));
        for (int i = 0; i < 100; ++i)
            v.push_back(uint8_t(200 + i % 5));
        const int t = detail::otsu(v);
        QVERIFY(t >= 46 && t < 200);
    }

    void resizeLikeCv() {
        // уменьшение вдвое: среднее соседних точек (центры точек)
        QImage a(4, 2, QImage::Format_RGB888);
        const int vals[4] = {0, 100, 200, 50};
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 4; ++x)
                a.setPixelColor(x, y, QColor(vals[x], vals[x], vals[x]));
        const QImage r = detail::resizeLinear(a, 2, 1);
        QCOMPARE(qRed(r.pixel(0, 0)), 50);
        QCOMPARE(qRed(r.pixel(1, 0)), 125);
        // увеличение: края повторяются, середина — по прямой
        QImage b(2, 1, QImage::Format_RGB888);
        b.setPixelColor(0, 0, QColor(0, 0, 0));
        b.setPixelColor(1, 0, QColor(200, 200, 200));
        const QImage u = detail::resizeLinear(b, 4, 1);
        QCOMPARE(qRed(u.pixel(0, 0)), 0);
        QCOMPARE(qRed(u.pixel(1, 0)), 50);
        QCOMPARE(qRed(u.pixel(2, 0)), 150);
        QCOMPARE(qRed(u.pixel(3, 0)), 200);
    }

    void linesAndOrder() {
        // две строки букв на белом: маска и строки находятся
        QImage img(200, 80, QImage::Format_RGB888);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.fillRect(10, 10, 150, 18, Qt::black);
            p.fillRect(20, 45, 120, 18, Qt::black);
        }
        const auto m = detail::roughTextMask(img);
        const auto lines = detail::splitLines(m, 200, 80);
        QCOMPARE(int(lines.size()), 2);
        QCOMPARE(lines[0].y0, 10);
        QCOMPARE(lines[0].y1, 28);
        QCOMPARE(lines[1].x0, 20);
        QCOMPARE(lines[1].x1, 140);
        // порядок чтения: ряд по высоте, в ряду слева направо
        std::vector<Box> boxes{{300, 10, 50, 40, "text_bubble", 0.9}, {20, 20, 60, 30, "text_bubble", 0.9}, {50, 200, 40, 40, "text_free", 0.5}};
        const auto o = readingOrder(boxes, 400, 600);
        QCOMPARE(o[0].x, 20.0);
        QCOMPARE(o[1].x, 300.0);
        QCOMPARE(o[2].y, 200.0);
        // повторы: из двух почти одинаковых остаётся уверенный
        const auto s = suppress({{0, 0, 100, 50, "text_bubble", 0.5}, {2, 1, 98, 50, "text_bubble", 0.9}, {300, 0, 20, 20, "text_free", 0.4}});
        QCOMPARE(int(s.size()), 2);
        QCOMPARE(s[0].score, 0.9);
    }

    void simpleBubble() {
        // белый пузырь с чёрным текстом на сером рисунке — простой; тот же текст на полосатом фоне — нет
        QImage page(400, 300, QImage::Format_RGB888);
        page.fill(QColor(120, 130, 140));
        {
            QPainter p(&page);
            p.setRenderHint(QPainter::Antialiasing);
            p.setBrush(Qt::white);
            p.setPen(QPen(Qt::black, 3));
            p.drawEllipse(QRectF(60, 40, 280, 180));
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::black);
            for (int i = 0; i < 8; ++i)
                p.drawRect(120 + i * 20, 110, 12, 16);
            for (int i = 0; i < 6; ++i)
                p.drawRect(140 + i * 20, 140, 12, 16);
        }
        QVERIFY(isSimple(page, {110, 100, 180, 66, "text_bubble", 0.9}));
        QImage busy = page;
        {
            QPainter p(&busy);
            for (int x = 0; x < 400; x += 6)
                p.fillRect(x, 0, 3, 300, QColor(200, 60, 60));
        }
        QVERIFY(!isSimple(busy, {110, 100, 180, 66, "text_bubble", 0.9}));
    }

    // ---- С нейросетями (нужна папка моделей: TRANSBIK_MODELS) ----
    void charDict() {
        if (modelsDir().isEmpty())
            QSKIP("нет папки моделей (TRANSBIK_MODELS)");
        QString err;
        const QStringList c = readCharDict(modelsDir() + "/ppocrv6/inference.yml", &err);
        QVERIFY2(!c.isEmpty(), qPrintable(err));
        QCOMPARE(c.first(), QString("blank"));
        QCOMPARE(c.last(), QString(" "));
        // тот же список, что читает PyYAML (сверка с выгрузкой из старого Transbik)
        const QString ref = qEnvironmentVariable("TRANSBIK_CHARDICT_REF");
        if (!ref.isEmpty()) {
            QFile f(ref);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QJsonArray a = QJsonDocument::fromJson(f.readAll()).array();
            QCOMPARE(c.size(), a.size() + 2);
            for (int i = 0; i < a.size(); ++i)
                QVERIFY2(c[i + 1] == a[i].toString(), qPrintable(QString("знак %1: «%2» против «%3»").arg(i).arg(c[i + 1], a[i].toString())));
        }
    }

    void modelsRun() {
        if (modelsDir().isEmpty())
            QSKIP("нет папки моделей (TRANSBIK_MODELS)");
        Finder f(modelsDir());
        QVERIFY2(f.ok(), qPrintable(f.error()));
        QCOMPARE(f.detector()->inputNames(), QStringList({"images", "orig_target_sizes"}));
        // строка текста, нарисованная шрифтом, читается
        QImage line(360, 60, QImage::Format_RGB888);
        line.fill(Qt::white);
        {
            QPainter p(&line);
            // шрифт из папки программы: в тестовом режиме без экрана системных шрифтов может не быть
            const int id = QFontDatabase::addApplicationFont(QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf"));
            QVERIFY(id >= 0);
            QFont font(QFontDatabase::applicationFontFamilies(id).value(0));
            font.setPixelSize(34);
            font.setBold(true);
            p.setFont(font);
            p.setPen(Qt::black);
            p.drawText(QRect(0, 0, 360, 60), Qt::AlignCenter, QStringLiteral("HELLO WORLD"));
        }
        const Read r = f.recognize(line);
        QCOMPARE(r.text, QString("HELLO WORLD"));
        QVERIFY(r.score > 0.8);
        qInfo().noquote() << Ml::runtimeInfo() << "| gpu:" << (Ml::gpuAvailable() ? "yes" : "no");
    }

    // Перечитать рамку, поставленную человеком: Finder без модели поиска блоков, рамка без запаса; пусто — нет букв
    void readBoxOnly() {
        if (modelsDir().isEmpty())
            QSKIP("нет папки моделей (TRANSBIK_MODELS)");
        QElapsedTimer t;
        t.start();
        Finder f(modelsDir(), true);
        const qint64 loadMs = t.elapsed();
        QVERIFY2(f.ok(), qPrintable(f.error()));
        QVERIFY(!f.detector());
        QImage page(800, 600, QImage::Format_RGB888);
        page.fill(QColor(245, 240, 230));
        {
            QPainter p(&page);
            const int id = QFontDatabase::addApplicationFont(QStringLiteral(QT_TESTCASE_SOURCEDIR "/assets/fonts/Inter-Bold.ttf"));
            QVERIFY(id >= 0);
            QFont font(QFontDatabase::applicationFontFamilies(id).value(0));
            font.setPixelSize(30);
            p.setFont(font);
            p.setPen(Qt::black);
            p.drawText(QRect(100, 100, 400, 50), Qt::AlignCenter, QStringLiteral("SIGH..."));
        }
        QVERIFY(f.detect(page).empty()); // без модели поиска блоков — ничего, без падения
        t.restart();
        const Read r = f.readBox(page, 180, 95, 240, 60);
        const qint64 readMs = t.elapsed();
        QCOMPARE(r.text, QString("SIGH..."));
        QVERIFY(f.readBox(page, 500, 300, 200, 200).text.isEmpty());   // пустой фон
        QVERIFY(f.readBox(page, 790, 590, 100, 100).text.isEmpty());   // за краем — обрезается, не падает
        QVERIFY(f.readBox(page, -50, -50, 10, 10).text.isEmpty());
        qInfo().noquote() << QStringLiteral("загрузка модели чтения %1 мс, чтение рамки %2 мс, %3").arg(loadMs).arg(readMs).arg(f.recognizer()->deviceName());
    }

    // Те же страницы, что у старого Transbik (эталон — tools/find_old.py): блоки, текст, звук / реплика (только у разработчика)
    void findLikeOldTransbik() {
        const QString ref = qEnvironmentVariable("TRANSBIK_FIND_REF"), pages = qEnvironmentVariable("TRANSBIK_FIND_PAGES");
        if (modelsDir().isEmpty() || ref.isEmpty() || pages.isEmpty())
            QSKIP("нет эталона поиска (TRANSBIK_MODELS, TRANSBIK_FIND_REF, TRANSBIK_FIND_PAGES)");
        QFile rf(ref);
        QVERIFY(rf.open(QIODevice::ReadOnly));
        const QJsonArray all = QJsonDocument::fromJson(rf.readAll()).array();
        Finder f(modelsDir());
        QVERIFY2(f.ok(), qPrintable(f.error()));
        int pagesSame = 0, phrasesOld = 0, phrasesNew = 0, textSame = 0, boxSame = 0, kindSame = 0, simpleSame = 0;
        double newMs = 0, oldMs = 0;
        QStringList diffs;
        for (const QJsonValue &pv : all) {
            const QJsonObject p = pv.toObject();
            QImage img(pages + "/" + p["file"].toString());
            QVERIFY2(!img.isNull(), qPrintable(p["file"].toString()));
            QElapsedTimer t;
            t.start();
            const std::vector<Phrase> got = f.findPage(img);
            newMs += t.elapsed();
            oldMs += p["detectMs"].toDouble() + p["recMs"].toDouble();
            QList<QJsonObject> want;
            for (const QJsonValue &iv : p["items"].toArray())
                if (!iv.toObject()["dropped"].toBool())
                    want << iv.toObject();
            phrasesOld += want.size();
            phrasesNew += int(got.size());
            bool same = int(got.size()) == want.size();
            for (int i = 0; i < std::min(int(got.size()), int(want.size())); ++i) {
                const QJsonArray b = want[i]["bbox"].toArray();
                const Phrase &g = got[size_t(i)];
                const bool box = std::abs(g.x - b[0].toInt()) <= 2 && std::abs(g.y - b[1].toInt()) <= 2 && std::abs(g.w - b[2].toInt()) <= 2 &&
                                 std::abs(g.h - b[3].toInt()) <= 2;
                const bool text = g.read.text == want[i]["text"].toString();
                const bool kind = (g.sfx ? "sfx" : "dialog") == want[i]["kind"].toString();
                const bool simple = g.simple == want[i]["simple"].toBool();
                boxSame += box;
                textSame += text;
                kindSame += kind;
                simpleSame += simple;
                if (!box || !text || !kind || !simple) {
                    same = false;
                    diffs << QString("%1 №%2: рамка %3 [%4,%5,%6,%7] против [%8,%9,%10,%11]; «%12» против «%13»; %14 против %15; простой %16 против %17")
                                 .arg(p["file"].toString()).arg(i + 1).arg(box ? "=" : "≠")
                                 .arg(g.x).arg(g.y).arg(g.w).arg(g.h).arg(b[0].toInt()).arg(b[1].toInt()).arg(b[2].toInt()).arg(b[3].toInt())
                                 .arg(g.read.text, want[i]["text"].toString()).arg(g.sfx ? "звук" : "реплика", want[i]["kind"].toString())
                                 .arg(g.simple).arg(want[i]["simple"].toBool());
                }
            }
            if (int(got.size()) != want.size())
                diffs << QString("%1: фраз %2 против %3").arg(p["file"].toString()).arg(got.size()).arg(want.size());
            pagesSame += same;
        }
        for (const QString &d : std::as_const(diffs))
            qInfo().noquote() << "  " << d;
        qInfo().noquote() << QString("страниц %1, совпали целиком %2; фраз: новых %3, старых %4; совпали рамка %5, текст %6, звук/реплика %7, «простой» %8")
                                 .arg(all.size()).arg(pagesSame).arg(phrasesNew).arg(phrasesOld).arg(boxSame).arg(textSame).arg(kindSame).arg(simpleSame);
        qInfo().noquote() << QString("время: старый Transbik %1 с, Transbik 2 %2 с (процессор, %3)").arg(oldMs / 1000, 0, 'f', 1).arg(newMs / 1000, 0, 'f', 1)
                                 .arg(f.detector()->deviceName());
    }

    // Последней: что было с CUDA. Сборка с CUDA загрузилась; на машине без NVIDIA она не открывает модели —
    // и тогда всё выше посчиталось на процессоре с теми же результатами (TRANSBIK_TEST_CUDA_EXPECT_FAIL=1)
    void cudaRuntimeCheck() {
        if (qEnvironmentVariableIsEmpty("TRANSBIK_TEST_CUDA_DIR"))
            QSKIP("без дополнения CUDA (TRANSBIK_TEST_CUDA_DIR)");
        qInfo().noquote() << "CUDA:" << Ml::runtimeInfo() << "| загружена с CUDA:" << Ml::cudaRuntime() << "| проблема:" << Ml::cudaProblem();
        QVERIFY2(Ml::runtimeLoaded(), "ONNX Runtime так и не загрузился");
        QVERIFY2(Ml::cudaRuntime(), qPrintable(QStringLiteral("сборка с CUDA не загрузилась: ") + Ml::cudaProblem()));
        if (qEnvironmentVariable("TRANSBIK_TEST_CUDA_EXPECT_FAIL") == QLatin1String("1"))
            QVERIFY2(!Ml::cudaProblem().isEmpty(), "без NVIDIA CUDA должна была отказать");
        qInfo() << "CUDA-check-ok";
    }
};

QTEST_MAIN(TestFind)
#include "test_find.moc"
