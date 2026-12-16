#include "App.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "platform/WindowChrome.h"
#include <QGuiApplication>
#include <QScreen>

App *App::instance() {
    static App *a = new App;
    return a;
}

App *App::create(QQmlEngine *, QJSEngine *) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

App::App(QObject *parent) : QObject(parent) {}

void App::init(Settings *settings) {
    m_settings = settings;
    // «Рамка: своя / обычная Windows» читается один раз при запуске
    m_ownFrame = settings->value(QStringLiteral("window/frame"), QStringLiteral("own")).toString() != QLatin1String("system");
    connect(settings, &Settings::changed, this, &App::settingChanged);
}

// У каждого окна со своей полосой заголовка — свой помощник (главное окно, окно настроек)
WindowChrome *App::chromeFor(QQuickWindow *window) {
    if (WindowChrome *c = m_chromes.value(window))
        return c;
    auto *c = new WindowChrome(this);
    m_chromes.insert(window, c);
    connect(window, &QObject::destroyed, this, [this, window, c] { m_chromes.remove(window); c->deleteLater(); });
    connect(c, &WindowChrome::maxHoveredChanged, this, [this, window](bool h) {
        if (h || m_maxWindow == window) { m_maxWindow = window; m_maxHovered = h; emit maxStateChanged(); }
    });
    connect(c, &WindowChrome::maxPressedChanged, this, [this, window](bool p) {
        if (p || m_maxWindow == window) { m_maxWindow = window; m_maxPressed = p; emit maxStateChanged(); }
    });
    c->attach(window);
    return c;
}

void App::attachWindow(QQuickWindow *window) {
    if (m_ownFrame)
        chromeFor(window);
}

QString App::version() const { return QStringLiteral(TRANSBIK_VERSION); }

bool App::systemChrome() const {
#ifdef Q_OS_WIN
    return m_ownFrame;
#else
    return false;
#endif
}

QVariant App::setting(const QString &key, const QVariant &fallback) const { return m_settings->value(key, fallback); }
void App::setSetting(const QString &key, const QVariant &value) { m_settings->setValue(key, value); }

void App::setTitleBarItems(QQuickWindow *window, QQuickItem *bar, QQuickItem *maxButton, const QVariantList &buttons) {
    if (!m_ownFrame || !window)
        return;
    QList<QQuickItem *> list;
    for (const QVariant &v : buttons)
        if (auto *it = qobject_cast<QQuickItem *>(v.value<QObject *>()))
            list << it;
    chromeFor(window)->setItems(bar, maxButton, list);
}

void App::windowReady() {
    qInfo().noquote() << QStringLiteral("Окно готово: %1 мс от запуска").arg(Log::msSinceStart());
}

void App::placeWindow(QQuickWindow *w, const QString &key, int defaultWidth, int defaultHeight, QQuickWindow *over) {
    Settings *s = m_settings;
    const QString rectKey = key + QStringLiteral("/rect"), maxKey = key + QStringLiteral("/maximized");
    // В settings.json прямоугольник лежит списком [x, y, ширина, высота]
    const QVariantList rl = s->value(rectKey).toList();
    const QRect saved = rl.size() == 4 ? QRect(rl[0].toInt(), rl[1].toInt(), rl[2].toInt(), rl[3].toInt()) : QRect();
    QRect r = saved.isValid() ? saved : QRect(0, 0, defaultWidth, defaultHeight);
    r.setSize(r.size().expandedTo(w->minimumSize()));
    const QRect title(r.left(), r.top(), r.width(), 44);
    bool visible = false;
    for (QScreen *sc : QGuiApplication::screens())
        visible = visible || sc->availableGeometry().intersects(title);
    if (!saved.isValid() || !visible) {
        QScreen *screen = over && over->screen() ? over->screen() : QGuiApplication::primaryScreen();
        const QRect a = screen->availableGeometry();
        r.setSize(r.size().boundedTo(a.size()));
        r.moveCenter(over ? over->geometry().center() : a.center());
        // не вылезать за экран
        r.moveLeft(qBound(a.left(), r.left(), qMax(a.left(), a.right() - r.width() + 1)));
        r.moveTop(qBound(a.top(), r.top(), qMax(a.top(), a.bottom() - r.height() + 1)));
    }
    w->setGeometry(r);
    if (s->value(maxKey).toBool())
        w->showMaximized();
    else
        w->show();

    if (w->property("tbPlaced").toBool())
        return; // запоминание уже подключено (окно открывают не первый раз)
    w->setProperty("tbPlaced", true);
    auto remember = [w, s, rectKey, maxKey] {
        if (w->visibility() == QWindow::Windowed)
            s->setValue(rectKey, QVariantList{w->x(), w->y(), w->width(), w->height()});
        if (w->visibility() == QWindow::Windowed || w->visibility() == QWindow::Maximized)
            s->setValue(maxKey, w->visibility() == QWindow::Maximized);
    };
    connect(w, &QWindow::xChanged, w, remember);
    connect(w, &QWindow::yChanged, w, remember);
    connect(w, &QWindow::widthChanged, w, remember);
    connect(w, &QWindow::heightChanged, w, remember);
    connect(w, &QWindow::visibilityChanged, w, remember);
    remember();
}

#ifdef TRANSBIK_DEV
#ifdef Q_OS_WIN
#include <windows.h>
#endif
void App::devLog(const QString &text) { qInfo().noquote() << text; }

bool App::devHasOwner(QQuickWindow *window) const {
    if (!window || !window->handle())
        return false;
#ifdef Q_OS_WIN
    return GetWindow(reinterpret_cast<HWND>(window->winId()), GW_OWNER) != nullptr;
#else
    return window->transientParent() != nullptr;
#endif
}

void App::devClickMax(QQuickWindow *window) {
#ifdef Q_OS_WIN
    if (!window || !window->handle())
        return;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON, 0);
    PostMessageW(hwnd, WM_NCLBUTTONUP, HTMAXBUTTON, 0);
#else
    window->visibility() == QWindow::Maximized ? window->showNormal() : window->showMaximized();
#endif
}
#endif
