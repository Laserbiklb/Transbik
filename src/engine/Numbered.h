#pragma once
#include <QByteArray>
#include <QImage>
#include <QList>

// Картинки «С номерами» (для ChatGPT): страница, уменьшенная до 1800 точек по длинной стороне,
// у каждой фразы — красная рамка и номер в красной плашке с белой обводкой у левого верхнего угла.
// Размеры — как в старом Transbik: высота цифр ≈ 2,2 % короткой стороны (не меньше 16 точек),
// толщина рамки — девятая часть размера шрифта (не меньше 2). Шрифт номеров — Inter жирный.
namespace Numbered {

struct Item {
    int n = 0;
    int x = 0, y = 0, w = 0, h = 0;   // рамка в точках исходной страницы
};

constexpr int kLongSide = 1800;
constexpr int kJpegQuality = 86;

// fontData — файл шрифта номеров (Inter-Bold.ttf)
QImage render(const QImage &page, const QList<Item> &items, const QByteArray &fontData);

} // namespace Numbered
