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

App::App(QObject *parent) : QObject(parent), m_chrome(new WindowChrome(this)) {
    connect(m_chrome, &WindowChrome::maxHoveredChanged, this, [this](bool h) { m_maxHovered = h; emit maxStateChanged(); });
    connect(m_chrome, &WindowChrome::maxPressedChanged, this, [this](bool p) { m_maxPressed = p; emit maxStateChanged(); });
}

void App::init(Settings *settings) { m_settings = settings; }
void App::attachWindow(QQuickWindow *window) { m_chrome->attach(window); }

QString App::version() const { return QStringLiteral(TRANSBIK_VERSION); }

bool App::systemChrome() const {
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

QVariant App::setting(const QString &key, const QVariant &fallback) const { return m_settings->value(key, fallback); }
void App::setSetting(const QString &key, const QVariant &value) { m_settings->setValue(key, value); }

void App::setTitleBarItems(QQuickItem *bar, QQuickItem *maxButton, const QVariantList &buttons) {
    QList<QQuickItem *> list;
    for (const QVariant &v : buttons)
        if (auto *it = qobject_cast<QQuickItem *>(v.value<QObject *>()))
            list << it;
    m_chrome->setItems(bar, maxButton, list);
}

void App::windowReady() {
    qInfo().noquote() << QStringLiteral("Окно готово: %1 мс от запуска").arg(Log::msSinceStart());
}
