#include "app/App.h"
#include "app/Chapter.h"
#include "app/RecentModel.h"
#include "app/ThumbProvider.h"
#include "core/CrashDumps.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include <QFontDatabase>
#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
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

// Запоминаются обычный размер, место и развёрнутость. Окно открывается, как было; если заголовок окна
// не попадает ни на один экран (монитор отключили) — по центру. Минимум 1000×640, по умолчанию 1440×900.
void placeWindow(QQuickWindow *w, Settings *s) {
    const QRect saved = s->value(QStringLiteral("window/rect")).toRect();
    QRect r = saved.isValid() ? saved : QRect(0, 0, 1440, 900);
    r.setSize(r.size().expandedTo(QSize(1000, 640)));
    const QRect title(r.left(), r.top(), r.width(), 44);
    bool visible = false;
    for (QScreen *sc : QGuiApplication::screens())
        visible = visible || sc->availableGeometry().intersects(title);
    if (!saved.isValid() || !visible) {
        const QRect a = QGuiApplication::primaryScreen()->availableGeometry();
        r.setSize(r.size().boundedTo(a.size()));
        r.moveCenter(a.center());
    }
    w->setGeometry(r);
    if (s->value(QStringLiteral("window/maximized")).toBool())
        w->showMaximized();
    else
        w->show();

    auto remember = [w, s] {
        if (w->visibility() == QWindow::Windowed)
            s->setValue(QStringLiteral("window/rect"), w->geometry());
        if (w->visibility() == QWindow::Windowed || w->visibility() == QWindow::Maximized)
            s->setValue(QStringLiteral("window/maximized"), w->visibility() == QWindow::Maximized);
    };
    QObject::connect(w, &QWindow::xChanged, w, remember);
    QObject::connect(w, &QWindow::yChanged, w, remember);
    QObject::connect(w, &QWindow::widthChanged, w, remember);
    QObject::connect(w, &QWindow::heightChanged, w, remember);
    QObject::connect(w, &QWindow::visibilityChanged, w, remember);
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
    Paths::init(programDir);
    Log::init();
    CrashDumps::install();
    qInfo().noquote() << QStringLiteral("Transbik 2 %1 запускается · папка %2").arg(QStringLiteral(TRANSBIK_VERSION), QDir::toNativeSeparators(Paths::programDir()));

    Settings settings(Paths::settingsFile());
    settings.load();
    App::instance()->init(&settings);
    Chapter::instance()->init(&settings);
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
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    App::instance()->attachWindow(window);
    placeWindow(window, &settings);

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
    settings.saveNow();
    qInfo() << "Transbik 2 закрыт";
    return code;
}
