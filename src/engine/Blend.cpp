#include "Blend.h"
#include <QByteArray>

namespace Blend {
namespace {
struct Info { Mode mode; const char *key; const char *psd; const char *name; int group; };
const Info kInfo[] = {
    {Mode::Normal, "normal", "norm", "Обычный", 0},
    {Mode::Dissolve, "dissolve", "diss", "Растворение", 0},
    {Mode::Darken, "darken", "dark", "Затемнение", 1},
    {Mode::Multiply, "multiply", "mul ", "Умножение", 1},
    {Mode::ColorBurn, "color-burn", "idiv", "Затемнение основы", 1},
    {Mode::LinearBurn, "linear-burn", "lbrn", "Линейный затемнитель", 1},
    {Mode::DarkerColor, "darker-color", "dkCl", "Темнее", 1},
    {Mode::Lighten, "lighten", "lite", "Замена светлым", 2},
    {Mode::Screen, "screen", "scrn", "Экран", 2},
    {Mode::ColorDodge, "color-dodge", "div ", "Осветление основы", 2},
    {Mode::LinearDodge, "linear-dodge", "lddg", "Линейный осветлитель (добавить)", 2},
    {Mode::LighterColor, "lighter-color", "lgCl", "Светлее", 2},
    {Mode::Overlay, "overlay", "over", "Перекрытие", 3},
    {Mode::SoftLight, "soft-light", "sLit", "Мягкий свет", 3},
    {Mode::HardLight, "hard-light", "hLit", "Жёсткий свет", 3},
    {Mode::VividLight, "vivid-light", "vLit", "Яркий свет", 3},
    {Mode::LinearLight, "linear-light", "lLit", "Линейный свет", 3},
    {Mode::PinLight, "pin-light", "pLit", "Точечный свет", 3},
    {Mode::HardMix, "hard-mix", "hMix", "Жёсткое смешение", 3},
    {Mode::Difference, "difference", "diff", "Разница", 4},
    {Mode::Exclusion, "exclusion", "smud", "Исключение", 4},
    {Mode::Subtract, "subtract", "fsub", "Вычитание", 4},
    {Mode::Divide, "divide", "fdiv", "Разделить", 4},
    {Mode::Hue, "hue", "hue ", "Цветовой тон", 5},
    {Mode::Saturation, "saturation", "sat ", "Насыщенность", 5},
    {Mode::Color, "color", "colr", "Цветность", 5},
    {Mode::Luminosity, "luminosity", "lum ", "Яркость", 5},
};
const Info &info(Mode m) {
    for (const Info &i : kInfo)
        if (i.mode == m)
            return i;
    return kInfo[0];
}
}

QString name(Mode m) { return QString::fromUtf8(info(m).name); }
QString key(Mode m) { return QString::fromLatin1(info(m).key); }
QByteArray psdKey(Mode m) { return QByteArray(info(m).psd, 4); }
int groupOf(Mode m) { return info(m).group; }
Mode fromKey(const QString &key, Mode fallback) {
    for (const Info &i : kInfo)
        if (key == QLatin1String(i.key))
            return i.mode;
    return fallback;
}

}
