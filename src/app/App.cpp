#include "App.h"
#include "PixelSnap.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "core/Translation.h"
#include "core/ModelApi.h"
#include "platform/WindowChrome.h"
#include <QGuiApplication>
#include <QScreen>
#include <QJSValue>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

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
void App::setSetting(const QString &key, const QVariant &value) {
    // списки и объекты из окна приходят как QJSValue — в настройки кладётся обычное значение
    if (value.metaType() == QMetaType::fromType<QJSValue>())
        m_settings->setValue(key, value.value<QJSValue>().toVariant());
    else
        m_settings->setValue(key, value);
}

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

#include "PageView.h"
#include "engine/Compositor.h"

void App::devDemoLayers(QQuickItem *pageView) {
    auto *view = qobject_cast<PageView *>(pageView);
    if (!view || view->pageSize().isEmpty())
        return;
    const QSize page = view->pageSize();
    auto pattern = [&](int w, int h, int k, int alpha) {
        QImage img(w, h, QImage::Format_RGBA8888);
        for (int y = 0; y < h; ++y) {
            uchar *p = img.scanLine(y);
            for (int x = 0; x < w; ++x, p += 4) {
                p[0] = uchar((x / 3 + k * 60) % 256);
                p[1] = uchar((y / 2 + x / 5 * k) % 256);
                p[2] = uchar(((x + y) / 4 + k * 90) % 256);
                p[3] = uchar(alpha);
            }
        }
        return img;
    };
    Layer tint;
    tint.id = QStringLiteral("demo-tint");
    tint.image = pattern(page.width(), page.height(), 1, 255);
    tint.blend = Blend::Mode::Multiply;
    tint.opacity = 0.6f;
    tint.mask = QImage(page.width() / 2, page.height() / 2, QImage::Format_Grayscale8);
    for (int y = 0; y < tint.mask.height(); ++y)
        for (int x = 0; x < tint.mask.width(); ++x)
            tint.mask.scanLine(y)[x] = uchar((x + y) % 256);
    tint.maskPos = QPoint(page.width() / 4, page.height() / 8);
    tint.maskOutside = 90;
    Layer pic;
    pic.id = QStringLiteral("demo-pic");
    pic.image = pattern(500, 420, 2, 200);
    pic.pos = QPoint(page.width() / 3, page.height() / 5);
    pic.blend = Blend::Mode::Screen;
    Layer over;
    over.id = QStringLiteral("demo-over");
    over.image = pattern(page.width(), 700, 3, 255);
    over.pos = QPoint(0, page.height() / 4);
    over.blend = Blend::Mode::Overlay;
    Layer base;
    base.id = QStringLiteral("demo-base");
    base.image = pattern(380, 380, 4, 255);
    base.pos = QPoint(page.width() / 2 - 100, page.height() / 3);
    Layer clipped;
    clipped.id = QStringLiteral("demo-clipped");
    clipped.image = pattern(page.width(), page.height(), 5, 180);
    clipped.clip = true;
    clipped.blend = Blend::Mode::Difference;
    Layer grp;
    grp.kind = Layer::Kind::Group;
    grp.id = QStringLiteral("demo-group");
    grp.opacity = 0.8f;
    grp.children = {over, base, clipped};
    view->setExtraLayers({tint, pic, grp});
    qInfo().noquote() << "Пробные слои положены на страницу";
}

// Левый верхний угол просмотра в точках экрана (целые: просмотр стоит на точках экрана)
static QPointF devOrigin(PageView *view) {
    const QPointF k = PixelSnap::realScale(view->window());
    const QPointF o = view->mapToScene(QPointF(0, 0));
    return QPointF(std::round(o.x() * k.x()), std::round(o.y() * k.y()));
}

void App::devCheckShown(QQuickItem *pageView) {
    auto *view = qobject_cast<PageView *>(pageView);
    if (!view || !view->window() || view->pageSize().isEmpty())
        return;
    const QImage shown = view->window()->grabWindow().convertToFormat(QImage::Format_RGBA8888);
    const QImage ref = Compositor::flatten(view->layers(), view->pageSize());
    const double dpr = view->window()->effectiveDevicePixelRatio();
    const ViewMath::View v = view->view();
    if (qAbs(v.zoom - 1.0) > 1e-6) {
        qWarning("Сверка показа с эталоном делается на 100%%");
        return;
    }
    const QPointF origin = devOrigin(view);
    const int ox = int(ViewMath::snapOffset(v.offset.x(), dpr)), oy = int(ViewMath::snapOffset(v.offset.y(), dpr));
    // Середина страницы на экране — мимо кнопок, лежащих поверх
    const QRect box(int(origin.x()) + 40, int(origin.y() + 120 * dpr), int(view->width()) - 80, int(view->height() - 230 * dpr)); // просмотр меряется в точках экрана
    int maxDiff = 0;
    qint64 n = 0, bad = 0;
    for (int y = box.top(); y <= box.bottom() && y < shown.height(); ++y)
        for (int x = box.left(); x <= box.right() && x < shown.width(); ++x) {
            const int px = x - int(origin.x()) - ox, py = y - int(origin.y()) - oy;
            if (px < 0 || py < 0 || px >= ref.width() || py >= ref.height())
                continue;
            const uchar *a = shown.constScanLine(y) + x * 4, *b = ref.constScanLine(py) + px * 4;
            const int d = qMax(qAbs(a[0] - b[0]), qMax(qAbs(a[1] - b[1]), qAbs(a[2] - b[2])));
            maxDiff = qMax(maxDiff, d);
            bad += d > 1;
            ++n;
        }
    if (n < 10000 || maxDiff > 1)
        qWarning().noquote() << QStringLiteral("Показ не совпал с эталоном: сверено точек %1, отличие до %2, точек с отличием больше 1 — %3").arg(n).arg(maxDiff).arg(bad);
    else
        qInfo().noquote() << QStringLiteral("Показ совпал с эталоном: сверено точек %1, отличие не больше %2 [shown-ok]").arg(n).arg(maxDiff);
}

void App::devCheckSharp(QQuickItem *pageView) {
    auto *view = qobject_cast<PageView *>(pageView);
    if (!view || !view->window() || view->pageSize().isEmpty())
        return;
    const double dpr = view->window()->effectiveDevicePixelRatio();
    const ViewMath::View v = view->view();
    const QImage shown = view->window()->grabWindow().convertToFormat(QImage::Format_RGBA8888);
    const QImage full = Compositor::flatten(view->layers(), view->pageSize());
    const QSize size(int(std::lround(full.width() * v.zoom)), int(std::lround(full.height() * v.zoom)));
    const QImage ref = full.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
    const QPointF origin = devOrigin(view);
    const int ox = int(origin.x()) + int(ViewMath::snapOffset(v.offset.x(), dpr)), oy = int(origin.y()) + int(ViewMath::snapOffset(v.offset.y(), dpr));
    const QRect inside = QRect(int(origin.x()), int(origin.y()), int(view->width()), int(view->height()))
                             .intersected(shown.rect()).adjusted(4, 4, -4, int(-100 * dpr));
    // Резкость — средняя разница соседних точек; отличие — средняя разница с эталонным уменьшением
    double diff = 0, sharpShown = 0, sharpRef = 0;
    qint64 n = 0;
    for (int y = 60; y < ref.height() - 60; ++y)
        for (int x = 8; x < ref.width() - 9; ++x) {
            const int sx = x + ox, sy = y + oy;
            // только внутри самой страницы на экране и мимо кнопок, лежащих поверх неё снизу
            if (sx < inside.left() || sy < inside.top() || sx + 1 > inside.right() || sy > inside.bottom())
                continue;
            const uchar *a = shown.constScanLine(sy) + sx * 4, *b = ref.constScanLine(y) + x * 4;
            for (int c = 0; c < 3; ++c) {
                diff += qAbs(a[c] - b[c]);
                sharpShown += qAbs(a[c] - a[c + 4]);
                sharpRef += qAbs(b[c] - b[c + 4]);
            }
            ++n;
        }
    if (n < 10000 || sharpRef <= 0) {
        qWarning("Сверка резкости: страница не попала в окно");
        return;
    }
    const double mad = diff / (n * 3), ratio = sharpShown / sharpRef;
    const QString text = QStringLiteral("масштаб %1%, сверено точек %2, среднее отличие %3 из 255, резкость %4% от эталонного уменьшения")
                             .arg(qRound(v.zoom * 100)).arg(n).arg(mad, 0, 'f', 2).arg(qRound(ratio * 100));
    if (mad > 3.0 || ratio < 0.95)
        qWarning().noquote() << "Отдалённая страница не совпала с эталоном:" << text;
    else
        qInfo().noquote() << "Отдалённая страница совпала с эталоном:" << text << "[sharp-ok]";
}

bool App::devCheckClient(QQuickWindow *window, const QString &what) {
#ifdef Q_OS_WIN
    if (!window || !window->handle())
        return false;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    RECT rc;
    GetClientRect(hwnd, &rc);
    const qreal dpr = window->devicePixelRatio();
    const int qw = qRound(window->width() * dpr), qh = qRound(window->height() * dpr);
    const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
    bool ok = qAbs(qw - cw) <= 1 && qAbs(qh - ch) <= 1;
    QString line = QStringLiteral("Окно %1: рисую %2 × %3, окно Windows %4 × %5").arg(what).arg(qw).arg(qh).arg(cw).arg(ch);
    {   // как Qt видит окно: место и размер содержимого, поля рамки
        const QMargins m = window->frameMargins();
        RECT wr0;
        GetWindowRect(hwnd, &wr0);
        POINT c0{0, 0};
        ClientToScreen(hwnd, &c0);
        line += QStringLiteral(" [Qt: %1,%2 %3 × %4, поля %5,%6,%7,%8; Windows: окно %9,%10–%11,%12, содержимое с %13,%14]")
                    .arg(window->x()).arg(window->y()).arg(window->width()).arg(window->height())
                    .arg(m.left()).arg(m.top()).arg(m.right()).arg(m.bottom())
                    .arg(wr0.left).arg(wr0.top).arg(wr0.right).arg(wr0.bottom).arg(c0.x).arg(c0.y);
    }
    // развёрнутое окно должно стоять ровно в рабочей области экрана (не заходить за край)
    if (IsZoomed(hwnd)) {
        RECT wr;
        GetWindowRect(hwnd, &wr);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT &a = mi.rcWork;
        line += QStringLiteral(", окно на экране %1,%2–%3,%4, рабочая область %5,%6–%7,%8")
                    .arg(wr.left).arg(wr.top).arg(wr.right).arg(wr.bottom).arg(a.left).arg(a.top).arg(a.right).arg(a.bottom);
        POINT c{0, 0};
        ClientToScreen(hwnd, &c);
        const QQuickItem *ci = window->contentItem();
        const int l = c.x + qRound(ci->x() * dpr), t = c.y + qRound(ci->y() * dpr);
        const int r = l + qRound(ci->width() * dpr), b = t + qRound(ci->height() * dpr);
        line += QStringLiteral(", содержимое программы %1,%2–%3,%4").arg(l).arg(t).arg(r).arg(b);
        if (qAbs(l - a.left) > 1 || qAbs(t - a.top) > 1 || qAbs(r - a.right) > 1 || qAbs(b - a.bottom) > 1) {
            ok = false;
            line += QStringLiteral(" — содержимое программы не совпадает с рабочей областью");
        }
    }
    if (ok)
        qInfo().noquote() << line;
    else
        qWarning().noquote() << line << (qAbs(qw - cw) > 1 || qAbs(qh - ch) > 1 ? "— чёрные полосы" : "");
    return ok;
#else
    Q_UNUSED(window) Q_UNUSED(what)
    return true;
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

void App::setLineHeight(QQuickTextDocument *document, qreal px) {
    QTextDocument *doc = document ? document->textDocument() : nullptr;
    if (!doc)
        return;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const QTextBlockFormat f = b.blockFormat();
        if (f.lineHeightType() == QTextBlockFormat::FixedHeight && qFuzzyCompare(f.lineHeight(), px))
            continue;
        // одним шагом с последней правкой — Ctrl+Z в поле отменяет саму правку, а не высоту строки
        QTextCursor c(doc);
        c.joinPreviousEditBlock();
        c.select(QTextCursor::Document);
        QTextBlockFormat lh;
        lh.setLineHeight(px, QTextBlockFormat::FixedHeight);
        c.mergeBlockFormat(lh);
        c.endEditBlock();
        return;
    }
}

QString App::defaultPrompt() const { return Translation::defaultPrompt(); }

QString App::secret(const QString &key) const { return Secret::unprotect(m_settings->value(key).toString()); }

void App::setSecret(const QString &key, const QString &plain) {
    if (plain.trimmed() == secret(key))
        return;
    m_settings->setValue(key, Secret::protect(plain.trimmed()));
}
