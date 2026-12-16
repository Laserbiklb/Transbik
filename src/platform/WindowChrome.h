#pragma once
#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>

// Своя полоса заголовка в цветах программы; при этом окно ведёт себя как обычное окно Windows:
// прилипание к краям, разворот, тень, меню раскладок у кнопки «Развернуть».
class WindowChrome : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
public:
    explicit WindowChrome(QObject *parent = nullptr);
    ~WindowChrome() override;
    void attach(QQuickWindow *window);
    void setItems(QQuickItem *titleBar, QQuickItem *maxButton, const QList<QQuickItem *> &buttons);
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void maxHoveredChanged(bool hovered);
    void maxPressedChanged(bool pressed);

private:
    bool hit(QQuickItem *item, const QPointF &scenePos) const;
    void hook();            // настроить только что созданное окно Windows
    quintptr m_hwnd = 0;    // окно Windows; 0 — его сейчас нет (ещё не создано или закрыто)
    void setHover(bool h);
    void setPress(bool p);
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickItem> m_titleBar, m_maxButton;
    QList<QPointer<QQuickItem>> m_buttons;
    bool m_hover = false, m_press = false;
};
