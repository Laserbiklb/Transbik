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

// Переход цвета. Растягивается по рамке слоя (по его видимой части), как «Выровнять по слою» в Photoshop.
struct Gradient {
    enum class Kind { Linear, Radial, Reflected, Diamond, Angle }; // линейный, радиальный, зеркальный, ромб, угловой
    struct Stop { double pos = 0; QColor color; };                 // место точки 0…1 и её цвет (с прозрачностью)
    Kind kind = Kind::Linear;
    QList<Stop> stops;          // по возрастанию места; пусто — от чёрного к белому
    double angle = 90;          // градусы против часовой стрелки: 0 — слева направо, 90 — снизу вверх
    double scale = 1.0;         // 1 — ровно по рамке слоя, меньше — переход короче
    bool reverse = false;       // «обратный»
    // цвет в месте t (0…1)
    QColor at(double t) const;
};

struct Effect {
    enum class Type {
        Wear,            // потёртость: «старая краска» — в буквах дырки (пятна, зерно или царапины)
        Bevel,           // тиснение: буквы выпуклые — свет и тень на самих буквах
        Satin,           // глянец: мягкие блики и тени внутри букв
        InnerGlow,       // свечение внутри: светлый край внутри букв (или от середины — fromCenter)
        InnerShadow,     // внутренняя тень: тень от края букв внутрь
        PatternOverlay,  // наложение узора: плитка поверх букв
        GradientOverlay, // наложение градиента: переход цвета на буквах
        ColorOverlay, // наложение цвета: красит сами буквы
        Stroke,       // обводка; second — вторая обводка, вокруг первой
        DropShadow,   // тень
        OuterGlow,    // свечение снаружи
        Volume,       // объём: буквы выдавлены в сторону от света, видны их бока
    };
    enum class WearKind { Spots, Grain, Scratches }; // пятна, зерно, царапины
    enum class Position { Outside, Inside, Center }; // обводка: снаружи, внутри, по центру края

    Type type = Type::Stroke;
    bool on = true;                 // выключенный эффект остаётся в списке со своими настройками
    QColor color = Qt::black;
    double opacity = 1.0;           // 0…1
    Blend::Mode blend = Blend::Mode::Normal;
    double size = 0;                // обводка — толщина; тень и свечение — размер (ширина мягкого края), точки
    double spread = 0;              // «размах» тени и свечения («стягивание» у внутренних), 0…1: какая доля размера — плотная, без размытия
    double dx = 0, dy = 0;          // сдвиг тени (и внутренней тени, и глянца) вправо и вниз, точки
    Position position = Position::Outside;
    bool second = false;            // обводка 2
    bool miter = false;             // обводка: острые углы (иначе скруглённые)
    bool knockout = true;           // тень не просвечивает сквозь полупрозрачные буквы (как «Слой выбивает тень» в Photoshop)
    Gradient gradient;              // наложение градиента; у обводки — если useGradient
    bool useGradient = false;       // обводка с переходом цвета вместо одного цвета
    QImage pattern;                 // наложение узора: плитка (любая картинка), повторяется во все стороны
    double patternScale = 1.0;      // масштаб плитки
    bool fromCenter = false;        // свечение внутри: от середины букв, а не от края
    bool invert = true;             // глянец: «инвертировать» (как по умолчанию в Photoshop)
    // Тиснение и объём: откуда светит свет. angle — градусы против часовой стрелки (120 — сверху слева, как в Photoshop),
    // altitude — высота света над листом, градусы (30 — как в Photoshop)
    double angle = 120, altitude = 30;
    double depth = 1.0;             // тиснение: глубина, 1 = 100% (насколько крутые грани); объём: на сколько точек выдавлены буквы
    double soften = 0;              // тиснение: смягчение граней, точки
    // тиснение: color, opacity, blend — свет; color2, opacity2, blend2 — тень
    QColor color2 = Qt::black;
    double opacity2 = 0.75;
    Blend::Mode blend2 = Blend::Mode::Multiply;
    // потёртость: вид, сила 0…1 и число, от которого зависит рисунок (номер фразы): то же число — тот же рисунок
    WearKind wearKind = WearKind::Spots;
    double strength = 0.5;
    quint32 seed = 1;
};

struct Style {
    // «Заливка»: прозрачность самих букв, эффекты остаются — и те, что на самих буквах (цвет, градиент, узор, глянец,
    // внутренние тень и свечение), и те, что вокруг
    double fillOpacity = 1.0;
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
