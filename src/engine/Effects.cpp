#include "Effects.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace Effects {

bool Style::isEmpty() const {
    if (fillOpacity < 1.0)
        return false;
    for (const Effect &e : effects)
        if (e.on)
            return false;
    return true;
}

namespace {
const int kSub = 3; // форма считается на сетке втрое мельче точек: край обводки выходит гладким

// Квадрат расстояния до ближайшей точки множества (способ Фельценсвальба — Хуттенлохера): по столбцам, потом по строкам
// site — для каждой точки номер ближайшей точки множества (чтобы уточнить расстояние по ней)
std::vector<float> distanceToSet(const std::vector<quint8> &set, int w, int h, std::vector<int> &site) {
    const float INF = 1e20f;
    std::vector<float> d(size_t(w) * h);
    const int n = std::max(w, h);
    const size_t nn = static_cast<size_t>(n);
    std::vector<float> f(nn, 0.0f), z(nn + 1, 0.0f), out(nn, 0.0f);
    std::vector<int> v(nn, 0), from(nn, 0);
    std::vector<int> colSite(size_t(w) * h, -1); // ближайшая по столбцу: её строка
    site.assign(size_t(w) * h, -1);
    auto pass = [&](int len) {
        int k = 0;
        v[0] = 0;
        z[0] = -INF;
        z[1] = INF;
        for (int q = 1; q < len; ++q) {
            float s;
            while (true) {
                const int p = v[size_t(k)];
                s = ((f[size_t(q)] + float(q) * q) - (f[size_t(p)] + float(p) * p)) / (2.0f * q - 2.0f * p);
                if (s <= z[size_t(k)] && k > 0)
                    --k;
                else
                    break;
            }
            ++k;
            v[size_t(k)] = q;
            z[size_t(k)] = s;
            z[size_t(k) + 1] = INF;
        }
        k = 0;
        for (int q = 0; q < len; ++q) {
            while (z[size_t(k) + 1] < float(q))
                ++k;
            const int p = v[size_t(k)];
            out[size_t(q)] = float(q - p) * (q - p) + f[size_t(p)];
            from[size_t(q)] = p;
        }
    };
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y)
            f[size_t(y)] = set[size_t(y) * w + x] ? 0.0f : INF;
        pass(h);
        for (int y = 0; y < h; ++y) {
            d[size_t(y) * w + x] = out[size_t(y)];
            colSite[size_t(y) * w + x] = out[size_t(y)] < INF / 2 ? from[size_t(y)] : -1;
        }
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            f[size_t(x)] = d[size_t(y) * w + x];
        pass(w);
        for (int x = 0; x < w; ++x) {
            d[size_t(y) * w + x] = std::sqrt(out[size_t(x)]);
            const int sx = from[size_t(x)], sy = colSite[size_t(y) * w + sx];
            site[size_t(y) * w + x] = sy < 0 ? -1 : sy * w + sx;
        }
    }
    return d;
}

// Расстояние до края формы на мелкой сетке (kSub × kSub на точку), в точках. Внутри — меньше нуля.
struct Field {
    int w = 0, h = 0;            // размер в точках
    std::vector<float> sd;       // на мелкой сетке: (w·kSub) × (h·kSub)
};

Field fieldOf(const std::vector<float> &a, int w, int h) {
    Field f;
    f.w = w;
    f.h = h;
    const int W = w * kSub, H = h * kSub;
    std::vector<quint8> in(size_t(W) * H), outSet(size_t(W) * H);
    std::vector<float> val(size_t(W) * H);
    // непрозрачность между точками — плавно (по четырём соседним), форма — там, где она больше половины
    auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : a[size_t(y) * w + x]; };
    bool any = false, all = true;
    for (int Y = 0; Y < H; ++Y) {
        const float sy = (Y + 0.5f) / kSub - 0.5f;
        const int y0 = int(std::floor(sy));
        const float ty = sy - y0;
        for (int X = 0; X < W; ++X) {
            const float sx = (X + 0.5f) / kSub - 0.5f;
            const int x0 = int(std::floor(sx));
            const float tx = sx - x0;
            const float v = (at(x0, y0) * (1 - tx) + at(x0 + 1, y0) * tx) * (1 - ty) + (at(x0, y0 + 1) * (1 - tx) + at(x0 + 1, y0 + 1) * tx) * ty;
            const bool inside = v >= 0.5f;
            val[size_t(Y) * W + X] = v;
            in[size_t(Y) * W + X] = inside;
            outSet[size_t(Y) * W + X] = !inside;
            any = any || inside;
            all = all && inside;
        }
    }
    f.sd.assign(size_t(W) * H, 1e9f);
    if (!any)
        return f;
    std::vector<int> siteIn, siteOut;
    const std::vector<float> dOut = distanceToSet(in, W, H, siteIn);
    std::vector<float> dIn;
    if (!all)
        dIn = distanceToSet(outSet, W, H, siteOut);
    // Край проходит не ровно посередине между соседними мелкими точками: насколько ближайшая точка формы отстоит
    // от края, видно по её непрозрачности (0,5 — на самом краю) и по тому, как быстро непрозрачность меняется рядом
    auto toEdge = [&](int k) {
        const int X = k % W, Y = k / W;
        auto v = [&](int x, int y) { return val[size_t(std::clamp(y, 0, H - 1)) * W + size_t(std::clamp(x, 0, W - 1))]; };
        const float gx = (v(X + 1, Y) - v(X - 1, Y)) / 2.0f, gy = (v(X, Y + 1) - v(X, Y - 1)) / 2.0f;
        const float g = std::sqrt(gx * gx + gy * gy);
        const float off = g > 1e-4f ? std::abs(val[size_t(k)] - 0.5f) / g : 0.5f;
        return std::min(off, 1.0f); // в мелких точках
    };
    for (size_t k = 0; k < f.sd.size(); ++k) {
        if (in[k])
            f.sd[k] = all || siteOut[k] < 0 ? -1e9f : -(dIn[k] - toEdge(siteOut[k])) / kSub;
        else
            f.sd[k] = siteIn[k] < 0 ? 1e9f : (dOut[k] - toEdge(siteIn[k])) / kSub;
    }
    return f;
}

// Какая доля каждой точки лежит не дальше t от края формы (t > 0 — шире формы, t < 0 — уже). Край сглажен.
std::vector<float> coverage(const Field &f, float t) {
    std::vector<float> c(size_t(f.w) * f.h);
    const int W = f.w * kSub;
    for (int y = 0; y < f.h; ++y)
        for (int x = 0; x < f.w; ++x) {
            float sum = 0;
            for (int j = 0; j < kSub; ++j)
                for (int i = 0; i < kSub; ++i) {
                    const float v = 0.5f + (t - f.sd[size_t(y * kSub + j) * W + size_t(x * kSub + i)]) * kSub;
                    sum += v < 0 ? 0 : v > 1 ? 1 : v;
                }
            c[size_t(y) * f.w + x] = sum / (kSub * kSub);
        }
    return c;
}

// Размытие по Гауссу: три прохода простого усреднения по окну дают его с хорошей точностью и быстро
void boxPass(std::vector<float> &a, int w, int h, int r, bool horizontal) {
    if (r <= 0)
        return;
    const int len = horizontal ? w : h, lines = horizontal ? h : w;
    std::vector<float> line(static_cast<size_t>(len));
    const float k = 1.0f / (2 * r + 1);
    for (int l = 0; l < lines; ++l) {
        auto ref = [&](int i) -> float & { return horizontal ? a[size_t(l) * w + i] : a[size_t(i) * w + l]; };
        for (int i = 0; i < len; ++i)
            line[size_t(i)] = ref(i);
        double acc = 0;
        for (int i = -r; i <= r; ++i)
            acc += i >= 0 && i < len ? line[size_t(i)] : 0.0f;
        for (int i = 0; i < len; ++i) {
            ref(i) = float(acc * k);
            const int add = i + r + 1, sub = i - r;
            acc += (add < len ? line[size_t(add)] : 0.0f) - (sub >= 0 ? line[size_t(sub)] : 0.0f);
        }
    }
}
void gaussian(std::vector<float> &a, int w, int h, double sigma) {
    if (sigma < 0.3)
        return;
    // размеры трёх окон под нужную «ширину колокола» (известная формула для трёх проходов)
    const double wIdeal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
    int wl = int(std::floor(wIdeal));
    if (wl % 2 == 0)
        --wl;
    const int wu = wl + 2;
    const int m = int(std::lround((12.0 * sigma * sigma - 3.0 * wl * wl - 12.0 * wl - 9.0) / (-4.0 * wl - 4.0)));
    for (int i = 0; i < 3; ++i) {
        const int r = ((i < m ? wl : wu) - 1) / 2;
        boxPass(a, w, h, r, true);
        boxPass(a, w, h, r, false);
    }
}

// Сдвиг картинки на дробное число точек (плавно, по четырём соседним)
std::vector<float> shifted(const std::vector<float> &a, int w, int h, double dx, double dy) {
    if (dx == 0 && dy == 0)
        return a;
    std::vector<float> o(a.size());
    const int ix = int(std::floor(dx)), iy = int(std::floor(dy));
    const float fx = float(dx - ix), fy = float(dy - iy);
    auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : a[size_t(y) * w + x]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int sx = x - ix, sy = y - iy;
            o[size_t(y) * w + x] = (at(sx, sy) * (1 - fx) + at(sx - 1, sy) * fx) * (1 - fy) + (at(sx, sy - 1) * (1 - fx) + at(sx - 1, sy - 1) * fx) * fy;
        }
    return o;
}

QImage solid(const std::vector<float> &alpha, int w, int h, QColor color) {
    QImage img(w, h, QImage::Format_RGBA8888);
    for (int y = 0; y < h; ++y) {
        uchar *row = img.scanLine(y);
        for (int x = 0; x < w; ++x) {
            const float v = alpha[size_t(y) * w + x];
            row[x * 4] = uchar(color.red());
            row[x * 4 + 1] = uchar(color.green());
            row[x * 4 + 2] = uchar(color.blue());
            row[x * 4 + 3] = uchar(std::lround((v < 0 ? 0 : v > 1 ? 1 : v) * color.alphaF() * 255.0f));
        }
    }
    return img;
}

bool isAround(const Effect &e) { return e.type == Effect::Type::DropShadow || e.type == Effect::Type::OuterGlow || (e.type == Effect::Type::Stroke && e.second); }
QString nameOf(const Effect &e) {
    switch (e.type) {
    case Effect::Type::ColorOverlay: return QStringLiteral("color");
    case Effect::Type::Stroke: return e.second ? QStringLiteral("stroke2") : QStringLiteral("stroke");
    case Effect::Type::DropShadow: return QStringLiteral("shadow");
    case Effect::Type::OuterGlow: return QStringLiteral("glow");
    }
    return {};
}
}

std::vector<float> signedDistance(const std::vector<float> &alpha, int w, int h) {
    const Field f = fieldOf(alpha, w, h);
    std::vector<float> out(size_t(w) * h);
    const int W = w * kSub;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            out[size_t(y) * w + x] = f.sd[size_t(y * kSub + kSub / 2) * W + size_t(x * kSub + kSub / 2)];
    return out;
}

QList<Piece> render(const QImage &imageIn, QPoint pos, const Style &style) {
    QList<Piece> pieces;
    if (imageIn.isNull())
        return pieces;
    const QImage image = imageIn.format() == QImage::Format_RGBA8888 ? imageIn : imageIn.convertToFormat(QImage::Format_RGBA8888);
    // первая обводка: на сколько она выступает за край букв (от этого края начинается вторая обводка)
    const Effect *stroke1 = nullptr, *overlay = nullptr;
    for (const Effect &e : style.effects) {
        if (!e.on)
            continue;
        if (e.type == Effect::Type::Stroke && !e.second && !stroke1 && e.size > 0)
            stroke1 = &e;
        if (e.type == Effect::Type::ColorOverlay && !overlay)
            overlay = &e;
    }
    const double out1 = !stroke1 ? 0.0 : stroke1->position == Effect::Position::Outside ? stroke1->size : stroke1->position == Effect::Position::Center ? stroke1->size / 2.0 : 0.0;
    // запас вокруг картинки: на самую далёкую обводку, тень или свечение
    double reach = out1;
    bool needField = stroke1 != nullptr;
    for (const Effect &e : style.effects) {
        if (!e.on || e.size < 0)
            continue;
        if (e.type == Effect::Type::Stroke && e.second) {
            reach = std::max(reach, out1 + e.size);
            needField = needField || e.size > 0;
        } else if (e.type == Effect::Type::DropShadow) {
            reach = std::max(reach, e.size * 1.6 + std::max(std::abs(e.dx), std::abs(e.dy)));
            needField = needField || (e.spread > 0 && e.size > 0);
        } else if (e.type == Effect::Type::OuterGlow) {
            reach = std::max(reach, e.size * 1.6);
            needField = needField || (e.spread > 0 && e.size > 0);
        }
    }
    const int pad = int(std::ceil(reach)) + 2;
    const int w = image.width() + 2 * pad, h = image.height() + 2 * pad;
    const QPoint at = pos - QPoint(pad, pad);
    std::vector<float> a(size_t(w) * h, 0.0f);
    for (int y = 0; y < image.height(); ++y) {
        const uchar *row = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x)
            a[size_t(y + pad) * w + size_t(x + pad)] = row[x * 4 + 3] / 255.0f;
    }
    Field field;
    if (needField)
        field = fieldOf(a, w, h);
    // форма, расширенная на t точек; при t = 0 — сама форма, точь-в-точь как у букв (чтобы края совпадали)
    auto grown = [&](double t) { return t == 0 ? a : coverage(field, float(t)); };

    // --- вокруг букв: снизу вверх, то есть с конца списка ---
    for (int i = int(style.effects.size()) - 1; i >= 0; --i) {
        const Effect &e = style.effects[i];
        if (!e.on || !isAround(e) || e.opacity <= 0)
            continue;
        std::vector<float> m;
        if (e.type == Effect::Type::Stroke) {
            if (e.size <= 0)
                continue;
            // полоса от внешнего края первой обводки наружу
            const std::vector<float> outer = grown(out1 + e.size), inner = grown(out1);
            m.resize(a.size());
            for (size_t k = 0; k < m.size(); ++k)
                m[k] = std::max(0.0f, outer[k] - inner[k]);
        } else {
            const double spread = std::clamp(e.spread, 0.0, 1.0), size = std::max(0.0, e.size);
            // «размах»: эта доля размера — плотная (форма просто шире), остальное — мягкий край
            m = spread > 0 && size > 0 ? grown(spread * size) : a;
            gaussian(m, w, h, size * (1.0 - spread) / 2.0);
            if (e.type == Effect::Type::DropShadow)
                m = shifted(m, w, h, e.dx, e.dy);
            if (e.type == Effect::Type::OuterGlow || e.knockout)
                for (size_t k = 0; k < m.size(); ++k)
                    m[k] *= 1.0f - a[k]; // под самими буквами тени и свечения нет
        }
        pieces.append({solid(m, w, h, e.color), at, e.blend, std::clamp(e.opacity, 0.0, 1.0), nameOf(e)});
    }

    // --- сами буквы: картинка слоя, при наложении цвета — перекрашенная ---
    {
        QImage fill = image.copy();
        if (overlay && overlay->opacity > 0) {
            const float k = float(std::clamp(overlay->opacity, 0.0, 1.0) * overlay->color.alphaF());
            const Blend::Rgb cs{float(overlay->color.redF()), float(overlay->color.greenF()), float(overlay->color.blueF())};
            for (int y = 0; y < fill.height(); ++y) {
                uchar *row = fill.scanLine(y);
                for (int x = 0; x < fill.width(); ++x) {
                    uchar *px = row + x * 4;
                    if (!px[3])
                        continue;
                    const Blend::Rgb cb{px[0] / 255.0f, px[1] / 255.0f, px[2] / 255.0f};
                    const Blend::Rgb mixed = Blend::color(overlay->blend, cb, cs);
                    px[0] = uchar(std::lround(Blend::clamp01(cb.r + (mixed.r - cb.r) * k) * 255.0f));
                    px[1] = uchar(std::lround(Blend::clamp01(cb.g + (mixed.g - cb.g) * k) * 255.0f));
                    px[2] = uchar(std::lround(Blend::clamp01(cb.b + (mixed.b - cb.b) * k) * 255.0f));
                }
            }
        }
        if (style.fillOpacity > 0)
            pieces.append({fill, pos, Blend::Mode::Normal, std::clamp(style.fillOpacity, 0.0, 1.0), QStringLiteral("fill")});
    }

    // --- первая обводка: поверх букв ---
    if (stroke1 && stroke1->opacity > 0) {
        const double t1 = out1, t0 = out1 - stroke1->size;
        const std::vector<float> outer = grown(t1), inner = grown(t0);
        std::vector<float> m(a.size());
        for (size_t k = 0; k < m.size(); ++k)
            m[k] = std::max(0.0f, outer[k] - inner[k]);
        pieces.append({solid(m, w, h, stroke1->color), at, stroke1->blend, std::clamp(stroke1->opacity, 0.0, 1.0), nameOf(*stroke1)});
    }
    return pieces;
}

Layer expand(const Layer &layer, const Style &style) {
    if (layer.kind != Layer::Kind::Raster || style.isEmpty())
        return layer;
    // форма для эффектов — картинка слоя с учётом его маски: эффекты идут по видимому краю
    QImage shape = layer.image.format() == QImage::Format_RGBA8888 ? layer.image.copy() : layer.image.convertToFormat(QImage::Format_RGBA8888);
    if (layer.hasMask())
        for (int y = 0; y < shape.height(); ++y) {
            uchar *row = shape.scanLine(y);
            for (int x = 0; x < shape.width(); ++x) {
                const QPoint p = layer.pos + QPoint(x, y) - layer.maskPos;
                const int mv = p.x() >= 0 && p.y() >= 0 && p.x() < layer.mask.width() && p.y() < layer.mask.height() ? layer.mask.constScanLine(p.y())[p.x()] : layer.maskOutside;
                row[x * 4 + 3] = uchar((row[x * 4 + 3] * mv + 127) / 255);
            }
        }
    Layer group;
    group.kind = Layer::Kind::Group;
    group.id = layer.id;
    group.name = layer.name;
    group.role = layer.role;
    group.visible = layer.visible;
    group.opacity = layer.opacity; // прозрачность слоя — на буквы и эффекты вместе
    group.passThrough = true;      // у каждого эффекта своё наложение на то, что под слоем
    int n = 0;
    for (const Piece &p : render(shape, layer.pos, style)) {
        Layer l;
        l.kind = Layer::Kind::Raster;
        l.id = layer.id + QStringLiteral("/") + p.what + QString::number(n++);
        l.name = p.what;
        l.role = QStringLiteral("effect");
        l.image = p.image;
        l.pos = p.pos;
        l.opacity = float(p.opacity);
        l.blend = p.what == QLatin1String("fill") ? layer.blend : p.blend; // наложение слоя — на сами буквы
        group.children.push_back(std::move(l));
    }
    return group;
}

}
