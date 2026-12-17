#include "Numbered.h"
#include <QGlyphRun>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <cmath>

namespace Numbered {

namespace {
const QColor kRed(255, 0, 60);
}

QImage render(const QImage &page0, const QList<Item> &items, const QByteArray &fontData) {
    if (page0.isNull())
        return {};
    QImage img = page0.convertToFormat(QImage::Format_RGB32);
    const double s = std::min(1.0, double(kLongSide) / double(std::max(img.width(), img.height())));
    if (s < 1.0)
        img = img.scaled(std::max(1, int(img.width() * s)), std::max(1, int(img.height() * s)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const int W = img.width(), H = img.height();
    const int fs = std::max(16, int(std::min(W, H) * 0.022));
    const QRawFont font(fontData, fs);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    // рамки — сначала все, номера поверх: плашка не прячется под рамкой соседней фразы
    const double lw = std::max(2, fs / 9);
    for (const Item &it : items) {
        const QRectF r(it.x * s, it.y * s, it.w * s, it.h * s);
        p.setPen(QPen(kRed, lw, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r.adjusted(lw / 2, lw / 2, -lw / 2, -lw / 2)); // линия внутри рамки, как в старом
    }
    for (const Item &it : items) {
        const QString label = QString::number(it.n);
        const QList<quint32> glyphs = font.glyphIndexesForString(label);
        const QList<QPointF> adv = font.advancesForGlyphIndexes(glyphs);
        // настоящие очертания цифр: по ним плашка и середина
        QPainterPath path;
        double pen = 0;
        for (int i = 0; i < glyphs.size(); ++i) {
            path.addPath(font.pathForGlyph(glyphs[i]).translated(pen, 0));
            pen += adv.value(i).x();
        }
        const QRectF tb = path.boundingRect();
        const double tw = tb.width() + fs * 0.5, th = tb.height() + fs * 0.4;
        const double bx = std::max(0.0, std::min(W - tw, it.x * s - tw * 0.5));
        const double by = std::max(0.0, std::min(H - th, it.y * s - th * 0.6));
        const QRectF box(bx, by, tw, th);
        p.setPen(QPen(Qt::white, 2));
        p.setBrush(kRed);
        p.drawRoundedRect(box.adjusted(1, 1, -1, -1), th / 2 - 1, th / 2 - 1);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawPath(path.translated(box.center() - tb.center()));
    }
    p.end();
    return img;
}

} // namespace Numbered
