#include "Sam.h"
#include "Ml.h"
#include <QDir>
#include <QMutex>
#include <QMutexLocker>
#include <algorithm>
#include <cmath>
#include <memory>

namespace Sam {

QString encoderRel() { return QStringLiteral("sam2/onnx/vision_encoder.onnx"); }
QString decoderRel() { return QStringLiteral("sam2/onnx/prompt_encoder_mask_decoder.onnx"); }

namespace {
// Коэффициенты линейного уменьшения/увеличения как у OpenCV: точка (x + 0,5)·масштаб − 0,5, за краем — крайняя точка
struct Lin { int i0, i1; float a0, a1; };
std::vector<Lin> linear(int src, int dst) {
    std::vector<Lin> out(static_cast<size_t>(dst));
    const double scale = double(src) / dst;
    for (int d = 0; d < dst; ++d) {
        float f = float((d + 0.5) * scale - 0.5);
        int s = int(std::floor(f));
        f -= float(s);
        if (s < 0) {
            f = 0;
            s = 0;
        }
        if (s >= src - 1) {
            f = 0;
            s = src - 1;
        }
        out[size_t(d)] = {s, std::min(s + 1, src - 1), 1.0f - f, f};
    }
    return out;
}
}

Rgb resizeLinearRgb(const Rgb &src, int w, int h) {
    // 8 бит, как у OpenCV: коэффициенты в целых (× 2048), сумма по строке, потом по столбцу, округление
    constexpr int kScale = 2048;
    const std::vector<Lin> xs = linear(src.w, w), ys = linear(src.h, h);
    std::vector<int> xa(size_t(w) * 2), ya(size_t(h) * 2);
    for (int x = 0; x < w; ++x) {
        xa[size_t(x) * 2] = int(std::lrint(xs[size_t(x)].a0 * kScale));
        xa[size_t(x) * 2 + 1] = int(std::lrint(xs[size_t(x)].a1 * kScale));
    }
    for (int y = 0; y < h; ++y) {
        ya[size_t(y) * 2] = int(std::lrint(ys[size_t(y)].a0 * kScale));
        ya[size_t(y) * 2 + 1] = int(std::lrint(ys[size_t(y)].a1 * kScale));
    }
    std::vector<int> rows(size_t(w) * src.h * 3);
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t *p0 = src.at(xs[size_t(x)].i0, y), *p1 = src.at(xs[size_t(x)].i1, y);
            for (int c = 0; c < 3; ++c)
                rows[(size_t(y) * w + x) * 3 + c] = p0[c] * xa[size_t(x) * 2] + p1[c] * xa[size_t(x) * 2 + 1];
        }
    Rgb out{w, h, std::vector<uint8_t>(size_t(w) * h * 3)};
    for (int y = 0; y < h; ++y) {
        const int *r0 = &rows[size_t(ys[size_t(y)].i0) * w * 3], *r1 = &rows[size_t(ys[size_t(y)].i1) * w * 3];
        const int b0 = ya[size_t(y) * 2], b1 = ya[size_t(y) * 2 + 1];
        uint8_t *o = &out.px[size_t(y) * w * 3];
        for (int k = 0; k < w * 3; ++k)
            o[k] = uint8_t(std::clamp((int((int64_t(r0[k]) * b0 + int64_t(r1[k]) * b1 + (1 << 21)) >> 22)), 0, 255));
    }
    return out;
}

std::vector<float> resizeLinearF(const std::vector<float> &src, int sw, int sh, int w, int h) {
    const std::vector<Lin> xs = linear(sw, w), ys = linear(sh, h);
    std::vector<float> rows(size_t(w) * sh), out(size_t(w) * h);
    for (int y = 0; y < sh; ++y)
        for (int x = 0; x < w; ++x) {
            const Lin &l = xs[size_t(x)];
            rows[size_t(y) * w + x] = src[size_t(y) * sw + l.i0] * l.a0 + src[size_t(y) * sw + l.i1] * l.a1;
        }
    for (int y = 0; y < h; ++y) {
        const Lin &l = ys[size_t(y)];
        for (int x = 0; x < w; ++x)
            out[size_t(y) * w + x] = rows[size_t(l.i0) * w + x] * l.a0 + rows[size_t(l.i1) * w + x] * l.a1;
    }
    return out;
}

// ---------------------------------------------------------------- сеть

namespace {
QMutex g_mu;
std::unique_ptr<Ml::Model> g_enc, g_dec;
QString g_dir;

bool load(const QString &dir, QString *error) {
    if (g_enc && g_dec && g_dir == dir)
        return true;
    g_enc = std::make_unique<Ml::Model>(QDir(dir).filePath(encoderRel()), QStringLiteral("«По объекту» SAM: картинка"));
    g_dec = std::make_unique<Ml::Model>(QDir(dir).filePath(decoderRel()), QStringLiteral("«По объекту» SAM: контур"));
    g_dir = dir;
    if (!g_enc->ok() || !g_dec->ok()) {
        if (error)
            *error = !g_enc->ok() ? g_enc->error() : g_dec->error();
        g_enc.reset();
        g_dec.reset();
        return false;
    }
    return true;
}
}

Gray segment(const QString &modelsDir, const Rgb &img, const QRectF &box, QRect *where, QString *error) {
    const int W = img.w, H = img.h;
    const double x0 = std::max(0.0, box.x()), y0 = std::max(0.0, box.y());
    const double x1 = std::min(double(W), box.x() + box.width()), y1 = std::min(double(H), box.y() + box.height());
    if (where)
        *where = {};
    if (x1 - x0 < 4 || y1 - y0 < 4)
        return {};
    // кусок вокруг рамки, квадратный: сеть видит объект и немного фона
    const double side = std::max(x1 - x0, y1 - y0) * 1.5 + 32;
    const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    const int cx0 = int(std::max(0.0, std::min(W - std::min(double(W), side), cx - side / 2)));
    const int cy0 = int(std::max(0.0, std::min(H - std::min(double(H), side), cy - side / 2)));
    const int cx1 = int(std::min(double(W), cx0 + side)), cy1 = int(std::min(double(H), cy0 + side));
    const int cw = cx1 - cx0, ch = cy1 - cy0;
    Rgb crop{cw, ch, std::vector<uint8_t>(size_t(cw) * ch * 3)};
    for (int y = 0; y < ch; ++y)
        std::copy_n(img.at(cx0, cy0 + y), size_t(cw) * 3, &crop.px[size_t(y) * cw * 3]);
    const Rgb image = resizeLinearRgb(crop, kSide, kSide);
    const float mean[3] = {0.485f, 0.456f, 0.406f}, stdv[3] = {0.229f, 0.224f, 0.225f};
    Ml::Tensor pixels = Ml::Tensor::floats({1, 3, kSide, kSide});
    const size_t plane = size_t(kSide) * kSide;
    for (size_t i = 0; i < plane; ++i)
        for (int c = 0; c < 3; ++c)
            pixels.f[size_t(c) * plane + i] = (float(image.px[i * 3 + c]) / 255.0f - mean[c]) / stdv[c];
    const float sx = float(kSide) / cw, sy = float(kSide) / ch;
    Ml::Tensor boxes = Ml::Tensor::floats({1, 1, 4});
    boxes.f = {float(x0 - cx0) * sx, float(y0 - cy0) * sy, float(x1 - cx0) * sx, float(y1 - cy0) * sy};

    std::vector<float> low;     // маска сети 256 × 256 (больше 0 — объект)
    int lw = 0, lh = 0;
    {
        QMutexLocker lock(&g_mu);
        if (!load(modelsDir, error))
            return {};
        const std::vector<Ml::Tensor> emb = g_enc->run({pixels});
        if (emb.size() < 3) {
            if (error)
                *error = g_enc->error().isEmpty() ? QStringLiteral("сеть не разобрала картинку") : g_enc->error();
            return {};
        }
        // входы декодера — по именам: точек нет (только рамка)
        std::vector<Ml::Tensor> in;
        for (const QString &n : g_dec->inputNames()) {
            if (n == QLatin1String("input_points"))
                in.push_back(Ml::Tensor::floats({1, 1, 0, 2}));
            else if (n == QLatin1String("input_labels"))
                in.push_back(Ml::Tensor::ints({1, 1, 0}, {}));
            else if (n == QLatin1String("input_boxes"))
                in.push_back(boxes);
            else if (n.startsWith(QLatin1String("image_embeddings.")))
                in.push_back(emb[size_t(std::clamp(n.mid(17).toInt(), 0, 2))]);
            else {
                if (error)
                    *error = QStringLiteral("у модели незнакомый вход «%1»").arg(n);
                return {};
            }
        }
        const std::vector<Ml::Tensor> out = g_dec->run(in);
        const QStringList names = g_dec->outputNames();
        const int iouAt = int(names.indexOf(QStringLiteral("iou_scores"))), maskAt = int(names.indexOf(QStringLiteral("pred_masks")));
        if (iouAt < 0 || maskAt < 0 || out.size() <= size_t(std::max(iouAt, maskAt)) || out[size_t(maskAt)].shape.size() != 5) {
            if (error)
                *error = g_dec->error().isEmpty() ? QStringLiteral("сеть не дала контур") : g_dec->error();
            return {};
        }
        const Ml::Tensor &iou = out[size_t(iouAt)], &masks = out[size_t(maskAt)];
        const int n = int(masks.shape[2]);
        lh = int(masks.shape[3]);
        lw = int(masks.shape[4]);
        int best = 0;
        for (int k = 1; k < n && size_t(k) < iou.f.size(); ++k)
            if (iou.f[size_t(k)] > iou.f[size_t(best)])
                best = k;
        const size_t one = size_t(lw) * lh;
        low.assign(masks.f.begin() + std::ptrdiff_t(best * one), masks.f.begin() + std::ptrdiff_t((best + 1) * one));
    }
    const std::vector<float> big = resizeLinearF(low, lw, lh, cw, ch);
    // только внутри рамки (с маленьким запасом): соседние предметы не трогаем
    const int g = 3;
    const int kx0 = int(std::max(0.0, x0 - g)), ky0 = int(std::max(0.0, y0 - g));
    const int kx1 = int(std::min(double(W), x1 + g)), ky1 = int(std::min(double(H), y1 + g));
    const int rx0 = std::max(kx0, cx0), ry0 = std::max(ky0, cy0), rx1 = std::min(kx1, cx1), ry1 = std::min(ky1, cy1);
    if (rx1 <= rx0 || ry1 <= ry0)
        return {};
    Gray m(rx1 - rx0, ry1 - ry0);
    size_t count = 0;
    for (int y = ry0; y < ry1; ++y)
        for (int x = rx0; x < rx1; ++x)
            if (big[size_t(y - cy0) * cw + (x - cx0)] > 0)
                m.at(x - rx0, y - ry0) = 1, ++count;
    if (count < 16)
        return {};
    if (where)
        *where = QRect(rx0, ry0, m.w, m.h);
    return m;
}

void unload() {
    QMutexLocker lock(&g_mu);
    g_enc.reset();
    g_dec.reset();
}

QString deviceName() {
    QMutexLocker lock(&g_mu);
    return g_enc ? g_enc->deviceName() : QString();
}

}
