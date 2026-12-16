#include "Adjust.h"
#include <QDataStream>
#include <QIODevice>
#include <algorithm>
#include <cmath>
#include <iterator>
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

// «Середина» уровней, как её считает Photoshop (снято с Photoshop 2020): степенная кривая x^(1/g), но при g > 1
// возле чёрного она заменена дугой параболы — та выходит из нуля с наклоном около 2^g и плавно, без излома, переходит
// в степенную кривую. Так тёмные точки не «взлетают» в сотни раз. x и результат — 0…1.
double psGamma(double x, double g) {
    x = std::clamp(x, 0.0, 1.0);
    const double p = 1.0 / g;
    if (g <= 1.0 || x <= 0.0)
        return std::pow(x, p);
    const double slope = 1.01 * std::pow(2.0, g); // наклон в нуле; множитель 1,01 подобран по образцам
    const double join = std::pow((2.0 - p) / slope, 1.0 / (1.0 - p)); // где дуга касается степенной кривой
    if (x >= join)
        return std::pow(x, p);
    return slope * x + (p - 1.0) * std::pow(join, p - 2.0) * x * x;
}

// уровни одного канала: вход [inB, inW] растягивается на 0…1, середина, выход [outB, outW]; всё в единицах 0…255
std::array<float, 256> levelsTable(double inB, double inW, double gamma, double outB, double outW) {
    std::array<float, 256> t{};
    inB = std::clamp(inB, 0.0, 253.0);
    inW = std::clamp(inW, inB + 2.0, 255.0);
    const double g = std::clamp(gamma, 0.01, 9.99);
    // Photoshop считает уровни в целых числах 0…255: растянутый вход округляется, середина берётся из таблицы
    // на 256 значений (тоже целых), потом выход. Повторяем это — на образцах совпадает точка в точку.
    for (int v = 0; v < 256; ++v) {
        const double stretched = std::floor(std::clamp((v - inB) / (inW - inB), 0.0, 1.0) * 255.0 + 0.5);
        const double mid = g == 1.0 ? stretched : std::floor(psGamma(stretched / 255.0, g) * 255.0 + 0.5);
        t[size_t(v)] = float(outB + mid / 255.0 * (outW - outB));
    }
    return t;
}
std::array<float, 256> levelsTable(const Params::LevelsChannel &l) {
    return levelsTable(l.inBlack, l.inWhite, l.gamma, l.outBlack, l.outWhite);
}

// Яркость, как в Photoshop 2020 (снято с него на 30 значениях). Для 0 < b ≤ 100: прямая из нуля с наклоном
// 1,875^(b/100) до середины выхода (127,5), дальше плавное «плечо» до белого — кубическая линия, наклон которой
// у белого взят из таблицы замеров. Отрицательная яркость — зеркальная (обратная) кривая. За пределами ±100 —
// два прохода: 100 и остаток.
std::vector<double> brightnessUp(double b) { // 0 < b ≤ 100; значения на мелкой сетке 0…255 с шагом 1/16
    static const double at[] = {0, 5, 10, 15, 20, 25, 30, 40, 50, 60, 75, 90, 100};
    static const double endSlope[] = {1.0, 0.72, 0.56, 0.455, 0.38, 0.325, 0.285, 0.22, 0.18, 0.155, 0.12, 0.10, 0.10};
    size_t i = 0;
    while (i + 2 < std::size(at) && b > at[i + 1])
        ++i;
    // между замерами — плавно: обратная величина наклона меняется почти по прямой
    const double f = (b - at[i]) / (at[i + 1] - at[i]);
    const double s1 = 1.0 / (1.0 / endSlope[i] + (1.0 / endSlope[i + 1] - 1.0 / endSlope[i]) * f);
    const double k = std::pow(1.875, b / 100.0), yk = 127.5, xk = yk / k, U = 255.0 - xk, D = 255.0 - yk;
    const double c = (k + s1 - 2.0 * D / U) / (U * U), a = (3.0 * D / U - 2.0 * k - s1) / U;
    std::vector<double> out(255 * 16 + 1);
    for (size_t n = 0; n < out.size(); ++n) {
        const double x = double(n) / 16.0, u = x - xk;
        out[n] = x <= xk ? k * x : yk + k * u + a * u * u + c * u * u * u;
    }
    return out;
}
std::array<float, 256> brightnessTable(double b) {
    std::array<float, 256> t{};
    for (int v = 0; v < 256; ++v)
        t[size_t(v)] = float(v);
    if (b == 0)
        return t;
    const std::vector<double> up = brightnessUp(std::min(std::abs(b), 100.0));
    if (b > 0) {
        for (int v = 0; v < 256; ++v)
            t[size_t(v)] = float(std::clamp(up[size_t(v) * 16], 0.0, 255.0));
    } else {
        // обратная функция: для каждого выхода ищем вход (кривая строго растёт)
        size_t n = 0;
        for (int v = 0; v < 256; ++v) {
            while (n + 1 < up.size() && up[n + 1] < v)
                ++n;
            const double span = n + 1 < up.size() ? up[n + 1] - up[n] : 0.0;
            const double fr = span > 1e-12 ? std::clamp((v - up[n]) / span, 0.0, 1.0) : 0.0;
            t[size_t(v)] = float((double(n) + fr) / 16.0);
        }
    }
    if (std::abs(b) <= 100.0)
        return t;
    // остаток сверх 100: для плюса — после первого прохода, для минуса — до него
    const std::array<float, 256> rest = brightnessTable(b > 0 ? b - 100.0 : b + 100.0);
    std::array<float, 256> out{};
    for (int v = 0; v < 256; ++v)
        out[size_t(v)] = b > 0 ? look(rest, t[size_t(v)] / 255.0f) : look(t, rest[size_t(v)] / 255.0f);
    return out;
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
        // сначала яркость, потом контраст. Контраст — гладкая линия буквой S через четверти: на каждые 100 единиц
        // четверти расходятся на 25,4 уровня (снято с Photoshop 2020)
        const double b = std::clamp(m_p.brightness, -150.0, 150.0), c = std::clamp(m_p.contrast, -50.0, 100.0);
        const auto bright = brightnessTable(b);
        const double bend = 0.254 * c;
        const auto contrast = c == 0 ? identity() : curveTable({QPointF(0, 0), QPointF(64, 64 - bend), QPointF(191, 191 + bend), QPointF(255, 255)});
        for (size_t ch = 0; ch < 3; ++ch)
            m_lut[ch] = chain(bright, contrast);
        m_table = true;
        break;
    }
    case T::ColorBalance: {
        // В Photoshop цветовой баланс — это уровни по каждому каналу (снято с Photoshop 2020 на 40 образцах):
        // тени двигают чёрную точку, света — белую, средние тона — середину.
        std::array<double, 3> sh = m_p.balance[0], md = m_p.balance[1], hl = m_p.balance[2];
        for (auto *v : {&sh, &md, &hl})
            for (double &x : *v)
                x = std::clamp(x, -100.0, 100.0);
        for (size_t ch = 0; ch < 3; ++ch) {
            double black, white, gamma;
            if (m_p.preserveLuminosity) {
                // «Сохранять свечение»: считается не сам сдвиг канала, а его разница с остальными каналами
                black = *std::max_element(sh.begin(), sh.end()) - sh[ch];
                white = 255.0 - (hl[ch] - *std::min_element(hl.begin(), hl.end()));
                const double mid = (*std::max_element(md.begin(), md.end()) + *std::min_element(md.begin(), md.end())) / 2.0;
                gamma = std::pow(2.0, (md[ch] - mid) / 100.0);
            } else {
                black = std::max(0.0, -sh[ch]);
                white = 255.0 - std::max(0.0, hl[ch]);
                gamma = std::pow(2.0, sh[ch] / 200.0 + md[ch] / 100.0 + hl[ch] / 200.0);
            }
            const auto t = levelsTable(black, white, gamma, 0, 255);
            for (int v = 0; v < 256; ++v)
                m_lut[ch][size_t(v)] = t[size_t(v)] / 255.0f;
        }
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
        // Порядок как в Photoshop (сверено с Photoshop 2020): сначала светлота, потом тон, потом насыщенность
        const float light = float(std::clamp(m_p.lightness, -100.0, 100.0) / 100.0);
        if (light > 0)
            c = {c.r + (1 - c.r) * light, c.g + (1 - c.g) * light, c.b + (1 - c.b) * light};
        else if (light < 0)
            c = {c.r * (1 + light), c.g * (1 + light), c.b * (1 + light)};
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
        return {clamp01(c.r), clamp01(c.g), clamp01(c.b)};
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

QByteArray fingerprint(const Params &p) {
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s << qint32(p.type);
    for (const auto &l : p.levels)
        s << l.inBlack << l.inWhite << l.gamma << l.outBlack << l.outWhite;
    for (const auto &c : p.curves) {
        s << qint32(c.size());
        for (const QPointF &pt : c)
            s << pt.x() << pt.y();
    }
    s << p.hue << p.saturation << p.lightness << p.colorize << p.preserveLuminosity;
    for (const auto &range : p.balance)
        for (double v : range)
            s << v;
    s << p.bwReds << p.bwYellows << p.bwGreens << p.bwCyans << p.bwBlues << p.bwMagentas << p.brightness << p.contrast;
    return out;
}

}
