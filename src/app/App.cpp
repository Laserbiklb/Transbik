#include "App.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "platform/WindowChrome.h"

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
