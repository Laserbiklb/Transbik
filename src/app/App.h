#pragma once
#include <QObject>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>

class Settings;
class WindowChrome;

// Связь окна (QML) с программой: настройки, своя полоса заголовка, сведения о программе.
class App : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool systemChrome READ systemChrome CONSTANT)   // рамку и края окна ведёт Windows
    Q_PROPERTY(bool maxHovered READ maxHovered NOTIFY maxStateChanged)
    Q_PROPERTY(bool maxPressed READ maxPressed NOTIFY maxStateChanged)
    Q_PROPERTY(QString devAction READ devAction CONSTANT)
public:
    static App *instance();
    static App *create(QQmlEngine *, QJSEngine *);

    void init(Settings *settings);
    void attachWindow(QQuickWindow *window);
    Settings *settings() const { return m_settings; }

    QString version() const;
    bool systemChrome() const;
    bool maxHovered() const { return m_maxHovered; }
    bool maxPressed() const { return m_maxPressed; }
    QString devAction() const { return m_devAction; }
    void setDevAction(const QString &a) { m_devAction = a; }

    Q_INVOKABLE QVariant setting(const QString &key, const QVariant &fallback = {}) const;
    Q_INVOKABLE void setSetting(const QString &key, const QVariant &value);
    Q_INVOKABLE void setTitleBarItems(QQuickItem *bar, QQuickItem *maxButton, const QVariantList &buttons);
    Q_INVOKABLE void windowReady();

signals:
    void maxStateChanged();

private:
    explicit App(QObject *parent = nullptr);
    Settings *m_settings = nullptr;
    WindowChrome *m_chrome = nullptr;
    bool m_maxHovered = false, m_maxPressed = false;
    QString m_devAction;
};
