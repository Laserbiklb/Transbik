#pragma once
#include <QRectF>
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
// Сдвиг страницы в точках экрана — всегда целое число: страница ложится точка в точку.
// Одно правило для показа и для проверок (половинки вроде −446,5 округляются одинаково).
double snapOffset(double logical, double dpr);
// Сколько точек экрана приходится на логическую точку по одной оси на самом деле. Qt рисует окно шириной
// devicePx точек экрана как round(devicePx / dpr) логических точек; если не делится нацело, выходит не ровно dpr.
double axisScale(int devicePx, double dpr);
// Рамка элемента, поставленная на точки экрана. x, y — сдвиг внутри исходной рамки в логических точках;
// widthPx, heightPx — размер в точках экрана (целые). Начало в точках экрана тоже целое.
struct Snapped {
    double x = 0, y = 0;
    int widthPx = 0, heightPx = 0;
};
Snapped snapToPixels(QPointF sceneOrigin, QSizeF size, double scaleX, double scaleY);
}
