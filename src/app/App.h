#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQuickTextDocument>

class Settings;
class WindowChrome;

// Связь окна (QML) с программой: настройки, своя полоса заголовка, сведения о программе.
class App : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool systemChrome READ systemChrome CONSTANT)   // рамку и края окна ведёт Windows
    Q_PROPERTY(bool ownFrame READ ownFrame CONSTANT)           // своя полоса заголовка (иначе — обычная рамка Windows)
    Q_PROPERTY(QObject *maxWindow READ maxWindow NOTIFY maxStateChanged) // окно, у чьей кнопки «Развернуть» сейчас мышь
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
    bool ownFrame() const { return m_ownFrame; }
    QObject *maxWindow() const { return m_maxWindow; }
    bool maxHovered() const { return m_maxHovered; }
    bool maxPressed() const { return m_maxPressed; }
    QString devAction() const { return m_devAction; }
    void setDevAction(const QString &a) { m_devAction = a; }

    Q_INVOKABLE QVariant setting(const QString &key, const QVariant &fallback = {}) const;
    Q_INVOKABLE void setSetting(const QString &key, const QVariant &value);
    Q_INVOKABLE void setTitleBarItems(QQuickWindow *window, QQuickItem *bar, QQuickItem *maxButton, const QVariantList &buttons);
    // Окно открывается, как было: запоминаются обычный размер, место и развёрнутость (настройки <key>/rect, <key>/maximized).
    // Первый раз — по центру окна over (или экрана). Если заголовок не попадает ни на один экран — тоже по центру.
    Q_INVOKABLE void placeWindow(QQuickWindow *window, const QString &key, int defaultWidth, int defaultHeight, QQuickWindow *over = nullptr);
    Q_INVOKABLE void windowReady();
    // Высота строки в поле ввода (у TextEdit в Qt её нет): ставится всем абзацам, вызывать при каждой смене текста
    Q_INVOKABLE void setLineHeight(QQuickTextDocument *document, qreal px);
    // Задание для ChatGPT по умолчанию (как в старом Transbik) — показывается в настройках «Перевод»
    Q_INVOKABLE QString defaultPrompt() const;
    // Ключ сервиса модели: в настройках хранится зашифрованным (Windows — DPAPI)
    Q_INVOKABLE QString secret(const QString &key) const;
    Q_INVOKABLE void setSecret(const QString &key, const QString &plain);
    // Замер «от щелчка по главе до показанной первой страницы» (такой же, как добавлен в старый Transbik)
    void markOpenStart() { m_openTimer.start(); }
    qint64 takeOpenMs() { const qint64 ms = m_openTimer.isValid() ? m_openTimer.elapsed() : -1; m_openTimer.invalidate(); return ms; }
#ifdef TRANSBIK_DEV
    // Для проверок: записать строку в журнал; щёлкнуть по своей кнопке «Развернуть» так, как это делает Windows
    Q_INVOKABLE void devLog(const QString &text);
    Q_INVOKABLE QString env(const QString &name) const { return qEnvironmentVariable(name.toLatin1().constData()); }   // переменная окружения (для проверок)
    Q_INVOKABLE void devClickMax(QQuickWindow *window);
    // Рисует ли программа на всё окно Windows: размер сцены Qt против клиентской области окна (иначе — чёрные полосы)
    Q_INVOKABLE bool devCheckClient(QQuickWindow *window, const QString &what);
    Q_INVOKABLE bool devHasOwner(QQuickWindow *window) const;   // окно привязано к другому (Windows свернёт его в полоску, а не на панель задач)
    // Положить на страницу пробные слои (наложения, маска, группа, обтравка) и сверить показанное на экране с эталоном
    Q_INVOKABLE void devDemoLayers(QQuickItem *pageView);
    Q_INVOKABLE void devCheckShown(QQuickItem *pageView);
    // Отдалённая страница: показанное сверяется с качественным уменьшением эталона (среднее отличие и резкость)
    Q_INVOKABLE void devCheckSharp(QQuickItem *pageView);
#endif

signals:
    void maxStateChanged();
    void settingChanged(const QString &key);

private:
    explicit App(QObject *parent = nullptr);
    Settings *m_settings = nullptr;
    WindowChrome *chromeFor(QQuickWindow *window);
    QHash<QQuickWindow *, WindowChrome *> m_chromes;
    QObject *m_maxWindow = nullptr;
    bool m_ownFrame = true;
    QElapsedTimer m_openTimer;
    bool m_maxHovered = false, m_maxPressed = false;
    QString m_devAction;
};
