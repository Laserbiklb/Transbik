#include "WindowChrome.h"
#include <QGuiApplication>

#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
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

void WindowChrome::attach(QQuickWindow *window) {
    m_window = window;
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    // Стиль обычного окна — тогда Windows сама даёт прилипание, анимации и тень; рамку убираем в WM_NCCALCSIZE.
    SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) | WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU);
    const MARGINS shadow{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    qApp->installNativeEventFilter(this);
#endif
}

bool WindowChrome::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) {
#ifdef Q_OS_WIN
    if (!m_window || eventType != "windows_generic_MSG")
        return false;
    MSG *msg = static_cast<MSG *>(message);
    HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (msg->hwnd != hwnd)
        return false;

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (msg->wParam != TRUE)
            return false;
        if (IsZoomed(hwnd)) {
            // Развёрнутое окно Windows выдвигает за край экрана на толщину рамки — возвращаем его в экран.
            auto *p = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
            const UINT dpi = GetDpiForWindow(hwnd);
            const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            const int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + pad;
            const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + pad;
            p->rgrc[0].left += fx;
            p->rgrc[0].right -= fx;
            p->rgrc[0].top += fy;
            p->rgrc[0].bottom -= fy;
        }
        *result = 0; // вся площадь окна — наша, системной рамки и заголовка нет
        return true;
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
