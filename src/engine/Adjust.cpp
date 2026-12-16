#include "Adjust.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace Adjust {
namespace {
using Blend::Rgb;

inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// значение из таблицы для дробного входа 0…1 — плавно между соседними клетками
inline float look(const std::array<float, 256> &t, float v) {
    const float x = clamp01(v) * 255.0f;
    const int i = std::min(254, int(x));
    const float f = x - float(i);
    return t[size_t(i)] + (t[size_t(i) + 1] - t[size_t(i)]) * f;
}

std::array<float, 256> levelsTable(const Params::LevelsChannel &l) {
    std::array<float, 256> t{};
    const double inB = std::clamp(l.inBlack, 0, 253), inW = std::clamp(l.inWhite, int(inB) + 2, 255);
    const double g = std::clamp(l.gamma, 0.01, 9.99);
    for (int v = 0; v < 256; ++v) {
        double x = std::clamp((v - inB) / (inW - inB), 0.0, 1.0);
        x = std::pow(x, 1.0 / g);
        t[size_t(v)] = float(l.outBlack + x * (l.outWhite - l.outBlack));
    }
    return t;
}

// цвет ↔ тон (0…1), насыщенность, светлота (как в Photoshop: светлота — среднее самого яркого и самого тёмного канала)
void toHsl(Rgb c, float &h, float &s, float &l) {
    const float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b}), d = mx - mn;
    l = (mx + mn) / 2;
    if (d <= 0) {
        h = s = 0;
        return;
    }
    s = l < 0.5f ? d / (mx + mn) : d / (2 - mx - mn);
    if (mx == c.r)
        h = (c.g - c.b) / d + (c.g < c.b ? 6 : 0);
    else if (mx == c.g)
        h = (c.b - c.r) / d + 2;
    else
        h = (c.r - c.g) / d + 4;
    h /= 6;
}
float hueToChannel(float p, float q, float t) {
    if (t < 0)
        t += 1;
    if (t > 1)
        t -= 1;
    if (t < 1.0f / 6)
        return p + (q - p) * 6 * t;
    if (t < 0.5f)
        return q;
    if (t < 2.0f / 3)
        return p + (q - p) * (2.0f / 3 - t) * 6;
    return p;
}
Rgb fromHsl(float h, float s, float l) {
    if (s <= 0)
        return {l, l, l};
    const float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    return {hueToChannel(p, q, h + 1.0f / 3), hueToChannel(p, q, h), hueToChannel(p, q, h - 1.0f / 3)};
}
}

std::array<float, 256> curveTable(QList<QPointF> pts) {
    std::array<float, 256> t{};
    std::sort(pts.begin(), pts.end(), [](const QPointF &a, const QPointF &b) { return a.x() < b.x(); });
    // две точки с одним входом — оставляем первую
    for (int i = 1; i < pts.size();)
        if (pts[i].x() - pts[i - 1].x() < 1e-9)
            pts.removeAt(i);
        else
            ++i;
    if (pts.isEmpty()) {
        for (int v = 0; v < 256; ++v)
            t[size_t(v)] = float(v);
        return t;
    }
    const int n = int(pts.size());
    if (n == 1) {
        t.fill(float(std::clamp(pts[0].y(), 0.0, 255.0)));
        return t;
    }
    // гладкая линия через точки: кубический сплайн, на концах без изгиба
    const size_t count = static_cast<size_t>(n);
    std::vector<double> x(count, 0.0), y(count, 0.0), y2(count, 0.0), u(count, 0.0);
    for (int i = 0; i < n; ++i) {
        x[size_t(i)] = pts[i].x();
        y[size_t(i)] = pts[i].y();
    }
    for (size_t i = 1; i + 1 < size_t(n); ++i) {
        const double sig = (x[i] - x[i - 1]) / (x[i + 1] - x[i - 1]), p = sig * y2[i - 1] + 2.0;
        y2[i] = (sig - 1.0) / p;
        u[i] = (y[i + 1] - y[i]) / (x[i + 1] - x[i]) - (y[i] - y[i - 1]) / (x[i] - x[i - 1]);
        u[i] = (6.0 * u[i] / (x[i + 1] - x[i - 1]) - sig * u[i - 1]) / p;
    }
    for (size_t k = size_t(n) - 1; k-- > 0;)
        y2[k] = y2[k] * y2[k + 1] + u[k];
    size_t seg = 0;
    for (int v = 0; v < 256; ++v) {
        double out;
        if (v <= x.front())
            out = y.front(); // до первой точки и после последней — ровно
        else if (v >= x.back())
            out = y.back();
        else {
            while (seg + 2 < size_t(n) && v > x[seg + 1])
                ++seg;
            const double h = x[seg + 1] - x[seg], a = (x[seg + 1] - v) / h, b = (v - x[seg]) / h;
            out = a * y[seg] + b * y[seg + 1] + ((a * a * a - a) * y2[seg] + (b * b * b - b) * y2[seg + 1]) * h * h / 6.0;
        }
        t[size_t(v)] = float(std::clamp(out, 0.0, 255.0));
    }
    return t;
}

Applier::Applier(const Params &params) : m_p(params) {
    using T = Params::Type;
    auto identity = [] {
        std::array<float, 256> t{};
        for (int v = 0; v < 256; ++v)
            t[size_t(v)] = float(v);
        return t;
    };
    // канал, потом общий: таблица общего читается по результату таблицы канала
    auto chain = [&](const std::array<float, 256> &channel, const std::array<float, 256> &master) {
        std::array<float, 256> out{};
        for (int v = 0; v < 256; ++v)
            out[size_t(v)] = look(master, channel[size_t(v)] / 255.0f) / 255.0f;
        return out;
    };
    switch (m_p.type) {
    case T::Levels: {
        const auto master = levelsTable(m_p.levels[0]);
        for (size_t c = 0; c < 3; ++c)
            m_lut[c] = chain(levelsTable(m_p.levels[c + 1]), master);
        m_table = true;
        break;
    }
    case T::Curves: {
        const auto master = curveTable(m_p.curves[0]);
        for (size_t c = 0; c < 3; ++c)
            m_lut[c] = chain(curveTable(m_p.curves[c + 1]), master);
        m_table = true;
        break;
    }
    case T::Invert: {
        for (size_t c = 0; c < 3; ++c)
            for (int v = 0; v < 256; ++v)
                m_lut[c][size_t(v)] = float(255 - v) / 255.0f;
        m_table = true;
        break;
    }
    case T::BrightnessContrast: {
        // яркость двигает середину кривой, контраст изгибает её буквой S (края остаются на месте)
        const double b = std::clamp(m_p.brightness, -150.0, 150.0), c = std::clamp(m_p.contrast, -50.0, 100.0);
        const double shift = 50.0 * b / 150.0;
        const auto bright = b == 0 ? identity() : curveTable({QPointF(0, 0), QPointF(127.5 - shift, 127.5 + shift), QPointF(255, 255)});
        const double bend = 30.0 * c / 100.0;
        const auto contrast = c == 0 ? identity() : curveTable({QPointF(0, 0), QPointF(63.75, 63.75 - bend), QPointF(191.25, 191.25 + bend), QPointF(255, 255)});
        for (size_t ch = 0; ch < 3; ++ch)
            m_lut[ch] = chain(bright, contrast);
        m_table = true;
        break;
    }
    default:
        break;
    }
}

Rgb Applier::apply(Rgb c) const {
    using T = Params::Type;
    if (m_table)
        return {look(m_lut[0], c.r), look(m_lut[1], c.g), look(m_lut[2], c.b)};
    c = {clamp01(c.r), clamp01(c.g), clamp01(c.b)};
    switch (m_p.type) {
    case T::HueSaturation: {
        const float light = float(std::clamp(m_p.lightness, -100.0, 100.0) / 100.0);
        if (m_p.colorize) {
            float h, s, l;
            toHsl(c, h, s, l);
            c = fromHsl(float(std::fmod(std::fmod(m_p.hue, 360.0) + 360.0, 360.0) / 360.0), float(std::clamp(m_p.saturation, 0.0, 100.0) / 100.0), l);
        } else {
            if (m_p.hue != 0) {
                float h, s, l;
                toHsl(c, h, s, l);
                h += float(m_p.hue / 360.0);
                h -= std::floor(h);
                c = fromHsl(h, s, l);
            }
            const float sat = float(std::clamp(m_p.saturation, -100.0, 100.0) / 100.0);
            if (sat != 0) {
                const float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b}), d = mx - mn;
                if (d > 0) {
                    const float sum = mx + mn, l = sum / 2, s = l < 0.5f ? d / sum : d / (2 - sum);
                    float k;
                    if (sat >= 0) {
                        const float a = sat + s >= 1 ? s : 1 - sat; // насыщенность не уходит за предел цвета
                        k = 1 / a - 1;
                    } else {
                        k = sat;
                    }
                    c = {c.r + (c.r - l) * k, c.g + (c.g - l) * k, c.b + (c.b - l) * k};
                }
            }
        }
        if (light > 0)
            c = {c.r + (1 - c.r) * light, c.g + (1 - c.g) * light, c.b + (1 - c.b) * light};
        else if (light < 0)
            c = {c.r * (1 + light), c.g * (1 + light), c.b * (1 + light)};
        return {clamp01(c.r), clamp01(c.g), clamp01(c.b)};
    }
    case T::ColorBalance: {
        // сколько в точке «теней», «средних тонов» и «светов» — по её светлоте, с плавными переходами
        float h0, s0, l0;
        toHsl(c, h0, s0, l0);
        const float a = 0.25f, bnd = 0.333f, scale = 0.7f;
        const float shadows = clamp01((l0 - bnd) / -a + 0.5f) * scale;
        const float mids = clamp01((l0 - bnd) / a + 0.5f) * clamp01((l0 + bnd - 1) / -a + 0.5f) * scale;
        const float highs = clamp01((l0 + bnd - 1) / a + 0.5f) * scale;
        float v[3] = {c.r, c.g, c.b};
        for (size_t ch = 0; ch < 3; ++ch) {
            v[ch] += float(m_p.balance[0][ch] / 100.0) * shadows + float(m_p.balance[1][ch] / 100.0) * mids + float(m_p.balance[2][ch] / 100.0) * highs;
            v[ch] = clamp01(v[ch]);
        }
        Rgb out{v[0], v[1], v[2]};
        if (m_p.preserveLuminosity) {
            float h, s, l;
            toHsl(out, h, s, l);
            out = fromHsl(h, s, l0);
        }
        return {clamp01(out.r), clamp01(out.g), clamp01(out.b)};
    }
    case T::BlackWhite: {
        // серое = самый тёмный канал + доля «чистого» цвета (красный, зелёный, синий) + доля «двойного» (жёлтый, голубой, пурпурный)
        const float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b}), md = c.r + c.g + c.b - mx - mn;
        float primary, secondary;
        if (mx == c.r) {
            primary = float(m_p.bwReds);
            secondary = c.g >= c.b ? float(m_p.bwYellows) : float(m_p.bwMagentas);
        } else if (mx == c.g) {
            primary = float(m_p.bwGreens);
            secondary = c.r >= c.b ? float(m_p.bwYellows) : float(m_p.bwCyans);
        } else {
            primary = float(m_p.bwBlues);
            secondary = c.r >= c.g ? float(m_p.bwMagentas) : float(m_p.bwCyans);
        }
        const float g = clamp01(mn + (mx - md) * primary / 100.0f + (md - mn) * secondary / 100.0f);
        return {g, g, g};
    }
    default:
        return c;
    }
}

}
