#pragma once
#include <QString>
#include <algorithm>
#include <cmath>

// Режимы наложения — все, что есть в Photoshop, и та же математика.
// Цвета — числа от 0 до 1 без умножения на прозрачность. cb — то, что снизу, cs — то, что кладётся сверху.
namespace Blend {

enum class Mode {
    Normal, Dissolve,
    Darken, Multiply, ColorBurn, LinearBurn, DarkerColor,
    Lighten, Screen, ColorDodge, LinearDodge, LighterColor,
    Overlay, SoftLight, HardLight, VividLight, LinearLight, PinLight, HardMix,
    Difference, Exclusion, Subtract, Divide,
    Hue, Saturation, Color, Luminosity,
    Count
};

struct Rgb { float r = 0, g = 0, b = 0; };

QString name(Mode m);          // по-русски, как в списке наложений
QString key(Mode m);           // короткое имя для файла проекта
QByteArray psdKey(Mode m);     // четыре буквы режима в PSD
Mode fromKey(const QString &key, Mode fallback = Mode::Normal);
int groupOf(Mode m);           // номер группы в списке (между группами — разделитель)

inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline float lum(Rgb c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }
inline float sat(Rgb c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}); }

inline Rgb clipColor(Rgb c) {
    const float l = lum(c), n = std::min({c.r, c.g, c.b}), x = std::max({c.r, c.g, c.b});
    if (n < 0) {
        const float k = l / (l - n);
        c = {l + (c.r - l) * k, l + (c.g - l) * k, l + (c.b - l) * k};
    }
    if (x > 1) {
        const float k = (1 - l) / (x - l);
        c = {l + (c.r - l) * k, l + (c.g - l) * k, l + (c.b - l) * k};
    }
    return c;
}
inline Rgb setLum(Rgb c, float l) {
    const float d = l - lum(c);
    return clipColor({c.r + d, c.g + d, c.b + d});
}
inline Rgb setSat(Rgb c, float s) {
    float *v[3] = {&c.r, &c.g, &c.b};
    std::sort(v, v + 3, [](const float *a, const float *b) { return *a < *b; });
    if (*v[2] > *v[0]) {
        *v[1] = (*v[1] - *v[0]) * s / (*v[2] - *v[0]);
        *v[2] = s;
    } else {
        *v[1] = *v[2] = 0;
    }
    *v[0] = 0;
    return c;
}

// Один канал
inline float channel(Mode m, float cb, float cs) {
    auto dodge = [](float b, float s) { return b <= 0 ? 0.f : s >= 1 ? 1.f : std::min(1.f, b / (1 - s)); };
    auto burn = [](float b, float s) { return b >= 1 ? 1.f : s <= 0 ? 0.f : 1 - std::min(1.f, (1 - b) / s); };
    auto hard = [](float b, float s) { return s <= 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s); };
    switch (m) {
    case Mode::Darken: return std::min(cb, cs);
    case Mode::Multiply: return cb * cs;
    case Mode::ColorBurn: return burn(cb, cs);
    case Mode::LinearBurn: return std::max(0.f, cb + cs - 1);
    case Mode::Lighten: return std::max(cb, cs);
    case Mode::Screen: return cb + cs - cb * cs;
    case Mode::ColorDodge: return dodge(cb, cs);
    case Mode::LinearDodge: return std::min(1.f, cb + cs);
    case Mode::Overlay: return hard(cs, cb);
    case Mode::HardLight: return hard(cb, cs);
    case Mode::SoftLight: {
        if (cs <= 0.5f)
            return cb - (1 - 2 * cs) * cb * (1 - cb);
        const float d = cb <= 0.25f ? ((16 * cb - 12) * cb + 4) * cb : std::sqrt(cb);
        return cb + (2 * cs - 1) * (d - cb);
    }
    case Mode::VividLight: return cs <= 0.5f ? burn(cb, 2 * cs) : dodge(cb, 2 * cs - 1);
    case Mode::LinearLight: return clamp01(cb + 2 * cs - 1);
    case Mode::PinLight: return cs <= 0.5f ? std::min(cb, 2 * cs) : std::max(cb, 2 * cs - 1);
    case Mode::HardMix: return cb + cs >= 1 ? 1.f : 0.f;
    case Mode::Difference: return std::fabs(cb - cs);
    case Mode::Exclusion: return cb + cs - 2 * cb * cs;
    case Mode::Subtract: return std::max(0.f, cb - cs);
    case Mode::Divide: return cs <= 0 ? 1.f : std::min(1.f, cb / cs);
    default: return cs; // Normal, Dissolve
    }
}

// Цвет целиком: что получится, если cs наложить на cb этим режимом (оба непрозрачны)
inline Rgb color(Mode m, Rgb cb, Rgb cs) {
    switch (m) {
    case Mode::Hue: return setLum(setSat(cs, sat(cb)), lum(cb));
    case Mode::Saturation: return setLum(setSat(cb, sat(cs)), lum(cb));
    case Mode::Color: return setLum(cs, lum(cb));
    case Mode::Luminosity: return setLum(cb, lum(cs));
    case Mode::DarkerColor: return lum(cs) < lum(cb) ? cs : cb;
    case Mode::LighterColor: return lum(cs) > lum(cb) ? cs : cb;
    default: return {channel(m, cb.r, cs.r), channel(m, cb.g, cs.g), channel(m, cb.b, cs.b)};
    }
}

}
