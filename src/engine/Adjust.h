#pragma once
#include "Blend.h"
#include <QByteArray>
#include <QList>
#include <QPointF>
#include <array>

// Корректирующие слои: меняют цвет всего, что лежит ниже (или одного слоя — с обтравкой). Образец — Photoshop.
// Формулы сверены с Photoshop 2020 на 136 образцах (tests/golden/photoshop_adjust, сценарии tools/photoshop_adj_check*.jsx):
// большинство совпадает до 1 из 255; насыщенность — до 2; тон вместе с насыщенностью и светлотой — до 3–4
// (Photoshop считает тон в целых числах, это не повторить точно).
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
    // «Табличная» коррекция (уровни, кривые, инверсия, яркость / контраст, цветовой баланс): выход каждого канала
    // зависит только от его входа. table()[канал][вход 0…255] — выход 0…1. Нужна видеокарте.
    bool isTable() const { return m_table; }
    const std::array<std::array<float, 256>, 3> &table() const { return m_lut; }

private:
    Params m_p;
    std::array<std::array<float, 256>, 3> m_lut{}; // у «табличных» коррекций: каждому каналу своя таблица (уже с общим каналом)
    bool m_table = false;
};

// Отпечаток настроек: одинаковые настройки — одинаковый отпечаток
QByteArray fingerprint(const Params &p);

// Кривая по точкам: таблица на 256 входов, значения 0…255 (гладкая линия через точки, как в Photoshop)
std::array<float, 256> curveTable(QList<QPointF> points);

}
