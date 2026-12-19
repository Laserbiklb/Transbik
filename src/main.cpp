#include <QThreadPool>
#include "app/App.h"
#include <QImageReader>
#include "app/Chapter.h"
#include "app/Models.h"
#include "core/ComfyServer.h"
#include "app/RecentModel.h"
#include "app/ThumbProvider.h"
#include "core/CrashDumps.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include <QFontDatabase>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickGraphicsConfiguration>
#include <QQuickWindow>
#include <QScreen>
#include <QTimer>

namespace {
void loadFonts() {
    for (const char *w : {"Regular", "Medium", "SemiBold", "Bold", "ExtraBold"})
        if (QFontDatabase::addApplicationFont(QStringLiteral(":/qt/qml/Transbik/assets/fonts/Inter-%1.ttf").arg(QLatin1String(w))) < 0)
            qWarning() << "Шрифт Inter не загрузился:" << w;
    QFont font(QStringLiteral("Inter"));
    font.setPixelSize(13);
    QGuiApplication::setFont(font);
}

}

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("Transbik 2"));

    QString programDir = QCoreApplication::applicationDirPath();
#ifdef TRANSBIK_DEV
    // Ключи для проверок: --dev-home папка, --dev-shot файл.png, --dev-ms N, --dev-action имя
    QString devShot;
    int devMs = 1500;
    const QStringList args = app.arguments();
    for (int i = 1; i + 1 < args.size(); i += 2) {
        if (args[i] == QLatin1String("--dev-home")) programDir = args[i + 1];
        else if (args[i] == QLatin1String("--dev-shot")) devShot = args[i + 1];
        else if (args[i] == QLatin1String("--dev-ms")) devMs = args[i + 1].toInt();
        else if (args[i] == QLatin1String("--dev-action")) App::instance()->setDevAction(args[i + 1]);
    }
#endif
    QImageReader::setAllocationLimit(4096); // длинные ленты и большие сканы: предел Qt по умолчанию (256 МБ) им мал
    Paths::init(programDir);
    Log::init();
    CrashDumps::install();
    qInfo().noquote() << QStringLiteral("Transbik 2 %1 запускается · папка %2").arg(QStringLiteral(TRANSBIK_VERSION), QDir::toNativeSeparators(Paths::programDir()));


    Settings settings(Paths::settingsFile());
    settings.load();
    App::instance()->init(&settings);
    Chapter::instance()->init(&settings);
    Models::instance()->init(&settings);
    Models::instance()->useCudaIfInstalled(); // до первой загрузки ONNX Runtime
    RecentModel::instance()->load();
    loadFonts();
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("thumb"), new ThumbProvider);
    engine.loadFromModule("Transbik", "Main");
    if (engine.rootObjects().isEmpty()) {
        qCritical() << "Окно не создалось";
        return 1;
    }
    // Запас готовых шейдеров видеокарты Qt по умолчанию кладёт в профиль пользователя Windows.
    // У нас всё своё — в папке программы: data/cache/gpu.bin. Путь передаётся окнам строкой, а не переменной
    // окружения: в Windows переменная хранит путь в однобайтовой кодировке, и русские буквы в пути к программе
    // ломались — кэш не писался. Окна (главное и настройки) ещё не показаны — успеваем до запуска видеокарты.
    const QString gpuCache = QDir::toNativeSeparators(QDir(Paths::cacheDir()).filePath(QStringLiteral("gpu.bin")));
    QDir().mkpath(Paths::cacheDir());
    for (QWindow *w : QGuiApplication::topLevelWindows())
        if (auto *q = qobject_cast<QQuickWindow *>(w)) {
            QQuickGraphicsConfiguration cfg = q->graphicsConfiguration();
            cfg.setPipelineCacheSaveFile(gpuCache);
            if (QFileInfo::exists(gpuCache))
                cfg.setPipelineCacheLoadFile(gpuCache);
            q->setGraphicsConfiguration(cfg);
        }
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    App::instance()->attachWindow(window);
    App::instance()->placeWindow(window, QStringLiteral("window"), 1440, 900);

#ifdef TRANSBIK_DEV
    if (!devShot.isEmpty()) {
        QTimer::singleShot(devMs, window, [window, devShot] {
            QQuickWindow *target = window;
            for (QWindow *w : QGuiApplication::topLevelWindows()) // открыто окно настроек — снимаем его
                if (auto *q = qobject_cast<QQuickWindow *>(w); q && q != window && q->isVisible())
                    target = q;
            target->grabWindow().save(devShot);
            QCoreApplication::quit();
        });
    }
#endif
    const int code = app.exec();
    Chapter::instance()->close();
    // работа в фоне остановлена — дать ей закончиться, пока программа ещё жива (Qwen: прервать задание в ComfyUI)
    QThreadPool::globalInstance()->waitForDone(10000);
    ComfyServer::stop();     // свой ComfyUI закрывается вместе с программой
    settings.saveNow();
    qInfo() << "Transbik 2 закрыт";
    return code;
}
