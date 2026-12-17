#pragma once
#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QSize>
#include <QTransform>
#include <array>
#include <vector>

// Трансформация картинок и слоёв кистей (и та же основа — для формы фраз): масштаб, поворот, наклон, искажение,
// перспектива, деформация сеткой. Порядок всегда один: сначала сетка, потом матрица (масштаб, поворот, наклон,
// четыре угла). Картинки — RGBA 8 бит без умножения на прозрачность.
// Счёт идёт от исходной картинки, а не от уже трансформированной: сколько ни правь — качество не теряется.
namespace Transform {

// Сетка: (cols + 1) × (rows + 1) узлов, по строкам сверху вниз, в строке слева направо. Узел — место, куда попала
// эта точка картинки, в точках исходной картинки (у нетронутой сетки узлы стоят ровной решёткой от 0,0 до ширины,высоты).
// Между узлами поверхность плавная и проходит точно через узлы.
struct Mesh {
    int cols = 0, rows = 0;
    std::vector<QPointF> nodes;
    bool isNull() const { return cols <= 0 || rows <= 0 || int(nodes.size()) != (cols + 1) * (rows + 1); }
    QPointF &at(int col, int row) { return nodes[size_t(row) * size_t(cols + 1) + size_t(col)]; }
    const QPointF &at(int col, int row) const { return nodes[size_t(row) * size_t(cols + 1) + size_t(col)]; }
};

// Нетронутая сетка для картинки такого размера («Все узлы на место»)
Mesh identityMesh(QSize size, int cols, int rows);
// Та же форма на сетке другого размера: новые узлы ставятся на ту же поверхность
Mesh resampled(const Mesh &mesh, int cols, int rows);
// Куда сетка уносит точку картинки: u и v — доли ширины и высоты (0…1)
QPointF meshPoint(const Mesh &mesh, double u, double v);

struct Params {
    Mesh mesh;         // пустая — сетки нет
    QTransform matrix; // из точек исходной картинки (после сетки) — в точки результата
    bool isIdentity() const { return mesh.isNull() && matrix.isIdentity(); }
};

// Масштаб (в долях: 1 — как было; отрицательный — отражение), поворот (градусы против часовой стрелки; в Photoshop
// угол считается по часовой — там знак обратный), наклон по горизонтали и вертикали (градусы, в ту же сторону, что
// «Наклон» в Photoshop) — всё вокруг точки pivot; потом сдвиг на move.
// Порядок как в Photoshop: масштаб, наклон, поворот. Сверено с Photoshop 2020 по образцам 17 декабря 2026.
QTransform affine(double scaleX, double scaleY, double angle, double skewX, double skewY, QPointF pivot, QPointF move = {});
// Искажение и перспектива: куда поставить четыре угла картинки (левый верхний, правый верхний, правый нижний, левый нижний).
// Возвращает false, если так нельзя: углы на одной прямой, четырёхугольник вывернут или вогнут.
bool fromCorners(QSize size, const std::array<QPointF, 4> &corners, QTransform &matrix);
// Где окажутся четыре угла картинки (в том же порядке)
std::array<QPointF, 4> corners(QSize size, const QTransform &matrix);
// Годится ли матрица: картинка не схлопнута в линию и не уходит «за горизонт»
bool isValid(QSize size, const QTransform &matrix);

struct Result {
    QImage image;  // пустая — трансформация невозможна (см. isValid)
    QPoint offset; // где левый верхний угол результата относительно левого верхнего угла исходной картинки
};

// Трансформировать картинку. Края сглажены, при уменьшении нет ряби и ступенек, цвет у прозрачного края не темнеет.
Result apply(const QImage &image, const Params &params);

}
