#pragma once
#include "Blend.h"
#include "Layer.h"
#include <QColor>
#include <QImage>
#include <QList>
#include <QPoint>

// Эффекты слоя — одни и те же для фраз, картинок и слоёв кистей. Считаются от формы слоя (его непрозрачности):
// обводка, тень, свечение и остальное. Живой показ и готовый файл считаются этим же кодом.
// Там, где эффект есть в Photoshop, он устроен так же, как там.
namespace Effects {

struct Effect {
    enum class Type {
        ColorOverlay, // наложение цвета: красит сами буквы
        Stroke,       // обводка; second — вторая обводка, вокруг первой
        DropShadow,   // тень
        OuterGlow,    // свечение снаружи
    };
    enum class Position { Outside, Inside, Center }; // обводка: снаружи, внутри, по центру края

    Type type = Type::Stroke;
    bool on = true;                 // выключенный эффект остаётся в списке со своими настройками
    QColor color = Qt::black;
    double opacity = 1.0;           // 0…1
    Blend::Mode blend = Blend::Mode::Normal;
    double size = 0;                // обводка — толщина; тень и свечение — размер (ширина мягкого края), точки
    double spread = 0;              // «размах» тени и свечения, 0…1: какая доля размера — плотная, без размытия
    double dx = 0, dy = 0;          // сдвиг тени вправо и вниз, точки
    Position position = Position::Outside;
    bool second = false;            // обводка 2
    bool knockout = true;           // тень не просвечивает сквозь полупрозрачные буквы (как «Слой выбивает тень» в Photoshop)
};

struct Style {
    double fillOpacity = 1.0;       // «Заливка»: прозрачность самих букв, эффекты остаются
    // Эффекты. Те, что вокруг букв (обводка 2, тень, свечение), рисуются в порядке списка: что выше в списке — поверх.
    QList<Effect> effects;
    bool isEmpty() const;
};

// Кусок готовой картинки: слой и то, как он кладётся на страницу
struct Piece {
    QImage image;                   // RGBA 8 бит без умножения на прозрачность
    QPoint pos;
    Blend::Mode blend = Blend::Mode::Normal;
    double opacity = 1.0;
    QString what;                   // что это: "fill" — сами буквы, иначе имя эффекта
};

// Разложить слой с эффектами на куски, снизу вверх. image — картинка слоя (RGBA 8 бит без умножения), pos — её место.
QList<Piece> render(const QImage &image, QPoint pos, const Style &style);

// Слой с эффектами → группа обычных слоёв, которую складывает общий сборщик страницы (и показывает видеокарта).
// Прозрачность слоя действует на всё вместе, наложение слоя — на сами буквы, у эффектов наложение своё.
Layer expand(const Layer &layer, const Style &style);

// Расстояние от каждой точки до края формы, со знаком: внутри — меньше нуля, снаружи — больше. Точность — около трети точки.
// alpha — непрозрачность 0…1, w × h. Нужна для проверок.
std::vector<float> signedDistance(const std::vector<float> &alpha, int w, int h);

}
