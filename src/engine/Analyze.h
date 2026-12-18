#pragma once
#include "CvLike.h"
#include <QList>
#include <QString>
#include <QStringList>
#include <array>
#include <optional>

// Разбор оригинального текста фразы: маска букв, строки, наклон, размер, выравнивание, цвета, обводка, переход цвета.
// Перенос analyze.py старого Transbik — те же шаги, числа и порядок (numpy и OpenCV — через CvLike).
// orig и clean — один и тот же кусок страницы до и после чистки.
namespace Analyze {
using CvLike::Gray;
using CvLike::Rgb;
using CvLike::Rng;

Rgb crop(const Rgb &img, int x0, int y0, int x1, int y1);
using Color = std::array<float, 3>;

// Цвет фона по краю блока и доля края, совпадающая с ним (1 — ровный фон)
Color bgInfo(const Rgb &crop, double *uniform);
// Маска букв по самой картинке (до чистки)
Gray roughTextMask(const Rgb &crop);
struct Line { int y0, y1, x0, x1; };
QList<Line> splitLines(const Gray &mask);
// Повернуть маску на angle градусов против часовой (с расширением холста)
Gray rotateMask(const Gray &mask, double angle);
double estimateAngle(const Gray &mask, double base = 0.0, int span = 40);
// Насколько точка оригинала выходит за диапазон цветов чистой картинки рядом (окно 7 × 7) — tolerant_diff:
// линии рисунка есть на обеих картинках (пусть сдвинутые на точку) — 0, буквы есть только в оригинале — много
std::vector<int> tolerantDiff(const Rgb &orig, const Rgb &clean);
// Буквы = то, что исчезло после чистки
Gray textMaskFromClean(const Rgb &orig, const Rgb &clean, int thr = 30);
Gray fillHoles(const Gray &mask);
double wordAngle(const Gray &mask, double fallback);

// Расположение текста (в координатах куска)
struct Geom {
    double angle = 0, cx = 0, cy = 0, w = 0, h = 0, cap = 0, spacing = 1.25;
    QString align = QStringLiteral("center");
    int nLines = 1;
    bool vertical = false, flatMarks = false;
    double wText = 0;
    double maxW = 0, maxH = 0;     // сколько места вокруг можно занять (текст поверх рисунка); 0 — не задано
};
std::optional<Geom> geometry(const Gray &mask, const QString &orient = QStringLiteral("h"), int nChars = 0);

QString hex(const Color &c);
struct Letters { Gray mask; QString fill, stroke; double strokeW = 0; };
// Стёртое место — буквы вместе с толстой обводкой: делим по цвету на буквы и обводку
std::optional<Letters> letters(const Rgb &orig, const Rgb &clean, const Gray &mask, Rng &rng);
// Маска — обводка вокруг светлых букв (а не сами буквы с дырками)?
bool outlined(const Gray &raw, const Gray &filled);

struct Style { QString fill = QStringLiteral("#000000"), stroke; double strokeW = 0; };
Style style(const Rgb &orig, const Rgb &clean, const Gray &mask, bool dropSame, Rng &rng);
// Мелкие светлые буквы с тонким тёмным контуром
std::optional<Style> thinOutline(const Rgb &orig, const Rgb &clean, const Gray &raw, const Gray &filled);

// Переход цвета в буквах: направление (v — сверху вниз, h — слева направо) и три цвета
struct Gradient { QString dir; QStringList stops; std::optional<bool> ringVaries; };
std::optional<Gradient> gradient(const Rgb &orig, const Gray &mask, double angle = 0.0, double strokeW = 0.0);
// Толщина штриха к высоте буквы (жирная ли реплика)
std::optional<double> strokeRatio(const Rgb &orig, const Rgb &clean);

// numpy: процентиль (linear, как np.percentile: у float32 — в float32) и медиана
double percentile(std::vector<double> v, double q);
float percentileF(std::vector<float> v, double q);
float medianF(std::vector<float> v);
double medianD(std::vector<double> v);
// Python round(x, n) (половины — к чётному)
double pyRound(double x, int digits = 0);

}
