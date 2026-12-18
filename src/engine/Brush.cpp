#include "Brush.h"
#include "Lama.h"
#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace Brush {

QJsonObject Stroke::toJson() const {
    QJsonObject o{{"t", t}, {"r", r}};
    if (!pts.isEmpty()) {
        QJsonArray a;
        for (const QPointF &p : pts)
            a << QJsonArray{std::round(p.x() * 10) / 10, std::round(p.y() * 10) / 10};
        o["pts"] = a;
    }
    if (!obj.empty()) {
        // маска «По объекту» — битами по строкам в своей рамке
        QByteArray bits((obj.w * obj.h + 7) / 8, 0);
        for (int k = 0; k < obj.w * obj.h; ++k)
            if (obj.px[size_t(k)])
                bits[k / 8] = char(uint8_t(bits[k / 8]) | (0x80 >> (k % 8)));
        o["obj"] = QJsonObject{{"x", objAt.x()}, {"y", objAt.y()}, {"w", obj.w}, {"h", obj.h}, {"bits", QString::fromLatin1(bits.toBase64())}};
        o["grow"] = grow;
    }
    if (!poly.isEmpty()) {
        QJsonArray ps;
        for (const QPolygonF &pg : poly) {
            QJsonArray a;
            for (const QPointF &p : pg)
                a << QJsonArray{std::round(p.x() * 10) / 10, std::round(p.y() * 10) / 10};
            ps << a;
        }
        o["poly"] = ps;
        o["grow"] = grow;
    }
    return o;
}

Stroke Stroke::fromJson(const QJsonObject &o) {
    Stroke s;
    s.t = o["t"].toString();
    s.r = o["r"].toDouble(12);
    for (const QJsonValue &v : o["pts"].toArray())
        s.pts << QPointF(v.toArray()[0].toDouble(), v.toArray()[1].toDouble());
    for (const QJsonValue &pv : o["poly"].toArray()) {
        QPolygonF pg;
        for (const QJsonValue &v : pv.toArray())
            pg << QPointF(v.toArray()[0].toDouble(), v.toArray()[1].toDouble());
        s.poly << pg;
    }
    if (o.contains("obj")) {
        const QJsonObject m = o["obj"].toObject();
        const int w = m["w"].toInt(), h = m["h"].toInt();
        const QByteArray bits = QByteArray::fromBase64(m["bits"].toString().toLatin1());
        if (w > 0 && h > 0 && bits.size() >= (w * h + 7) / 8) {
            s.obj = Gray(w, h);
            s.objAt = QPoint(m["x"].toInt(), m["y"].toInt());
            for (int k = 0; k < w * h; ++k)
                s.obj.px[size_t(k)] = (uint8_t(bits[k / 8]) >> (7 - k % 8)) & 1;
        }
    }
    s.grow = o["grow"].toInt();
    return s;
}

Gray mask(int W, int H, const Stroke &s, QRect *box) {
    Gray m(W, H);
    int x0 = W, y0 = H, x1 = 0, y1 = 0;
    auto mark = [&](int x, int y) {
        m.at(x, y) = 1;
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    };
    if (!s.obj.empty()) {
        // «По объекту»: маска нейросети, расширенная на grow (захватить сглаженный край букв)
        const int g = std::max(0, s.grow);
        Gray f(s.obj.w + 2 * g, s.obj.h + 2 * g);
        for (int y = 0; y < s.obj.h; ++y)
            for (int x = 0; x < s.obj.w; ++x)
                f.at(x + g, y + g) = s.obj.at(x, y);
        if (g > 0)
            f = CvLike::dilate(f, CvLike::rect(2 * g + 1, 2 * g + 1));
        for (int y = 0; y < f.h; ++y)
            for (int x = 0; x < f.w; ++x) {
                const int X = s.objAt.x() - g + x, Y = s.objAt.y() - g + y;
                if (f.at(x, y) && X >= 0 && Y >= 0 && X < W && Y < H)
                    mark(X, Y);
            }
    } else if (!s.poly.isEmpty()) {
        // «По объекту»: контур заливается (без сглаживания) и расширяется на grow
        QImage img(W, H, QImage::Format_Grayscale8);
        img.fill(0);
        {
            QPainter p(&img);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            QPainterPath path;
            path.setFillRule(Qt::WindingFill);
            for (const QPolygonF &pg : s.poly)
                if (pg.size() >= 3)
                    path.addPolygon(pg.translated(0.5, 0.5));   // точка (x, y) — центр клетки
            p.drawPath(path);
        }
        Gray f(W, H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                f.at(x, y) = img.constScanLine(y)[x] > 127;
        if (s.grow > 0)
            f = CvLike::dilate(f, CvLike::rect(2 * s.grow + 1, 2 * s.grow + 1));
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (f.at(x, y))
                    mark(x, y);
    } else if (!s.pts.isEmpty()) {
        // мазок: всё, что не дальше радиуса от ломаной (круглые концы и повороты)
        const double r = std::clamp(s.r, 0.5, 400.0), r2 = r * r;
        for (int k = 0; k < s.pts.size(); ++k) {
            const QPointF a = s.pts[k], b = k + 1 < s.pts.size() ? s.pts[k + 1] : a;
            const int bx0 = std::max(0, int(std::floor(std::min(a.x(), b.x()) - r))), bx1 = std::min(W - 1, int(std::ceil(std::max(a.x(), b.x()) + r)));
            const int by0 = std::max(0, int(std::floor(std::min(a.y(), b.y()) - r))), by1 = std::min(H - 1, int(std::ceil(std::max(a.y(), b.y()) + r)));
            const double dx = b.x() - a.x(), dy = b.y() - a.y(), len2 = dx * dx + dy * dy;
            for (int y = by0; y <= by1; ++y)
                for (int x = bx0; x <= bx1; ++x) {
                    if (m.at(x, y))
                        continue;
                    double t = len2 > 0 ? ((x - a.x()) * dx + (y - a.y()) * dy) / len2 : 0;
                    t = std::clamp(t, 0.0, 1.0);
                    const double ex = a.x() + t * dx - x, ey = a.y() + t * dy - y;
                    if (ex * ex + ey * ey <= r2)
                        mark(x, y);
                }
        }
    }
    if (x0 >= x1) {
        if (box)
            *box = {};
        return m;
    }
    if (box) {
        const int pad = 16;
        *box = QRect(QPoint(std::max(0, x0 - pad), std::max(0, y0 - pad)), QPoint(std::min(W, x1 + pad) - 1, std::min(H, y1 + pad) - 1));
    }
    return m;
}

void apply(Rgb &bg, const Rgb &orig, const Stroke &s, const Fill &smart) {
    QRect box;
    const Gray m = mask(bg.w, bg.h, s, &box);
    if (box.isEmpty())
        return;
    const int bx = box.x(), by = box.y(), bw = box.width(), bh = box.height();
    const Gray mm = m.crop(bx, by, bw, bh);
    if (s.t == QLatin1String("orig")) {
        // мягкий край (размытие σ = 1), но вся середина мазка — точно оригинал
        std::vector<float> v(mm.px.cbegin(), mm.px.cend());
        const std::vector<float> soft = Lama::gaussian(v, bw, bh, 1.0);
        const Gray core = CvLike::erode(mm, CvLike::rect(3, 3));
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) {
                const size_t i = size_t(y) * bw + x;
                const float a = std::max(soft[i], float(core.px[i]));
                if (a <= 0.0f)
                    continue;
                uint8_t *o = bg.at(bx + x, by + y);
                const uint8_t *q = orig.at(bx + x, by + y);
                for (int c = 0; c < 3; ++c)
                    o[c] = uint8_t(std::clamp(float(o[c]) * (1 - a) + float(q[c]) * a, 0.0f, 255.0f));
            }
        return;
    }
    if (smart && smart(bg, m, box))
        return;
    // без умной заливки — по соседним точкам, как cv2.inpaint(…, 5, INPAINT_TELEA) в рамке мазка
    Rgb crop;
    crop.w = bw;
    crop.h = bh;
    crop.px.resize(size_t(bw) * bh * 3);
    for (int y = 0; y < bh; ++y)
        std::copy_n(bg.at(bx, by + y), size_t(bw) * 3, &crop.px[size_t(y) * bw * 3]);
    const Rgb res = CvLike::inpaintTelea(crop, mm, 5);
    for (int y = 0; y < bh; ++y)
        std::copy_n(&res.px[size_t(y) * bw * 3], size_t(bw) * 3, bg.at(bx, by + y));
}

}
