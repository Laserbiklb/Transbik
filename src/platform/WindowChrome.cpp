#include "WindowChrome.h"
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QDebug>

#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#endif

WindowChrome::WindowChrome(QObject *parent) : QObject(parent) {}

WindowChrome::~WindowChrome() {
    if (qApp)
        qApp->removeNativeEventFilter(this);
}

void WindowChrome::setItems(QQuickItem *titleBar, QQuickItem *maxButton, const QList<QQuickItem *> &buttons) {
    m_titleBar = titleBar;
    m_maxButton = maxButton;
    m_buttons.clear();
    for (QQuickItem *b : buttons)
        m_buttons << b;
}

bool WindowChrome::hit(QQuickItem *item, const QPointF &scenePos) const {
    return item && item->isVisible() && item->contains(item->mapFromScene(scenePos));
}

void WindowChrome::setHover(bool h) {
    if (h != m_hover) { m_hover = h; emit maxHoveredChanged(h); }
}

void WindowChrome::setPress(bool p) {
    if (p != m_press) { m_press = p; emit maxPressedChanged(p); }
}

// Окно Windows у QML-окна создаётся и уничтожается не раз: появляется при первом показе, пропадает при закрытии
// (окно настроек) и создаётся заново при следующем показе. Поэтому помощник не держится за одно окно Windows,
// а настраивает каждое новое, когда оно появилось, и забывает его, когда оно уходит.
// Само окно здесь никогда не создаётся принудительно (winId() у окна без окна Windows создал бы его —
// а внутри обработки сообщений Windows это заканчивается бесконечным созданием и вылетом).
void WindowChrome::attach(QQuickWindow *window) {
    m_window = window;
    window->installEventFilter(this);
#ifdef Q_OS_WIN
    qApp->installNativeEventFilter(this);
#endif
    if (window->handle())
        hook();
}

bool WindowChrome::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::PlatformSurface) {
        const auto type = static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType();
        if (type == QPlatformSurfaceEvent::SurfaceCreated)
            hook();
        else if (type == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
            m_hwnd = 0;
    }
    return false;
}

void WindowChrome::hook() {
#ifdef Q_OS_WIN
    if (!m_window || !m_window->handle())
        return;
    HWND hwnd = reinterpret_cast<HWND>(m_window->winId()); // окно Windows уже есть — это только его номер
    m_hwnd = quintptr(hwnd);
    m_hover = m_press = false;
    // Стиль обычного окна — тогда Windows сама даёт прилипание, анимации и тень; рамку убираем в WM_NCCALCSIZE.
    SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) | WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU);
    const MARGINS shadow{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
#endif
}

bool WindowChrome::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
#ifdef Q_OS_WIN
    if (!m_window || !m_hwnd || eventType != "windows_generic_MSG")
        return false;
    MSG *msg = static_cast<MSG *>(message);
    HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    if (msg->hwnd != hwnd)
        return false;
    // Для сообщений из очереди (щелчки мыши, клавиши) Qt не даёт места под ответ — result пустой
    qintptr unused = 0;
    if (!result)
        result = &unused;

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (msg->wParam != TRUE)
            return false;
        *result = 0; // вся площадь окна — наша, системной рамки и заголовка нет (и в развёрнутом — см. WM_GETMINMAXINFO)
        return true;
    }
    case WM_GETMINMAXINFO: {
        // наименьший размер окна — как задан в QML (рамки нет, поэтому размер окна = размер содержимого)
        auto *mmi = reinterpret_cast<MINMAXINFO *>(msg->lParam);
        const qreal dpr = m_window->devicePixelRatio();
        mmi->ptMinTrackSize.x = std::max<LONG>(mmi->ptMinTrackSize.x, LONG(std::ceil(m_window->minimumWidth() * dpr)));
        mmi->ptMinTrackSize.y = std::max<LONG>(mmi->ptMinTrackSize.y, LONG(std::ceil(m_window->minimumHeight() * dpr)));
        *result = 0;
        return true;
    }
    case WM_WINDOWPOSCHANGED:
        if (qEnvironmentVariableIsSet("TRANSBIK_DEV_WINPOS")) {
            auto *wp = reinterpret_cast<WINDOWPOS *>(msg->lParam);
            RECT wr, cr;
            GetWindowRect(hwnd, &wr);
            GetClientRect(hwnd, &cr);
            qInfo().noquote() << QStringLiteral("WM_WINDOWPOSCHANGED: развёрнуто %1, %2,%3 %4 × %5, флаги %6; окно %7,%8–%9,%10, содержимое %11 × %12")
                                     .arg(IsZoomed(hwnd)).arg(wp->x).arg(wp->y).arg(wp->cx).arg(wp->cy).arg(wp->flags, 0, 16)
                                     .arg(wr.left).arg(wr.top).arg(wr.right).arg(wr.bottom).arg(cr.right).arg(cr.bottom);
        }
        return false;
    case WM_WINDOWPOSCHANGING: {
        // Развёрнутое окно — ровно рабочая область своего экрана. Windows выдвигает развёрнутое окно со стилем
        // заголовка за край на толщину рамки (размер из WM_GETMINMAXINFO она при этом увеличивает), а срезать запас
        // в WM_NCCALCSIZE нельзя: Qt не узнаёт о срезанном и рисует меньше окна — справа и снизу чёрные полосы.
        // Поэтому место и размер развёрнутого окна ставятся здесь, и оно устроено как обычное: окно = содержимое.
        auto *wp = reinterpret_cast<WINDOWPOS *>(msg->lParam);
        if (qEnvironmentVariableIsSet("TRANSBIK_DEV_WINPOS")) { // для проверки окна на Windows: что приходит
            WINDOWPLACEMENT pl{};
            pl.length = sizeof(pl);
            GetWindowPlacement(hwnd, &pl);
            qInfo().noquote() << QStringLiteral("WM_WINDOWPOSCHANGING: развёрнуто %1, showCmd %2, %3,%4 %5 × %6, флаги %7")
                                     .arg(IsZoomed(hwnd)).arg(pl.showCmd).arg(wp->x).arg(wp->y).arg(wp->cx).arg(wp->cy).arg(wp->flags, 0, 16);
        }
        if (!IsZoomed(hwnd) || (wp->flags & SWP_NOSIZE && wp->flags & SWP_NOMOVE))
            return false;
        RECT target{wp->x, wp->y, wp->x + wp->cx, wp->y + wp->cy};
        HMONITOR mon = (wp->flags & SWP_NOMOVE) ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
                                                : MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(mon, &mi))
            return false;
        RECT work = mi.rcWork;
        // панель задач, которая прячется сама: оставить у её края 1 точку, иначе её не вызвать мышью
        APPBARDATA ab{};
        ab.cbSize = sizeof(ab);
        if (SHAppBarMessage(ABM_GETSTATE, &ab) & ABS_AUTOHIDE) {
            ab.hWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
            if (ab.hWnd && SHAppBarMessage(ABM_GETTASKBARPOS, &ab) && MonitorFromWindow(ab.hWnd, MONITOR_DEFAULTTONEAREST) == mon) {
                switch (ab.uEdge) {
                case ABE_LEFT: work.left += 1; break;
                case ABE_TOP: work.top += 1; break;
                case ABE_RIGHT: work.right -= 1; break;
                default: work.bottom -= 1; break;
                }
            }
        }
        wp->x = work.left;
        wp->y = work.top;
        wp->cx = work.right - work.left;
        wp->cy = work.bottom - work.top;
        wp->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
        return false; // дальше — как обычно (Qt и Windows)
    }
    case WM_NCHITTEST: {
        const POINT pt{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        RECT wr;
        GetWindowRect(hwnd, &wr);
        if (!IsZoomed(hwnd)) {
            const int b = MulDiv(6, GetDpiForWindow(hwnd), 96);
            const bool l = pt.x < wr.left + b, r = pt.x >= wr.right - b, t = pt.y < wr.top + b, bt = pt.y >= wr.bottom - b;
            const LRESULT edge = t && l ? HTTOPLEFT : t && r ? HTTOPRIGHT : bt && l ? HTBOTTOMLEFT : bt && r ? HTBOTTOMRIGHT
                               : l ? HTLEFT : r ? HTRIGHT : t ? HTTOP : bt ? HTBOTTOM : HTNOWHERE;
            if (edge != HTNOWHERE) { setHover(false); *result = edge; return true; }
        }
        POINT cp = pt;
        ScreenToClient(hwnd, &cp);
        const qreal dpr = m_window->devicePixelRatio();
        const QPointF scene(cp.x / dpr, cp.y / dpr);
        if (hit(m_maxButton, scene)) { setHover(true); *result = HTMAXBUTTON; return true; } // Windows 11 покажет раскладки
        setHover(false);
        if (hit(m_titleBar, scene)) {
            for (const auto &b : m_buttons)
                if (hit(b, scene)) { *result = HTCLIENT; return true; }
            *result = HTCAPTION; // за пустое место полосы окно тянут; двойной щелчок — развернуть
            return true;
        }
        *result = HTCLIENT;
        return true;
    }
    case WM_NCMOUSEMOVE:
        if (msg->wParam != HTMAXBUTTON) { setHover(false); setPress(false); }
        return false;
    case WM_NCMOUSELEAVE:
        setHover(false);
        setPress(false);
        return false;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (msg->wParam == HTMAXBUTTON) { setPress(true); *result = 0; return true; }
        return false;
    case WM_NCLBUTTONUP:
        if (msg->wParam == HTMAXBUTTON) {
            const bool was = m_press;
            setPress(false);
            if (was)
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            *result = 0;
            return true;
        }
        return false;
    }
    return false;
#else
    Q_UNUSED(eventType) Q_UNUSED(message) Q_UNUSED(result)
    return false;
#endif
}
