#pragma once
#include <QPointF>
#include <QSizeF>

// Расчёт масштаба и места страницы в окне — отдельно от рисования, чтобы проверять автотестами.
// zoom — точек экрана на точку страницы (1.0 = 100%, настоящий размер). offset — левый верхний угол
// страницы в окне в логических точках; dpr — сколько точек экрана в одной логической.
namespace ViewMath {
constexpr double kMinZoom = 0.02;
constexpr double kMaxZoom = 32.0;   // 3200%
constexpr double kWheelStep = 1.2;  // шаг колеса
constexpr double kPadX = 16;        // поля вокруг страницы в режиме «Целиком»
constexpr double kPadY = 73;        // сверху и снизу — место под полосой кнопок и полосой масштаба

struct View {
    double zoom = 1;
    QPointF offset;
};

double fitZoom(QSizeF page, QSizeF view, double dpr);
QSizeF shownSize(QSizeF page, double zoom, double dpr);
// Страница меньше окна — по центру; больше — её край не уходит от края окна дальше поля.
QPointF clampOffset(QSizeF page, QSizeF view, double dpr, double zoom, QPointF offset);
View fit(QSizeF page, QSizeF view, double dpr);
// Новый масштаб так, чтобы место страницы под точкой anchor осталось под ней.
View zoomAbout(QSizeF page, QSizeF view, double dpr, View from, double zoom, QPointF anchor);
View pan(QSizeF page, QSizeF view, double dpr, View from, QPointF delta);
}
