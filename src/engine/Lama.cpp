#include "Lama.h"
#include "Ml.h"
#include <QMutex>
#include <algorithm>
#include <cmath>
#include <memory>

using namespace CvLike;

namespace Lama {

QString modelRel() { return QStringLiteral("lama/lama_fp32.onnx"); }

// ---------------------------------------------------------------- операции как в OpenCV

namespace {
inline uint8_t sat8(double v) { return uint8_t(std::clamp(std::lrint(v), 0L, 255L)); }
inline int reflect101(int i, int n) {
    if (n == 1)
        return 0;
    while (i < 0 || i >= n)
        i = i < 0 ? -i : 2 * n - 2 - i;
    return i;
}
// Коэффициенты кубической интерполяции OpenCV (A = −0,75)
inline void cubicCoeffs(double x, double c[4]) {
    const double A = -0.75;
    c[0] = ((A * (x + 1) - 5 * A) * (x + 1) + 8 * A) * (x + 1) - 4 * A;
    c[1] = ((A + 2) * x - (A + 3)) * x * x + 1;
    c[2] = ((A + 2) * (1 - x) - (A + 3)) * (1 - x) * (1 - x) + 1;
    c[3] = 1 - c[0] - c[1] - c[2];
}
}

Rgb resizeRgb(const Rgb &src, int w, int h, bool area) {
    Rgb out{w, h, std::vector<uint8_t>(size_t(w) * h * 3)};
    if (area) {     // по каналам — та же площадь, что у серой картинки
        for (int k = 0; k < 3; ++k) {
            Gray g(src.w, src.h);
            for (size_t i = 0; i < g.px.size(); ++i)
                g.px[i] = src.px[i * 3 + size_t(k)];
            const Gray r = resizeArea(g, w, h);
            for (size_t i = 0; i < r.px.size(); ++i)
                out.px[i * 3 + size_t(k)] = r.px[i];
        }
        return out;
    }
    // кубическая: по строкам, потом по столбцам; точка (x + 0,5)·масштаб − 0,5, за краем — крайняя точка
    const double fx = double(src.w) / w, fy = double(src.h) / h;
    std::vector<int> xi(size_t(w) * 4), yi(size_t(h) * 4);
    std::vector<double> xc(size_t(w) * 4), yc(size_t(h) * 4);
    for (int x = 0; x < w; ++x) {
        const double s = (x + 0.5) * fx - 0.5;
        const int s0 = int(std::floor(s));
        cubicCoeffs(s - s0, &xc[size_t(x) * 4]);
        for (int k = 0; k < 4; ++k)
            xi[size_t(x) * 4 + size_t(k)] = std::clamp(s0 - 1 + k, 0, src.w - 1);
    }
    for (int y = 0; y < h; ++y) {
        const double s = (y + 0.5) * fy - 0.5;
        const int s0 = int(std::floor(s));
        cubicCoeffs(s - s0, &yc[size_t(y) * 4]);
        for (int k = 0; k < 4; ++k)
            yi[size_t(y) * 4 + size_t(k)] = std::clamp(s0 - 1 + k, 0, src.h - 1);
    }
    std::vector<double> rows(size_t(w) * src.h * 3);
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                double v = 0;
                for (int k = 0; k < 4; ++k)
                    v += xc[size_t(x) * 4 + size_t(k)] * src.at(xi[size_t(x) * 4 + size_t(k)], y)[c];
                rows[(size_t(y) * w + x) * 3 + size_t(c)] = v;
            }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                double v = 0;
                for (int k = 0; k < 4; ++k)
                    v += yc[size_t(y) * 4 + size_t(k)] * rows[(size_t(yi[size_t(y) * 4 + size_t(k)]) * w + x) * 3 + size_t(c)];
                out.at(x, y)[c] = sat8(v);
            }
    return out;
}

Gray resizeLinear(const Gray &src, int w, int h) {
    const double fx = double(src.w) / w, fy = double(src.h) / h;
    Gray out(w, h);
    for (int y = 0; y < h; ++y) {
        double sy = (y + 0.5) * fy - 0.5;
        int y0 = int(std::floor(sy));
        double ay = sy - y0;
        if (y0 < 0) { y0 = 0; ay = 0; }
        if (y0 >= src.h - 1) { y0 = src.h - 1; ay = 0; }
        const int y1 = std::min(y0 + 1, src.h - 1);
        for (int x = 0; x < w; ++x) {
            double sx = (x + 0.5) * fx - 0.5;
            int x0 = int(std::floor(sx));
            double ax = sx - x0;
            if (x0 < 0) { x0 = 0; ax = 0; }
            if (x0 >= src.w - 1) { x0 = src.w - 1; ax = 0; }
            const int x1 = std::min(x0 + 1, src.w - 1);
            const double v = (src.at(x0, y0) * (1 - ax) + src.at(x1, y0) * ax) * (1 - ay) + (src.at(x0, y1) * (1 - ax) + src.at(x1, y1) * ax) * ay;
            out.at(x, y) = sat8(v);
        }
    }
    return out;
}

std::vector<float> gaussian(const std::vector<float> &v, int w, int h, double sigma) {
    // ядро как getGaussianKernel для float: размер round(sigma · 4 · 2 + 1) | 1
    const int ks = (int(std::lrint(sigma * 4 * 2 + 1)) | 1), r = ks / 2;
    std::vector<double> k(static_cast<size_t>(ks));
    double sum = 0;
    for (int i = 0; i < ks; ++i) {
        const double x = i - r;
        k[size_t(i)] = std::exp(-x * x / (2 * sigma * sigma));
        sum += k[size_t(i)];
    }
    for (double &x : k)
        x /= sum;
    // Складываем целыми строками (порядок слагаемых у каждой точки тот же, итог бит в бит): компилятор считает по
    // несколько точек сразу, а края отражены заранее
    std::vector<float> tmp(v.size()), out(v.size());
    std::vector<double> pad(size_t(w) + 2 * size_t(r)), acc(static_cast<size_t>(w));
    for (int y = 0; y < h; ++y) {
        const float *row = &v[size_t(y) * w];
        for (int x = -r; x < w + r; ++x)
            pad[size_t(x + r)] = row[reflect101(x, w)];
        std::fill(acc.begin(), acc.end(), 0.0);
        for (int i = 0; i < ks; ++i) {
            const double kv = k[size_t(i)], *p = &pad[size_t(i)];
            double *a = acc.data();
            for (int x = 0; x < w; ++x)
                a[x] += kv * p[x];
        }
        for (int x = 0; x < w; ++x)
            tmp[size_t(y) * w + x] = float(acc[size_t(x)]);
    }
    for (int y = 0; y < h; ++y) {
        std::fill(acc.begin(), acc.end(), 0.0);
        for (int i = 0; i < ks; ++i) {
            const double kv = k[size_t(i)];
            const float *p = &tmp[size_t(reflect101(y + i - r, h)) * w];
            double *a = acc.data();
            for (int x = 0; x < w; ++x)
                a[x] += kv * p[x];
        }
        for (int x = 0; x < w; ++x)
            out[size_t(y) * w + x] = float(acc[size_t(x)]);
    }
    return out;
}

// ---------------------------------------------------------------- сеть

namespace {
QMutex g_mu;
std::unique_ptr<Ml::Model> g_model;
QString g_path;

// Один прогон сети: картинка 512 × 512 и дыра. Под дырой сеть ничего видеть не должна: иначе она «дорисовывает»
// те же буквы обратно.
bool run(const QString &path, const Rgb &small, const Gray &hole, std::vector<float> &res, QString *error) {
    QMutexLocker lock(&g_mu);
    if (!g_model || g_path != path) {
        g_model = std::make_unique<Ml::Model>(path, QStringLiteral("Умная заливка LaMa"));
        g_path = path;
    }
    if (!g_model->ok()) {
        if (error)
            *error = g_model->error();
        g_model.reset();
        return false;
    }
    const int N = kNet;
    Ml::Tensor image = Ml::Tensor::floats({1, 3, N, N}), mask = Ml::Tensor::floats({1, 1, N, N});
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            const size_t i = size_t(y) * N + x;
            const bool hl = hole.px[i] != 0;
            mask.f[i] = hl ? 1.0f : 0.0f;
            for (int c = 0; c < 3; ++c)
                image.f[size_t(c) * N * N + i] = hl ? 0.0f : float(small.at(x, y)[c]) / 255.0f;
        }
    std::vector<Ml::Tensor> in;
    const QStringList names = g_model->inputNames();
    if (!names.isEmpty() && names.first().contains(QLatin1String("mask"), Qt::CaseInsensitive))
        in = {mask, image};             // порядок входов: картинка, маска
    else
        in = {image, mask};
    const std::vector<Ml::Tensor> out = g_model->run(in);
    if (out.empty() || out[0].f.size() != size_t(3) * N * N) {
        if (error)
            *error = g_model->error().isEmpty() ? QStringLiteral("сеть не дала картинку") : g_model->error();
        return false;
    }
    res = out[0].f;
    return true;
}

inline float normRow3(float a, float b, float c) {
    float s = a * a;
    s = s + b * b;
    s = s + c * c;
    return std::sqrt(s);
}

// Кусок rect (x0, y0, x1, y1): дорисовать точки todo в frame
bool fillRect(const QString &path, Rgb &frame, const Gray &todo, int x0, int y0, int x1, int y1, QString *error) {
    const int fw = frame.w, fh = frame.h;
    const int rw = x1 - x0, rh = y1 - y0;
    const bool wide = rw >= rh;
    const int longSide = wide ? rw : rh;
    const int count = std::min(4, std::max(1, int(std::ceil(longSide / 400.0))));     // длинную полосу делим на части
    const int lap = count > 1 ? std::min(48, longSide / (count * 3)) : 0;
    std::vector<float> total(size_t(rw) * rh * 3, 0.0f), weights(size_t(rw) * rh, 0.0f);
    const Rgb src = frame;
    const int N = kNet;
    for (int i = 0; i < count; ++i) {
        int a = longSide * i / count, b = longSide * (i + 1) / count;
        a = std::max(0, a - lap / 2);
        b = std::min(longSide, b + (lap + 1) / 2);
        const int tx0 = wide ? x0 + a : x0, tx1 = wide ? x0 + b : x1, ty0 = wide ? y0 : y0 + a, ty1 = wide ? y1 : y0 + b;
        bool any = false;
        for (int y = ty0; y < ty1 && !any; ++y)
            for (int x = tx0; x < tx1; ++x)
                if (todo.at(x, y)) {
                    any = true;
                    break;
                }
        if (!any)
            continue;
        const int side = std::max(tx1 - tx0, ty1 - ty0);
        const int ctx = int(std::max(side * 1.6, side + 96.0));          // сеть должна видеть рисунок вокруг дыры
        const int cw = std::min(fw, ctx), ch = std::min(fh, ctx);
        auto floorDiv = [](int p, int q) { return p >= 0 ? p / q : -((-p + q - 1) / q); };
        const int cx0 = std::clamp(floorDiv(tx0 + tx1 - cw, 2), 0, fw - cw);
        const int cy0 = std::clamp(floorDiv(ty0 + ty1 - ch, 2), 0, fh - ch);
        Rgb crop{cw, ch, std::vector<uint8_t>(size_t(cw) * ch * 3)};
        Gray th(cw, ch);
        for (int y = 0; y < ch; ++y) {
            std::copy_n(src.at(cx0, cy0 + y), size_t(cw) * 3, crop.at(0, y));
            for (int x = 0; x < cw; ++x)
                th.at(x, y) = todo.at(cx0 + x, cy0 + y) ? 255 : 0;
        }
        const Rgb small = resizeRgb(crop, N, N, std::max(cw, ch) > N);
        Gray sh = resizeLinear(th, N, N);
        for (uint8_t &v : sh.px)
            v = v > 8;
        sh = dilate(sh, rect(3, 3));
        std::vector<float> net;
        if (!run(path, small, sh, net, error))
            return false;
        float mx = 0;
        for (float v : net)
            mx = std::max(mx, v);
        const float k255 = mx <= 1.5f ? 255.0f : 1.0f;      // некоторые сборки модели отдают 0…1, а не 0…255
        std::vector<float> filled(size_t(N) * N * 3);
        for (int c = 0; c < 3; ++c)
            for (int p = 0; p < N * N; ++p)
                filled[size_t(p) * 3 + size_t(c)] = float(std::clamp(std::nearbyint(double(net[size_t(c) * N * N + size_t(p)] * k255)), 0.0, 255.0));
        // сеть слегка сдвигает оттенок — смотрим ошибку вокруг дыры и плавно протягиваем поправку внутрь
        std::vector<float> known(size_t(N) * N);
        for (size_t p = 0; p < known.size(); ++p)
            known[p] = sh.px[p] ? 0.0f : 1.0f;
        std::vector<float> weight = gaussian(known, N, N, 16.0);
        for (float &v : weight)
            v = std::max(v, 1e-4f);
        for (int c = 0; c < 3; ++c) {
            std::vector<float> err(size_t(N) * N);
            for (size_t p = 0; p < err.size(); ++p)
                err[p] = (float(small.px[p * 3 + size_t(c)]) - filled[p * 3 + size_t(c)]) * known[p];
            const std::vector<float> be = gaussian(err, N, N, 16.0);
            for (size_t p = 0; p < err.size(); ++p)
                filled[p * 3 + size_t(c)] += be[p] / weight[p];
        }
        Rgb f8{N, N, std::vector<uint8_t>(size_t(N) * N * 3)};
        for (size_t p = 0; p < f8.px.size(); ++p)
            f8.px[p] = sat8(filled[p]);
        const Rgb result = resizeRgb(f8, cw, ch, false);
        // мягкий переход между частями полосы
        const int len = b - a;
        std::vector<float> ramp(static_cast<size_t>(len), 1.0f);
        if (lap && a > 0)
            for (int q = 0; q < lap && q < len; ++q)
                ramp[size_t(q)] = (q + 0.5f) / lap;
        if (lap && b < longSide)
            for (int q = 0; q < lap && q < len; ++q)
                ramp[size_t(len - lap + q)] = std::min(ramp[size_t(len - lap + q)], (lap - 1 - q + 0.5f) / lap);
        for (int y = ty0; y < ty1; ++y)
            for (int x = tx0; x < tx1; ++x) {
                const float wgt = ramp[size_t(wide ? x - tx0 : y - ty0)];
                const uint8_t *p = result.at(x - cx0, y - cy0);
                const size_t o = size_t(y - y0) * rw + (x - x0);
                for (int c = 0; c < 3; ++c)
                    total[o * 3 + size_t(c)] += float(p[c]) * wgt;
                weights[o] += wgt;
            }
    }
    Gray holeR(rw, rh);
    for (int y = 0; y < rh; ++y)
        for (int x = 0; x < rw; ++x) {
            holeR.at(x, y) = todo.at(x0 + x, y0 + y) ? 1 : 0;
            const size_t o = size_t(y) * rw + x;
            if (holeR.at(x, y) && weights[o] > 0)
                for (int c = 0; c < 3; ++c)
                    frame.at(x0 + x, y0 + y)[c] = sat8(double(total[o * 3 + size_t(c)] / weights[o]));
        }
    // Ровный фон вокруг (пузырь, плашка): сеть даёт почти тот же цвет, но с еле заметными «призраками» букв —
    // точки, близкие к цвету фона, делаем ровно цветом фона
    const Gray around = dilate(holeR, rect(9, 9));
    std::vector<const uint8_t *> ring;
    for (int y = 0; y < rh; ++y)
        for (int x = 0; x < rw; ++x)
            if (around.at(x, y) && !holeR.at(x, y))
                ring.push_back(frame.at(x0 + x, y0 + y));
    if (ring.size() > 30) {
        float med[3];
        for (int c = 0; c < 3; ++c) {
            std::vector<float> v;
            v.reserve(ring.size());
            for (const uint8_t *p : ring)
                v.push_back(p[c]);
            const size_t m = v.size() / 2;
            std::nth_element(v.begin(), v.begin() + m, v.end());
            float hi = v[m];
            if (v.size() % 2 == 0)
                hi = (hi + *std::max_element(v.begin(), v.begin() + m)) / 2.0f;
            med[c] = hi;
        }
        double spread = 0;
        for (const uint8_t *p : ring)
            spread += normRow3(p[0] - med[0], p[1] - med[1], p[2] - med[2]);
        if (spread / double(ring.size()) < 8)
            for (int y = 0; y < rh; ++y)
                for (int x = 0; x < rw; ++x) {
                    const size_t o = size_t(y) * rw + x;
                    uint8_t *p = frame.at(x0 + x, y0 + y);
                    if (holeR.at(x, y) && weights[o] > 0 && normRow3(p[0] - med[0], p[1] - med[1], p[2] - med[2]) < 24)
                        for (int c = 0; c < 3; ++c)
                            p[c] = uint8_t(med[c]);
                }
    }
    return true;
}
}

Rgb fill(const QString &modelPath, const Rgb &img, const Gray &hole, QString *error) {
    Rgb out = img;
    if (!hole.any())
        return out;
    // отдельные места дыры (рядом лежащие — вместе) — каждое своим куском
    std::vector<int> lab;
    std::vector<Stat> st;
    const int n = connectedComponents(dilate(hole, rect(15, 15)), 8, lab, &st);
    for (int k = 1; k < n; ++k) {
        Gray part(hole.w, hole.h);
        bool any = false;
        for (size_t i = 0; i < part.px.size(); ++i)
            if (hole.px[i] && lab[i] == k) {
                part.px[i] = 1;
                any = true;
            }
        if (!any)
            continue;
        const Stat &s = st[size_t(k)];
        if (!fillRect(modelPath, out, part, s.left, s.top, s.left + s.width, s.top + s.height, error))
            return Rgb{};
    }
    return out;
}

void unload() {
    QMutexLocker lock(&g_mu);
    g_model.reset();
}

QString deviceName() {
    QMutexLocker lock(&g_mu);
    return g_model ? g_model->deviceName() : QString();
}

}
