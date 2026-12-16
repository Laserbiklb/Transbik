#pragma once
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QSize>

// Фильтры для картинок и слоёв кистей: размытие по Гауссу, шум, резкость. Меняют сами точки слоя (в отличие от
// корректирующих слоёв). Картинки — RGBA 8 бит без умножения на прозрачность. Образец — Photoshop.
namespace Filters {

struct Result {
    QImage image;
    QPoint offset; // на сколько сдвинулся левый верхний угол картинки (размытие выходит за прежние края: числа ≤ 0)
};

enum class Edge {
    Transparent, // за краем картинки пусто — размытое выходит наружу, картинка становится больше (обычный слой)
    Repeat,      // за краем — те же точки, что на краю; размер не меняется (слой во всю страницу: оригинал, чистая страница)
};

// То же по каждой стороне отдельно: true — за этим краем повторяются крайние точки (и картинка в эту сторону не растёт).
// Так поступает Photoshop у краёв документа: слой, который упирается в край страницы, у этого края не «гаснет».
struct Sides {
    bool left = false, top = false, right = false, bottom = false;
};
// Какими сторонами слой (его место на странице) упирается в края страницы
Sides sidesTouching(const QRect &layer, const QSize &page);

// Размытие по Гауссу. radius — «Радиус» в точках, как в Photoshop (0,1…1000).
Result gaussianBlur(const QImage &image, double radius, Edge edge = Edge::Transparent);
Result gaussianBlur(const QImage &image, double radius, Sides repeat);
// То же, но честным счётом без ускорений — эталон для проверки быстрого способа (медленно на больших радиусах)
Result gaussianBlurExact(const QImage &image, double radius, Edge edge = Edge::Transparent);

struct Noise {
    double amount = 10;    // «Количество», проценты (0,1…400)
    bool gaussian = false; // распределение: равномерное или по Гауссу
    bool monochrome = false; // один и тот же шум во всех трёх каналах (серое зерно)
    quint32 seed = 1;      // число, от которого зависит рисунок шума: то же число — тот же рисунок
};
// Добавить шум. Прозрачность не меняется; совсем прозрачные точки не трогаются.
QImage addNoise(const QImage &image, const Noise &noise);

struct Sharpen {
    double amount = 100;     // «Эффект», проценты (1…500)
    double radius = 1.0;     // «Радиус», точки (0,1…64)
    double reduceNoise = 0;  // «Уменьшить шум», проценты (0…100): мелкая рябь не усиливается; 0 — как в Photoshop
    // Узкий ореол — наша резкость, похожая на новую «Умную резкость» Photoshop (решение Дмитрия 16 декабря 2026).
    // Классическая — «Контурная резкость» Photoshop точка в точку; в программе не показывается, нужна для сверки.
    enum class Mode { Narrow, Classic };
    Mode mode = Mode::Narrow;
};
// Резкость. Размер картинки не меняется.
QImage smartSharpen(const QImage &image, const Sharpen &sharpen);

// Применить фильтр только к выделенному: там, где выделение белое, — точки из filtered, где чёрное — из original.
// selection — Grayscale8, selectionPos — его место относительно левого верхнего угла original; вне выделения — как чёрное.
// Обе картинки одного размера.
QImage inSelection(const QImage &original, const QImage &filtered, const QImage &selection, QPoint selectionPos);

}
