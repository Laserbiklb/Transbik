#pragma once
#include "Blend.h"
#include <QList>
#include <QPointF>
#include <array>

// Корректирующие слои: меняют цвет всего, что лежит ниже (или одного слоя — с обтравкой). Образец — Photoshop.
namespace Adjust {

struct Params {
    enum class Type { Levels, Curves, HueSaturation, ColorBalance, BlackWhite, Invert, BrightnessContrast };
    Type type = Type::Invert;

    // Уровни. [0] — общий канал (RGB), [1], [2], [3] — красный, зелёный, синий. Сначала каналы по отдельности, потом общий.
    struct LevelsChannel {
        int inBlack = 0, inWhite = 255;   // входные: чёрная и белая точки, 0…255
        double gamma = 1.0;               // середина, 0,01…9,99
        int outBlack = 0, outWhite = 255; // выходные
    };
    std::array<LevelsChannel, 4> levels;

    // Кривые. Те же четыре канала; точки (вход, выход) 0…255. Пусто — прямая.
    std::array<QList<QPointF>, 4> curves;

    // Цветовой тон / насыщенность (все цвета сразу)
    double hue = 0;        // −180…180 градусов; при «тонировании» — 0…360
    double saturation = 0; // −100…100; при «тонировании» — 0…100
    double lightness = 0;  // −100…100
    bool colorize = false; // «тонирование»: вся картинка одного тона

    // Цветовой баланс: тени, средние тона, света × (голубой—красный, пурпурный—зелёный, жёлтый—синий), −100…100
    std::array<std::array<double, 3>, 3> balance{};
    bool preserveLuminosity = true;

    // Чёрно-белое: насколько светлым становится каждый цвет, проценты (как по умолчанию в Photoshop)
    double bwReds = 40, bwYellows = 60, bwGreens = 40, bwCyans = 60, bwBlues = 20, bwMagentas = 80;

    // Яркость / контраст
    double brightness = 0; // −150…150
    double contrast = 0;   // −50…100
};

// Готовый к работе расчёт: таблицы строятся один раз
class Applier {
public:
    explicit Applier(const Params &params);
    Blend::Rgb apply(Blend::Rgb c) const;

private:
    Params m_p;
    std::array<std::array<float, 256>, 3> m_lut{}; // у «табличных» коррекций: каждому каналу своя таблица (уже с общим каналом)
    bool m_table = false;
};

// Кривая по точкам: таблица на 256 входов, значения 0…255 (гладкая линия через точки, как в Photoshop)
std::array<float, 256> curveTable(QList<QPointF> points);

}
