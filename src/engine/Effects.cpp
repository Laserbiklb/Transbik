#include "Effects.h"
#include <QRectF>
#include <QDataStream>
#include <QIODevice>
#include <QHash>
#include <QPolygonF>
#include <QPainterPathStroker>
#include <QPainterPath>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

namespace Effects {

QColor Gradient::at(double tIn) const {
    double t = std::clamp(tIn, 0.0, 1.0);
    if (reverse)
        t = 1.0 - t;
    if (stops.isEmpty())
        return QColor::fromRgbF(float(t), float(t), float(t), 1.0f);
    if (t <= stops.first().pos)
        return stops.first().color;
    if (t >= stops.last().pos)
        return stops.last().color;
    for (int i = 1; i < stops.size(); ++i) {
        if (t > stops[i].pos)
            continue;
        const Stop &a = stops[i - 1], &b = stops[i];
        const double span = b.pos - a.pos, k = span > 1e-9 ? (t - a.pos) / span : 1.0;
        return QColor::fromRgbF(float(a.color.redF() + (b.color.redF() - a.color.redF()) * k), float(a.color.greenF() + (b.color.greenF() - a.color.greenF()) * k),
                                float(a.color.blueF() + (b.color.blueF() - a.color.blueF()) * k), float(a.color.alphaF() + (b.color.alphaF() - a.color.alphaF()) * k));
    }
    return stops.last().color;
}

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

// Переход цвета по рамке box: для каждой точки — её место на переходе (0…1)
struct GradientMap {
    const Gradient &g;
    double cx, cy, half, ux, uy;
    GradientMap(const Gradient &gr, QRectF box) : g(gr) {
        const double rad = gr.angle * 3.14159265358979323846 / 180.0;
        ux = std::cos(rad);
        uy = -std::sin(rad); // на экране ось y смотрит вниз
        cx = box.center().x();
        cy = box.center().y();
        // переход идёт через всю рамку вдоль своего направления
        half = std::max(0.5, (std::abs(box.width() * ux) + std::abs(box.height() * uy)) / 2.0 * std::max(0.01, gr.scale));
    }
    // x, y — центр точки
    QColor at(double x, double y) const {
        const double dx = x - cx, dy = y - cy;
        const double u = (dx * ux + dy * uy) / half, v = (-dx * uy + dy * ux) / half;
        double t = 0;
        switch (g.kind) {
        case Gradient::Kind::Linear: t = (u + 1.0) / 2.0; break;
        case Gradient::Kind::Reflected: t = std::abs(u); break;
        case Gradient::Kind::Radial: t = std::sqrt(u * u + v * v); break;
        case Gradient::Kind::Diamond: t = std::abs(u) + std::abs(v); break;
        case Gradient::Kind::Angle: {
            // угол от направления перехода, против часовой стрелки, полный оборот — весь переход
            double a = std::atan2(-v, u) / (2.0 * 3.14159265358979323846);
            t = a < 0 ? a + 1.0 : a;
            break;
        }
        }
        return g.at(t);
    }
};

// Рамка видимой части формы (где непрозрачность не ноль), в точках картинки
QRectF opaqueBox(const std::vector<float> &a, int w, int h) {
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (a[size_t(y) * w + x] > 0) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    return x1 < 0 ? QRectF(0, 0, w, h) : QRectF(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}

// ---- Острые углы обводки: форма обводится контуром, контур отодвигается, углы остаются углами ----

// Контуры формы: линии, где непрозрачность проходит через половину. Точки — в координатах картинки (центр точки — x + 0,5).
QList<QPolygonF> traceContours(const std::vector<float> &a, int w, int h) {
    // У каждой клетки между четырьмя соседними точками контур входит и выходит через её стороны. Сторона клетки — отрезок
    // между двумя соседними точками: горизонтальный H(x, y) — от (x, y) к (x+1, y), вертикальный V(x, y) — от (x, y) к (x, y+1).
    auto H = [w](int x, int y) { return 2 * (y * w + x); };
    auto V = [w](int x, int y) { return 2 * (y * w + x) + 1; };
    auto at = [&](int x, int y) { return a[size_t(y) * w + x]; };
    std::vector<int> link(size_t(w) * h * 4, -1); // у каждой стороны — до двух соседних сторон по контуру
    auto join = [&](int e1, int e2) {
        for (int e : {e1, e2}) {
            const int other = e == e1 ? e2 : e1;
            int *slot = &link[size_t(e) * 2];
            (slot[0] < 0 ? slot[0] : slot[1]) = other;
        }
    };
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x) {
            const float tl = at(x, y), tr = at(x + 1, y), br = at(x + 1, y + 1), bl = at(x, y + 1);
            const int code = (tl >= 0.5f ? 1 : 0) | (tr >= 0.5f ? 2 : 0) | (br >= 0.5f ? 4 : 0) | (bl >= 0.5f ? 8 : 0);
            if (code == 0 || code == 15)
                continue;
            const int T = H(x, y), R = V(x + 1, y), B = H(x, y + 1), L = V(x, y);
            const bool mid = (tl + tr + br + bl) / 4.0f >= 0.5f; // для «седла»: соединены ли противоположные углы через середину
            switch (code) {
            case 1: case 14: join(L, T); break;
            case 2: case 13: join(T, R); break;
            case 3: case 12: join(L, R); break;
            case 4: case 11: join(R, B); break;
            case 6: case 9: join(T, B); break;
            case 7: case 8: join(L, B); break;
            case 5: if (mid) { join(T, R); join(L, B); } else { join(L, T); join(R, B); } break;
            case 10: if (mid) { join(L, T); join(R, B); } else { join(T, R); join(L, B); } break;
            }
        }
    auto pointOf = [&](int e) {
        const int cell = e / 2, x = cell % w, y = cell / w;
        if (e % 2 == 0) {
            const float v0 = at(x, y), v1 = at(x + 1, y);
            return QPointF(x + 0.5 + (0.5 - v0) / (v1 - v0), y + 0.5);
        }
        const float v0 = at(x, y), v1 = at(x, y + 1);
        return QPointF(x + 0.5, y + 0.5 + (0.5 - v0) / (v1 - v0));
    };
    QList<QPolygonF> loops;
    std::vector<char> used(size_t(w) * h * 2, 0);
    for (int start = 0; start < w * h * 2; ++start) {
        if (used[size_t(start)] || link[size_t(start) * 2] < 0)
            continue;
        QPolygonF loop;
        int prev = -1, cur = start;
        while (cur >= 0 && !used[size_t(cur)]) {
            used[size_t(cur)] = 1;
            loop << pointOf(cur);
            const int n0 = link[size_t(cur) * 2], n1 = link[size_t(cur) * 2 + 1];
            const int next = n0 != prev ? n0 : n1;
            prev = cur;
            cur = next;
        }
        if (loop.size() >= 3)
            loops << loop;
    }
    return loops;
}

// Убрать лишние точки контура (он идёт «лесенкой» по точкам картинки): оставить те, без которых линия уйдёт больше чем на eps
QPolygonF simplified(const QPolygonF &loop, double eps) {
    const int n = int(loop.size());
    if (n < 8)
        return loop;
    std::vector<char> keep(size_t(n) + 1, 0);
    // самая дальняя от первой точки — вторая опора; дальше каждую половину упрощаем отдельно
    int far = 0;
    double best = -1;
    for (int i = 1; i < n; ++i) {
        const double d = std::hypot(loop[i].x() - loop[0].x(), loop[i].y() - loop[0].y());
        if (d > best) {
            best = d;
            far = i;
        }
    }
    auto pt = [&](int i) { return loop[i % n]; };
    std::vector<std::pair<int, int>> stack{{0, far}, {far, n}};
    keep[0] = keep[size_t(far)] = 1;
    while (!stack.empty()) {
        const auto [i0, i1] = stack.back();
        stack.pop_back();
        const QPointF a = pt(i0), b = pt(i1);
        const double dx = b.x() - a.x(), dy = b.y() - a.y(), len = std::hypot(dx, dy);
        double worst = 0;
        int at = -1;
        for (int i = i0 + 1; i < i1; ++i) {
            const QPointF p = pt(i);
            const double d = len > 1e-9 ? std::abs((p.x() - a.x()) * dy - (p.y() - a.y()) * dx) / len : std::hypot(p.x() - a.x(), p.y() - a.y());
            if (d > worst) {
                worst = d;
                at = i;
            }
        }
        if (at >= 0 && worst > eps) {
            keep[size_t(at)] = 1;
            stack.push_back({i0, at});
            stack.push_back({at, i1});
        }
    }
    QPolygonF out;
    for (int i = 0; i < n; ++i)
        if (keep[size_t(i)])
            out << loop[i];
    if (out.size() < 3)
        return loop;
    // Настоящий угол на картинке из точек всегда чуть срезан (на полточки-точку). Срез убираем: короткий отрезок между
    // двумя длинными заменяем точкой, где эти длинные сходятся, — иначе у обводки вместо острого угла получится фаска.
    for (int pass = 0; pass < 2; ++pass) {
        const int m = int(out.size());
        if (m < 5)
            break;
        QPolygonF fixed;
        std::vector<char> skip(size_t(m), 0);
        for (int i = 0; i < m; ++i) {
            if (skip[size_t(i)])
                continue;
            const int j = (i + 1) % m;
            const QPointF p0 = out[(i + m - 1) % m], p1 = out[i], p2 = out[j], p3 = out[(j + 1) % m];
            const double cut = std::hypot(p2.x() - p1.x(), p2.y() - p1.y());
            const double before = std::hypot(p1.x() - p0.x(), p1.y() - p0.y()), after = std::hypot(p3.x() - p2.x(), p3.y() - p2.y());
            if (cut < 1.6 && before > 2.0 && after > 2.0 && !skip[size_t(j)] && j != 0) {
                // пересечение прямых p0→p1 и p3→p2
                const double ax = p1.x() - p0.x(), ay = p1.y() - p0.y(), bx = p2.x() - p3.x(), by = p2.y() - p3.y();
                const double den = ax * by - ay * bx;
                if (std::abs(den) > 1e-6) {
                    const double t = ((p3.x() - p0.x()) * by - (p3.y() - p0.y()) * bx) / den;
                    const QPointF x(p0.x() + ax * t, p0.y() + ay * t);
                    const QPointF mid((p1.x() + p2.x()) / 2, (p1.y() + p2.y()) / 2);
                    if (std::hypot(x.x() - mid.x(), x.y() - mid.y()) < 1.2) {
                        fixed << x;
                        skip[size_t(j)] = 1;
                        continue;
                    }
                }
            }
            fixed << p1;
        }
        if (fixed.size() >= 3)
            out = fixed;
    }
    return out;
}

// Форма, отодвинутая на t точек с острыми углами (t > 0 — шире, t < 0 — уже): закрашенная доля каждой точки
std::vector<float> grownSharp(const QPainterPath &shape, int w, int h, double t) {
    QPainterPathStroker stroker;
    stroker.setWidth(2.0 * std::abs(t));
    // углы от 60° и шире остаются острыми; более острые срезаются ровно по углу — иначе от них уходят «шипы».
    // (предел — отношение длины острия к толщине линии: 2 соответствует углу 60°)
    stroker.setJoinStyle(Qt::SvgMiterJoin);
    stroker.setMiterLimit(2.0);
    stroker.setCapStyle(Qt::FlatCap);
    const QPainterPath band = stroker.createStroke(shape);
    QImage img(w, h, QImage::Format_Grayscale8);
    img.fill(0);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.fillPath(shape, Qt::white);
    p.fillPath(band, t > 0 ? Qt::white : Qt::black);
    p.end();
    std::vector<float> out(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar *row = img.constScanLine(y);
        for (int x = 0; x < w; ++x)
            out[size_t(y) * w + x] = row[x] / 255.0f;
    }
    return out;
}

bool isAround(const Effect &e) {
    return e.type == Effect::Type::DropShadow || e.type == Effect::Type::OuterGlow || e.type == Effect::Type::Volume || (e.type == Effect::Type::Stroke && e.second);
}

// Случайное число 0…1 по целым координатам и «зерну»: одно и то же на любом компьютере (без библиотечных генераторов)
inline float hash01(int x, int y, quint32 seed) {
    quint32 h = quint32(x) * 0x9E3779B1u ^ quint32(y) * 0x85EBCA77u ^ seed * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return float(h >> 8) / 16777216.0f;
}
// Плавный шум: случайные числа в узлах сетки с шагом cell, между узлами — плавный переход
float smoothNoise(double x, double y, double cell, quint32 seed) {
    const double gx = x / cell, gy = y / cell;
    const int x0 = int(std::floor(gx)), y0 = int(std::floor(gy));
    double fx = gx - x0, fy = gy - y0;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    const float a = hash01(x0, y0, seed), b = hash01(x0 + 1, y0, seed), c = hash01(x0, y0 + 1, seed), d = hash01(x0 + 1, y0 + 1, seed);
    return float((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy);
}

// Потёртость: какая доля краски остаётся в каждой точке (1 — вся, 0 — стёрта). box — рамка букв (от неё размер пятен).
// Картинка w × h может быть шире букв (с запасом под обводку): ox, oy — где в ней начало картинки букв.
// Рисунок привязан к буквам, поэтому на буквах и на обводке он один и тот же, без шва.
std::vector<float> wearKeep(const Effect &e, int w, int h, QRectF box, int ox, int oy) {
    std::vector<float> keep(size_t(w) * h, 1.0f);
    const double s = std::clamp(e.strength, 0.0, 1.0);
    if (s <= 0)
        return keep;
    const double unit = std::max(4.0, std::min(box.width(), box.height())); // «высота букв»
    switch (e.wearKind) {
    case Effect::WearKind::Spots: {
        // пятна: крупный плавный шум в три слоя; стёрто там, где он ниже порога, край пятна мягкий
        const double cell = std::max(3.0, unit / 5.0);
        const double level = 0.18 + 0.42 * s;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int nx = x - ox, ny = y - oy;
                const float n = 0.55f * smoothNoise(nx, ny, cell, e.seed) + 0.30f * smoothNoise(nx, ny, cell / 2.3, e.seed + 101) + 0.15f * smoothNoise(nx, ny, cell / 5.1, e.seed + 202);
                keep[size_t(y) * w + x] = std::clamp(float((n - level) * 14.0 + 0.5), 0.0f, 1.0f);
            }
        break;
    }
    case Effect::WearKind::Grain: {
        // зерно: мелкие точки — часть по одной точке, часть комочками по две-три
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float fine = hash01(x - ox, y - oy, e.seed), clump = smoothNoise(x - ox, y - oy, 2.2, e.seed + 77);
                const float n = 0.6f * fine + 0.4f * clump;
                keep[size_t(y) * w + x] = std::clamp(float((n - (0.08 + 0.5 * s)) * 6.0 + 0.5), 0.0f, 1.0f);
            }
        break;
    }
    case Effect::WearKind::Scratches: {
        // царапины: тонкие длинные штрихи почти в одну сторону; сколько их — от силы и от площади букв
        const int count = int(std::lround(s * 46.0 * std::max(1.0, box.width() * box.height() / (unit * unit * 6.0))));
        const double base = hash01(1, 2, e.seed) * 3.14159265358979323846; // общее направление царапин
        for (int k = 0; k < count; ++k) {
            const double cx = box.left() + hash01(k, 11, e.seed) * box.width(), cy = box.top() + hash01(k, 12, e.seed) * box.height();
            const double ang = base + (hash01(k, 13, e.seed) - 0.5) * 0.5;
            const double len = unit * (0.5 + 1.6 * hash01(k, 14, e.seed)), half = 0.45 + 0.9 * hash01(k, 15, e.seed) * (0.5 + s);
            const double ux = std::cos(ang), uy = std::sin(ang);
            const double ax = cx - ux * len / 2, ay = cy - uy * len / 2;
            const int x0 = std::max(0, int(std::floor(std::min(ax, ax + ux * len) - half - 1)) + ox), x1 = std::min(w - 1, int(std::ceil(std::max(ax, ax + ux * len) + half + 1)) + ox);
            const int y0 = std::max(0, int(std::floor(std::min(ay, ay + uy * len) - half - 1)) + oy), y1 = std::min(h - 1, int(std::ceil(std::max(ay, ay + uy * len) + half + 1)) + oy);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const double px = x - ox + 0.5 - ax, py = y - oy + 0.5 - ay;
                    const double t = std::clamp(px * ux + py * uy, 0.0, len);
                    const double d = std::hypot(px - ux * t, py - uy * t);
                    // к концам царапина сходит на нет
                    const double thin = half * std::min(1.0, std::min(t, len - t) / (len * 0.25) + 0.15);
                    const float cut = float(std::clamp(thin - d + 0.5, 0.0, 1.0));
                    float &v = keep[size_t(y) * w + x];
                    v = std::min(v, 1.0f - cut);
                }
        }
        break;
    }
    }
    return keep;
}
QString nameOf(const Effect &e) {
    switch (e.type) {
    case Effect::Type::ColorOverlay: return QStringLiteral("color");
    case Effect::Type::GradientOverlay: return QStringLiteral("gradient");
    case Effect::Type::PatternOverlay: return QStringLiteral("pattern");
    case Effect::Type::Satin: return QStringLiteral("satin");
    case Effect::Type::Bevel: return QStringLiteral("bevel");
    case Effect::Type::Wear: return QStringLiteral("wear");
    case Effect::Type::Volume: return QStringLiteral("volume");
    case Effect::Type::InnerGlow: return QStringLiteral("innerglow");
    case Effect::Type::InnerShadow: return QStringLiteral("innershadow");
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
    const Effect *stroke1 = nullptr, *overlay = nullptr, *gradient = nullptr, *pattern = nullptr, *satin = nullptr, *innerGlow = nullptr, *innerShadow = nullptr,
                 *bevel = nullptr, *wear = nullptr;
    for (const Effect &e : style.effects) {
        if (!e.on)
            continue;
        if (e.type == Effect::Type::Stroke && !e.second && !stroke1 && e.size > 0)
            stroke1 = &e;
        if (e.type == Effect::Type::ColorOverlay && !overlay)
            overlay = &e;
        if (e.type == Effect::Type::GradientOverlay && !gradient)
            gradient = &e;
        if (e.type == Effect::Type::PatternOverlay && !pattern && !e.pattern.isNull())
            pattern = &e;
        if (e.type == Effect::Type::Satin && !satin)
            satin = &e;
        if (e.type == Effect::Type::InnerGlow && !innerGlow)
            innerGlow = &e;
        if (e.type == Effect::Type::InnerShadow && !innerShadow)
            innerShadow = &e;
        if (e.type == Effect::Type::Bevel && !bevel && e.size > 0)
            bevel = &e;
        if (e.type == Effect::Type::Wear && !wear)
            wear = &e;
    }
    const double out1 = !stroke1 ? 0.0 : stroke1->position == Effect::Position::Outside ? stroke1->size : stroke1->position == Effect::Position::Center ? stroke1->size / 2.0 : 0.0;
    // запас вокруг картинки: на самую далёкую обводку, тень или свечение
    double reach = out1;
    bool needField = stroke1 != nullptr || bevel != nullptr;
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
        } else if (e.type == Effect::Type::Volume) {
            reach = std::max(reach, out1 + std::max(0.0, e.depth));
        } else if (e.type == Effect::Type::InnerShadow || e.type == Effect::Type::InnerGlow || e.type == Effect::Type::Satin) {
            // внутренним эффектам запас нужен, чтобы «снаружи» за краем картинки считалось пустым местом, а не обрывом
            reach = std::max(reach, e.size * 1.6 + std::max(std::abs(e.dx), std::abs(e.dy)));
            needField = needField || (e.spread > 0 && e.size > 0 && e.type != Effect::Type::Satin);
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
    // то же с острыми углами: контур формы строится один раз, при первой надобности
    QPainterPath outline;
    bool outlined = false;
    auto grownFor = [&](double t, bool sharp) {
        if (!sharp || t == 0)
            return grown(t);
        if (!outlined) {
            outline.setFillRule(Qt::OddEvenFill);
            for (const QPolygonF &loop : traceContours(a, w, h)) {
                outline.addPolygon(simplified(loop, 0.3));
                outline.closeSubpath();
            }
            outlined = true;
        }
        return grownSharp(outline, w, h, t);
    };
    const bool sharp1 = stroke1 && stroke1->miter;

    // потёртость: одна карта «сколько краски осталось» на буквы и на первую обводку (картинка с запасом вокруг)
    std::vector<float> worn;
    if (wear)
        worn = wearKeep(*wear, w, h, opaqueBox(a, w, h).translated(-pad, -pad), pad, pad);

    // --- вокруг букв: снизу вверх, то есть с конца списка ---
    for (int i = int(style.effects.size()) - 1; i >= 0; --i) {
        const Effect &e = style.effects[i];
        if (!e.on || !isAround(e) || e.opacity <= 0)
            continue;
        std::vector<float> m;
        if (e.type == Effect::Type::Volume) {
            if (e.depth <= 0)
                continue;
            // бока: буквы (вместе с первой обводкой) протянуты в сторону от света на глубину — берём самое плотное по пути
            const double rad = e.angle * 3.14159265358979323846 / 180.0, ux = -std::cos(rad), uy = std::sin(rad);
            const std::vector<float> base = grownFor(out1, sharp1);
            m = base;
            const int steps = int(std::ceil(e.depth * 2.0)); // шаг в полточки: бока без «лесенки»
            for (int k = 1; k <= steps; ++k) {
                const double t = e.depth * k / steps;
                const std::vector<float> moved = shifted(base, w, h, ux * t, uy * t);
                for (size_t q = 0; q < m.size(); ++q)
                    m[q] = std::max(m[q], moved[q]);
            }
        } else if (e.type == Effect::Type::Stroke) {
            if (e.size <= 0)
                continue;
            // полоса от внешнего края первой обводки наружу
            const std::vector<float> outer = grownFor(out1 + e.size, e.miter), inner = grownFor(out1, sharp1);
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
        // рамка видимой части букв в точках самой картинки (без запаса вокруг)
        const QRectF box = opaqueBox(a, w, h).translated(-pad, -pad);
        const int fw = fill.width(), fh = fill.height();
        // «Заливка» убирает только сами буквы; всё, что нарисовано на буквах эффектами, остаётся.
        // present — какая доля точки (внутри формы букв) сейчас чем-то закрашена: сначала это «Заливка», эффекты добавляют своё
        std::vector<float> present(size_t(fw) * fh, float(std::clamp(style.fillOpacity, 0.0, 1.0)));
        // положить цвет поверх букв: своим наложением, со своей непрозрачностью и силой в каждой точке; форма букв не меняется
        auto paint = [&](const Effect &e, const std::function<QColor(int, int)> &colorAt, const std::function<float(int, int)> &strengthAt) {
            const double k0 = std::clamp(e.opacity, 0.0, 1.0);
            if (k0 <= 0)
                return;
            for (int y = 0; y < fh; ++y) {
                uchar *row = fill.scanLine(y);
                for (int x = 0; x < fw; ++x) {
                    uchar *px = row + x * 4;
                    if (!px[3])
                        continue;
                    const QColor c = colorAt(x, y);
                    const float k = float(k0 * c.alphaF()) * (strengthAt ? std::clamp(strengthAt(x, y), 0.0f, 1.0f) : 1.0f);
                    if (k <= 0)
                        continue;
                    float &have = present[size_t(y) * fw + x];
                    const Blend::Rgb cb{px[0] / 255.0f, px[1] / 255.0f, px[2] / 255.0f}, cs{float(c.redF()), float(c.greenF()), float(c.blueF())};
                    // наложение действует там, где под эффектом уже что-то есть; где букв нет («Заливка» 0%) — цвет эффекта как есть
                    const Blend::Rgb mode = Blend::color(e.blend, cb, cs);
                    const Blend::Rgb top{mode.r * have + cs.r * (1 - have), mode.g * have + cs.g * (1 - have), mode.b * have + cs.b * (1 - have)};
                    const float outA = k + have * (1 - k);
                    if (outA > 0) {
                        px[0] = uchar(std::lround(Blend::clamp01((top.r * k + cb.r * have * (1 - k)) / outA) * 255.0f));
                        px[1] = uchar(std::lround(Blend::clamp01((top.g * k + cb.g * have * (1 - k)) / outA) * 255.0f));
                        px[2] = uchar(std::lround(Blend::clamp01((top.b * k + cb.b * have * (1 - k)) / outA) * 255.0f));
                    }
                    have = outA;
                }
            }
        };
        // порядок как в Photoshop, снизу вверх: узор, переход цвета, сплошной цвет, глянец, свечение внутри, внутренняя тень
        if (pattern) {
            const QImage tile = pattern->pattern.convertToFormat(QImage::Format_RGBA8888);
            const double sc = std::max(0.01, pattern->patternScale);
            const int tw = tile.width(), th = tile.height();
            paint(*pattern, [&](int x, int y) {
                // плитка начинается в левом верхнем углу видимой части букв; при масштабе — плавно между точками плитки
                const double u = (x - box.left() + 0.5) / sc - 0.5, v = (y - box.top() + 0.5) / sc - 0.5;
                auto wrap = [](int i, int n) { return ((i % n) + n) % n; };
                if (std::abs(sc - 1.0) < 1e-9)
                    return tile.pixelColor(wrap(int(std::lround(u)), tw), wrap(int(std::lround(v)), th));
                const int x0 = int(std::floor(u)), y0 = int(std::floor(v));
                const double fx = u - x0, fy = v - y0;
                const QColor c00 = tile.pixelColor(wrap(x0, tw), wrap(y0, th)), c10 = tile.pixelColor(wrap(x0 + 1, tw), wrap(y0, th)),
                             c01 = tile.pixelColor(wrap(x0, tw), wrap(y0 + 1, th)), c11 = tile.pixelColor(wrap(x0 + 1, tw), wrap(y0 + 1, th));
                auto mix = [&](float p00, float p10, float p01, float p11) { return float((p00 * (1 - fx) + p10 * fx) * (1 - fy) + (p01 * (1 - fx) + p11 * fx) * fy); };
                return QColor::fromRgbF(mix(c00.redF(), c10.redF(), c01.redF(), c11.redF()), mix(c00.greenF(), c10.greenF(), c01.greenF(), c11.greenF()),
                                        mix(c00.blueF(), c10.blueF(), c01.blueF(), c11.blueF()), mix(c00.alphaF(), c10.alphaF(), c01.alphaF(), c11.alphaF()));
            }, nullptr);
        }
        if (gradient) {
            const GradientMap map(gradient->gradient, box);
            paint(*gradient, [&](int x, int y) { return map.at(x + 0.5, y + 0.5); }, nullptr);
        }
        if (overlay)
            paint(*overlay, [&](int, int) { return overlay->color; }, nullptr);
        // сила эффекта в точке картинки букв — из картинки с запасом вокруг
        auto padded = [&](const std::vector<float> &m) { return [&m, w, pad](int x, int y) { return m[size_t(y + pad) * w + size_t(x + pad)]; }; };
        if (satin && satin->opacity > 0) {
            // глянец: размытая форма букв, взятая дважды со сдвигом в разные стороны; где копии расходятся — блик или тень
            std::vector<float> blurred = a;
            gaussian(blurred, w, h, std::max(0.0, satin->size) / 2.0);
            const std::vector<float> one = shifted(blurred, w, h, satin->dx, satin->dy), two = shifted(blurred, w, h, -satin->dx, -satin->dy);
            std::vector<float> m(a.size());
            for (size_t k = 0; k < m.size(); ++k) {
                const float d = std::abs(one[k] - two[k]);
                m[k] = satin->invert ? 1.0f - d : d;
            }
            paint(*satin, [&](int, int) { return satin->color; }, padded(m));
        }
        // «не буквы», стянутые внутрь на долю размера и размытые: у края букв — сильно, в глубине — ничего
        auto fromEdge = [&](const Effect &e, bool shift) {
            const double choke = std::clamp(e.spread, 0.0, 1.0), size = std::max(0.0, e.size);
            const std::vector<float> shrunk = choke > 0 && size > 0 ? grown(-choke * size) : a;
            // размываем и сдвигаем сами буквы (за краем картинки — пустота, как и должно быть), потом берём «не буквы»
            std::vector<float> m = shrunk;
            gaussian(m, w, h, size * (1.0 - choke) / 2.0);
            if (shift)
                m = shifted(m, w, h, e.dx, e.dy);
            for (float &v : m)
                v = 1.0f - v;
            return m;
        };
        if (innerGlow && innerGlow->opacity > 0) {
            std::vector<float> m = fromEdge(*innerGlow, false);
            if (innerGlow->fromCenter)
                for (float &v : m)
                    v = 1.0f - v;
            paint(*innerGlow, [&](int, int) { return innerGlow->color; }, padded(m));
        }
        if (innerShadow && innerShadow->opacity > 0) {
            const std::vector<float> m = fromEdge(*innerShadow, true);
            paint(*innerShadow, [&](int, int) { return innerShadow->color; }, padded(m));
        }
        if (bevel && (bevel->opacity > 0 || bevel->opacity2 > 0)) {
            // тиснение: «высота» букв растёт от края внутрь на ширину размера, дальше — ровная площадка.
            // По наклону этой горки к свету считаем, где грань светлее ровного места, а где темнее.
            const int W3 = w * kSub;
            std::vector<float> height(a.size());
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float sd = field.sd[size_t(y * kSub + kSub / 2) * W3 + size_t(x * kSub + kSub / 2)];
                    height[size_t(y) * w + x] = std::clamp(float(-sd / bevel->size), 0.0f, 1.0f);
                }
            gaussian(height, w, h, std::max(0.7, bevel->soften)); // сглаживаем рёбра горки (и ступеньки счёта)
            const double ang = bevel->angle * 3.14159265358979323846 / 180.0, alt = std::clamp(bevel->altitude, 0.0, 90.0) * 3.14159265358979323846 / 180.0;
            const double lx = std::cos(alt) * std::cos(ang), ly = -std::cos(alt) * std::sin(ang), lz = std::sin(alt); // на экране ось y вниз
            // наклон грани: при глубине 100% грань пологая (0,4), чтобы свет и тень были заметны, но не уходили в чисто белое и чёрное
            const double steep = std::max(0.0, bevel->depth) * 0.4 * bevel->size;
            std::vector<float> light(a.size(), 0.0f), dark(a.size(), 0.0f);
            for (int y = 1; y + 1 < h; ++y)
                for (int x = 1; x + 1 < w; ++x) {
                    const double gx = (height[size_t(y) * w + x + 1] - height[size_t(y) * w + x - 1]) / 2.0 * steep;
                    const double gy = (height[size_t(y + 1) * w + x] - height[size_t(y - 1) * w + x]) / 2.0 * steep;
                    // нормаль к горке и её освещённость; у ровного места освещённость lz
                    const double inv = 1.0 / std::sqrt(gx * gx + gy * gy + 1.0);
                    const double lit = (-gx * lx - gy * ly + lz) * inv;
                    const double d = lit - lz;
                    if (d > 0)
                        light[size_t(y) * w + x] = float(std::min(1.0, d / std::max(1e-6, 1.0 - lz)));
                    else
                        dark[size_t(y) * w + x] = float(std::min(1.0, -d / std::max(1e-6, lz)));
                }
            Effect shade = *bevel;
            shade.opacity = bevel->opacity2;
            shade.blend = bevel->blend2;
            paint(shade, [&](int, int) { return bevel->color2; }, padded(dark));
            paint(*bevel, [&](int, int) { return bevel->color; }, padded(light));
        }
        if (wear) {
            // потёртость: краска местами стёрта — в этих местах сквозь буквы виден рисунок
            for (int y = 0; y < fh; ++y)
                for (int x = 0; x < fw; ++x)
                    present[size_t(y) * fw + x] *= worn[size_t(y + pad) * w + size_t(x + pad)];
        }
        // непрозрачность куска: форма букв × то, сколько в точке закрашено
        bool any = false;
        for (int y = 0; y < fh; ++y) {
            uchar *row = fill.scanLine(y);
            for (int x = 0; x < fw; ++x) {
                row[x * 4 + 3] = uchar(std::lround(row[x * 4 + 3] * std::clamp(present[size_t(y) * fw + x], 0.0f, 1.0f)));
                any = any || row[x * 4 + 3];
            }
        }
        if (any)
            pieces.append({fill, pos, Blend::Mode::Normal, 1.0, QStringLiteral("fill")});
    }

    // --- первая обводка: поверх букв ---
    if (stroke1 && stroke1->opacity > 0) {
        const double t1 = out1, t0 = out1 - stroke1->size;
        const std::vector<float> outer = grownFor(t1, sharp1), inner = grownFor(t0, sharp1);
        std::vector<float> m(a.size());
        for (size_t k = 0; k < m.size(); ++k)
            m[k] = std::max(0.0f, outer[k] - inner[k]);
        // потёртость стирает первую обводку вместе с буквами: это одна «краска»
        if (wear)
            for (size_t k = 0; k < m.size(); ++k)
                m[k] *= worn[k];
        QImage ring = solid(m, w, h, stroke1->color);
        if (stroke1->useGradient) {
            // переход цвета — по рамке букв вместе с обводкой
            const GradientMap map(stroke1->gradient, opaqueBox(a, w, h).adjusted(-out1, -out1, out1, out1));
            for (int y = 0; y < h; ++y) {
                uchar *row = ring.scanLine(y);
                for (int x = 0; x < w; ++x) {
                    if (m[size_t(y) * w + x] <= 0)
                        continue;
                    const QColor c = map.at(x + 0.5, y + 0.5);
                    row[x * 4] = uchar(c.red());
                    row[x * 4 + 1] = uchar(c.green());
                    row[x * 4 + 2] = uchar(c.blue());
                    row[x * 4 + 3] = uchar(std::lround(std::clamp(m[size_t(y) * w + x], 0.0f, 1.0f) * c.alphaF() * 255.0));
                }
            }
        }
        pieces.append({ring, at, stroke1->blend, std::clamp(stroke1->opacity, 0.0, 1.0), nameOf(*stroke1)});
    }
    return pieces;
}

QByteArray fingerprint(const Style &style) {
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    auto color = [&s](const QColor &c) { s << quint32(c.rgba()); };
    s << style.fillOpacity << qint32(style.effects.size());
    for (const Effect &e : style.effects) {
        s << qint32(e.type) << e.on;
        color(e.color);
        s << e.opacity << qint32(e.blend) << e.size << e.spread << e.dx << e.dy << qint32(e.position) << e.second << e.miter << e.knockout;
        s << qint32(e.gradient.kind) << e.gradient.angle << e.gradient.scale << e.gradient.reverse << qint32(e.gradient.stops.size());
        for (const Gradient::Stop &st : e.gradient.stops) {
            s << st.pos;
            color(st.color);
        }
        s << e.useGradient << qint64(e.pattern.isNull() ? 0 : e.pattern.cacheKey()) << e.patternScale << e.fromCenter << e.invert;
        s << e.angle << e.altitude << e.depth << e.soften;
        color(e.color2);
        s << e.opacity2 << qint32(e.blend2) << qint32(e.wearKind) << e.strength << e.seed;
    }
    return out;
}

void Cache::nextRound() {
    ++m_round;
    for (auto it = m_items.begin(); it != m_items.end();)
        it = m_round - it->used > 30 ? m_items.erase(it) : std::next(it);
}

namespace {
QString titleOf(const QString &what) {
    static const QHash<QString, QString> names{
        {"fill", QStringLiteral("Слой")}, {"stroke", QStringLiteral("Обводка")}, {"stroke2", QStringLiteral("Обводка 2")},
        {"shadow", QStringLiteral("Тень")}, {"glow", QStringLiteral("Свечение")}, {"volume", QStringLiteral("Объём")}};
    return names.value(what, what);
}
}

Layer expand(const Layer &layer, const Style &style, Cache *cache) {
    if (layer.kind != Layer::Kind::Raster || style.isEmpty() || layer.image.isNull())
        return layer;
    QList<Piece> pieces;
    QByteArray key;
    if (cache) {
        // куски хранятся от угла картинки слоя: слой можно двигать, не пересчитывая эффекты
        QDataStream s(&key, QIODevice::WriteOnly);
        s << qint64(layer.image.cacheKey());
        if (layer.hasMask())
            s << qint64(layer.mask.cacheKey()) << (layer.maskPos - layer.pos) << layer.maskOutside;
        key += fingerprint(style);
        if (auto it = cache->m_items.find(key); it != cache->m_items.end()) {
            it->used = cache->m_round;
            pieces = it->pieces;
        }
    }
    if (pieces.isEmpty()) {
        // форма для эффектов — картинка слоя с учётом его маски: эффекты идут по видимому краю
        QImage shape = layer.image.format() == QImage::Format_RGBA8888 ? layer.image : layer.image.convertToFormat(QImage::Format_RGBA8888);
        if (layer.hasMask()) {
            shape.detach();
            for (int y = 0; y < shape.height(); ++y) {
                uchar *row = shape.scanLine(y);
                for (int x = 0; x < shape.width(); ++x) {
                    const QPoint p = layer.pos + QPoint(x, y) - layer.maskPos;
                    const int mv = p.x() >= 0 && p.y() >= 0 && p.x() < layer.mask.width() && p.y() < layer.mask.height() ? layer.mask.constScanLine(p.y())[p.x()] : layer.maskOutside;
                    row[x * 4 + 3] = uchar((row[x * 4 + 3] * mv + 127) / 255);
                }
            }
        }
        pieces = render(shape, QPoint(0, 0), style);
        if (cache) {
            cache->m_items.insert(key, {pieces, cache->m_round});
            ++cache->m_computed;
        }
    }
    Layer group;
    group.kind = Layer::Kind::Group;
    group.id = layer.id;
    group.name = layer.name;
    group.role = layer.role;
    group.visible = layer.visible;
    group.clip = layer.clip;
    group.opacity = layer.opacity; // прозрачность слоя — на буквы и эффекты вместе
    group.passThrough = true;      // у каждого эффекта своё наложение на то, что под слоем
    int n = 0;
    for (const Piece &p : pieces) {
        Layer l;
        l.kind = Layer::Kind::Raster;
        l.id = layer.id + QStringLiteral(".") + p.what + QString::number(n++);
        l.name = titleOf(p.what);
        l.role = p.what == QLatin1String("fill") ? QStringLiteral("effect-fill") : QStringLiteral("effect");
        l.image = p.image;
        l.pos = layer.pos + p.pos;
        l.opacity = float(p.opacity);
        l.blend = p.what == QLatin1String("fill") ? layer.blend : p.blend; // наложение слоя — на сами буквы
        group.children.push_back(std::move(l));
    }
    return group;
}

bool anyEffects(const std::vector<Layer> &layers) {
    for (const Layer &l : layers) {
        if (l.kind == Layer::Kind::Group ? anyEffects(l.children) : !l.effects.isEmpty() && !l.image.isNull())
            return true;
    }
    return false;
}

std::vector<Layer> expandAll(const std::vector<Layer> &layers, Cache *cache) {
    std::vector<Layer> out;
    out.reserve(layers.size());
    auto one = [cache](const Layer &l) {
        if (l.kind == Layer::Kind::Group) {
            Layer g = l;
            g.children = expandAll(l.children, cache);
            return g;
        }
        Layer e = expand(l, l.effects, cache);
        e.effects = Style();
        return e;
    };
    for (size_t i = 0; i < layers.size(); ++i) {
        size_t j = i + 1;
        while (j < layers.size() && layers[j].clip)
            ++j;
        Layer base = one(layers[i]);
        const bool fx = base.kind == Layer::Kind::Group && layers[i].kind == Layer::Kind::Raster;
        // слои с обтравкой по слою с эффектами: место им — на самих буквах, сразу над ними (под первой обводкой)
        size_t fillAt = 0;
        bool hasFill = false;
        if (fx && j > i + 1)
            for (size_t k = 0; k < base.children.size(); ++k)
                if (base.children[k].role == QLatin1String("effect-fill")) {
                    fillAt = k;
                    hasFill = true;
                }
        if (hasFill) {
            std::vector<Layer> clipped;
            for (size_t c = i + 1; c < j; ++c)
                clipped.push_back(one(layers[c]));
            base.children.insert(base.children.begin() + qsizetype(fillAt) + 1, clipped.begin(), clipped.end());
            out.push_back(std::move(base));
        } else {
            out.push_back(std::move(base));
            for (size_t c = i + 1; c < j; ++c)
                out.push_back(one(layers[c]));
        }
        i = j - 1;
    }
    return out;
}

}
