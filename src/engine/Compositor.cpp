#include "Compositor.h"
#include "Effects.h"
#include "LayerTransform.h"
#include <QThread>
#include <QtConcurrent>
#include <cstring>

namespace Compositor { quint32 seedOf(const Layer &layer); }

namespace {

struct Px { float r = 0, g = 0, b = 0, a = 0; };

// Полоса строк страницы в дробных числах
struct Band {
    int y0 = 0, rows = 0, w = 0;
    std::vector<Px> px;
    Band(int y0_, int rows_, int w_) : y0(y0_), rows(rows_), w(w_), px(size_t(rows_) * w_) {}
    Px *row(int y) { return px.data() + size_t(y - y0) * w; }
    const Px *row(int y) const { return px.data() + size_t(y - y0) * w; }
};

// Растворение: точка либо целиком есть, либо её нет; доля точек равна непрозрачности. Узор не меняется от запуска к запуску.
inline float noise(int x, int y, quint32 seed) {
    quint32 h = quint32(x) * 0x9E3779B1u ^ quint32(y) * 0x85EBCA77u ^ seed * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return (h >> 8) * (1.0f / 16777216.0f);
}

// Наложить точку s (с уже учтённой непрозрачностью) на точку d
inline void over(Px &d, Px s, Blend::Mode mode, int x, int y, quint32 seed) {
    if (s.a <= 0)
        return;
    if (mode == Blend::Mode::Dissolve) {
        if (noise(x, y, seed) >= s.a)
            return;
        d = {s.r, s.g, s.b, 1.0f};
        return;
    }
    if (d.a <= 0) {
        d = s;
        return;
    }
    const float ao = s.a + d.a * (1 - s.a);
    Blend::Rgb m{s.r, s.g, s.b};
    if (mode != Blend::Mode::Normal)
        m = Blend::color(mode, {d.r, d.g, d.b}, {s.r, s.g, s.b});
    const float ks = s.a * (1 - d.a), km = s.a * d.a, kd = (1 - s.a) * d.a;
    d.r = (ks * s.r + km * m.r + kd * d.r) / ao;
    d.g = (ks * s.g + km * m.g + kd * d.g) / ao;
    d.b = (ks * s.b + km * m.b + kd * d.b) / ao;
    d.a = ao;
}

// Наложить с обтравкой: цвет меняется только там, где есть нижний слой; его прозрачность остаётся прежней
inline void overClipped(Px &d, Px s, Blend::Mode mode, int x, int y, quint32 seed) {
    if (s.a <= 0 || d.a <= 0)
        return;
    if (mode == Blend::Mode::Dissolve) {
        if (noise(x, y, seed) < s.a) { d.r = s.r; d.g = s.g; d.b = s.b; }
        return;
    }
    Blend::Rgb m{s.r, s.g, s.b};
    if (mode != Blend::Mode::Normal)
        m = Blend::color(mode, {d.r, d.g, d.b}, {s.r, s.g, s.b});
    d.r += (m.r - d.r) * s.a;
    d.g += (m.g - d.g) * s.a;
    d.b += (m.b - d.b) * s.a;
}

inline float maskAt(const Layer &l, int x, int y) {
    if (!l.hasMask())
        return 1.0f;
    const int mx = x - l.maskPos.x(), my = y - l.maskPos.y();
    if (mx < 0 || my < 0 || mx >= l.mask.width() || my >= l.mask.height())
        return l.maskOutside / 255.0f;
    return l.mask.constScanLine(my)[mx] / 255.0f;
}

using Compositor::seedOf;

void renderList(const std::vector<Layer> &layers, Band &dst);

// Содержимое слоя (без его непрозрачности, наложения и маски) — в свою полосу
void content(const Layer &l, Band &out) {
    if (l.kind == Layer::Kind::Group) {
        renderList(l.children, out);
        return;
    }
    if (l.image.isNull())
        return;
    const int x0 = qMax(0, l.pos.x()), x1 = qMin(out.w, l.pos.x() + l.image.width());
    for (int y = out.y0; y < out.y0 + out.rows; ++y) {
        const int iy = y - l.pos.y();
        if (iy < 0 || iy >= l.image.height())
            continue;
        const uchar *src = l.image.constScanLine(iy) + size_t(x0 - l.pos.x()) * 4;
        Px *d = out.row(y) + x0;
        for (int x = x0; x < x1; ++x, src += 4, ++d)
            *d = {src[0] / 255.0f, src[1] / 255.0f, src[2] / 255.0f, src[3] / 255.0f};
    }
}

void renderList(const std::vector<Layer> &layers, Band &dst) {
    for (size_t i = 0; i < layers.size(); ++i) {
        const Layer &base = layers[i];
        // Слои с обтравкой, лежащие сразу над этим слоем
        size_t j = i + 1;
        while (j < layers.size() && layers[j].clip)
            ++j;
        const bool hasClipped = j > i + 1;
        const auto skip = [&] { i = j - 1; };
        if (!base.visible || base.opacity <= 0) {
            skip(); // спрятан нижний — спрятаны и слои с обтравкой по нему
            continue;
        }
        const quint32 seed = seedOf(base);

        // Корректирующий слой: перекрашивает то, что уже сложено под ним; прозрачность того, что ниже, не меняется.
        // Непрозрачность и маска — доля перекраски, наложение — как у слоя с перекрашенной копией того, что ниже.
        if (base.kind == Layer::Kind::Adjustment) {
            const Adjust::Applier fix(base.adjust);
            for (int y = dst.y0; y < dst.y0 + dst.rows; ++y) {
                Px *d = dst.row(y);
                for (int x = 0; x < dst.w; ++x) {
                    if (d[x].a <= 0)
                        continue;
                    const float k = base.opacity * maskAt(base, x, y);
                    if (k <= 0)
                        continue;
                    const Blend::Rgb c = fix.apply({d[x].r, d[x].g, d[x].b});
                    overClipped(d[x], {c.r, c.g, c.b, k}, base.blend, x, y, seed);
                }
            }
            skip(); // слои с обтравкой по корректирующему слою не рисуются: ему нечем их ограничить
            continue;
        }

        // Сквозная группа без обтравки: её слои ложатся прямо на то, что под группой;
        // непрозрачность и маска группы — доля, на которую результат заменяет прежнее
        if (base.kind == Layer::Kind::Group && base.passThrough && !hasClipped) {
            const bool whole = base.opacity >= 1 && !base.hasMask();
            if (whole) {
                renderList(base.children, dst);
            } else {
                Band after = dst;
                renderList(base.children, after);
                for (int y = dst.y0; y < dst.y0 + dst.rows; ++y) {
                    Px *d = dst.row(y);
                    const Px *a = after.row(y);
                    for (int x = 0; x < dst.w; ++x) {
                        const float k = base.opacity * maskAt(base, x, y);
                        if (k <= 0)
                            continue;
                        // смешиваем с учётом прозрачности обеих точек
                        const float ao = d[x].a + (a[x].a - d[x].a) * k;
                        if (ao <= 0) { d[x] = {}; continue; }
                        const float wd = d[x].a * (1 - k), wa = a[x].a * k;
                        d[x] = {(d[x].r * wd + a[x].r * wa) / ao, (d[x].g * wd + a[x].g * wa) / ao,
                                (d[x].b * wd + a[x].b * wa) / ao, ao};
                    }
                }
            }
            skip();
            continue;
        }

        Band buf(dst.y0, dst.rows, dst.w);
        content(base, buf);
        // Обтравка: верхние слои красят только там, где есть нижний
        for (size_t c = i + 1; c < j; ++c) {
            const Layer &cl = layers[c];
            if (!cl.visible || cl.opacity <= 0)
                continue;
            const quint32 cs = seedOf(cl);
            if (cl.kind == Layer::Kind::Adjustment) {
                // корректирующий слой с обтравкой: перекрашивает только слой, по которому обтравлен
                const Adjust::Applier fix(cl.adjust);
                for (int y = dst.y0; y < dst.y0 + dst.rows; ++y) {
                    Px *d = buf.row(y);
                    for (int x = 0; x < dst.w; ++x) {
                        if (d[x].a <= 0)
                            continue;
                        const float k = cl.opacity * maskAt(cl, x, y);
                        if (k <= 0)
                            continue;
                        const Blend::Rgb c = fix.apply({d[x].r, d[x].g, d[x].b});
                        overClipped(d[x], {c.r, c.g, c.b, k}, cl.blend, x, y, cs);
                    }
                }
                continue;
            }
            Band cb(dst.y0, dst.rows, dst.w);
            content(cl, cb);
            for (int y = dst.y0; y < dst.y0 + dst.rows; ++y) {
                Px *d = buf.row(y);
                const Px *s = cb.row(y);
                for (int x = 0; x < dst.w; ++x) {
                    Px p = s[x];
                    p.a *= cl.opacity * maskAt(cl, x, y);
                    overClipped(d[x], p, cl.blend, x, y, cs);
                }
            }
        }
        for (int y = dst.y0; y < dst.y0 + dst.rows; ++y) {
            Px *d = dst.row(y);
            const Px *s = buf.row(y);
            for (int x = 0; x < dst.w; ++x) {
                Px p = s[x];
                if (p.a <= 0)
                    continue;
                p.a *= base.opacity * maskAt(base, x, y);
                over(d[x], p, base.blend, x, y, seed);
            }
        }
        skip();
    }
}

}

namespace Compositor {

quint32 seedOf(const Layer &layer) {
    quint32 h = 2166136261u; // FNV-1a по буквам имени слоя: результат не зависит от компьютера и версии Qt
    for (const QChar c : layer.id) {
        h = (h ^ c.unicode()) * 16777619u;
    }
    return h * 2654435761u + 1;
}

QImage flatten(const std::vector<Layer> &source, QSize page, QColor background, int threads) {
    // слои с эффектами раскладываются на обычные слои: буквы, обводка, тень…
    // сначала трансформации (слой становится обычным слоем с готовой картинкой), потом эффекты — от готовой формы
    const bool moved = Transform::anyTransforms(source);
    const std::vector<Layer> placed = moved ? Transform::resolveAll(source) : std::vector<Layer>();
    const std::vector<Layer> &base = moved ? placed : source;
    const bool fx = Effects::anyEffects(base);
    const std::vector<Layer> expanded = fx ? Effects::expandAll(base) : std::vector<Layer>();
    const std::vector<Layer> &layers = fx ? expanded : base;
    QImage out(page, QImage::Format_RGBA8888);
    if (out.isNull())
        return out;
    const int w = page.width(), h = page.height();
    if (threads <= 0)
        threads = qMax(1, QThread::idealThreadCount());
    const int bandRows = qMax(16, (h + threads * 4 - 1) / (threads * 4)); // полосы помельче — потоки заняты ровнее
    QList<int> starts;
    for (int y = 0; y < h; y += bandRows)
        starts << y;
    const Px bg{float(background.redF()), float(background.greenF()), float(background.blueF()), float(background.alphaF())};
    uchar *bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    auto work = [&](int y0) {
        Band band(y0, qMin(bandRows, h - y0), w);
        if (bg.a > 0)
            std::fill(band.px.begin(), band.px.end(), bg);
        renderList(layers, band);
        for (int y = y0; y < y0 + band.rows; ++y) {
            uchar *d = bits + stride * y;
            const Px *s = band.row(y);
            for (int x = 0; x < w; ++x, d += 4) {
                const float a = s[x].a;
                d[0] = uchar(Blend::clamp01(s[x].r) * 255.0f + 0.5f);
                d[1] = uchar(Blend::clamp01(s[x].g) * 255.0f + 0.5f);
                d[2] = uchar(Blend::clamp01(s[x].b) * 255.0f + 0.5f);
                d[3] = uchar(Blend::clamp01(a) * 255.0f + 0.5f);
                if (d[3] == 0)
                    d[0] = d[1] = d[2] = 0;
            }
        }
    };
    if (threads == 1 || starts.size() == 1)
        for (int y0 : std::as_const(starts))
            work(y0);
    else
        QtConcurrent::blockingMap(starts, work);
    return out;
}

}
