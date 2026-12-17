#include "Watermark.h"
#include "Compositor.h"
#include "Font.h"
#include "Transform.h"
#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace Watermark {
namespace {

const QColor kInk(255, 255, 255);     // буквы
const QColor kOutline(20, 20, 20);    // обводка: белое с тёмной обводкой читается на любом фоне
const int kMaxLines = 8;

QString cleanText(const QString &text) {
    QStringList lines = QString(text).remove(QLatin1Char('\r')).split(QLatin1Char('\n'));
    for (QString &l : lines)
        l = l.trimmed();
    while (!lines.isEmpty() && lines.first().isEmpty())
        lines.removeFirst();
    while (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    return lines.mid(0, kMaxLines).join(QLatin1Char('\n'));
}

bool leftSide(Corner c) { return c == Corner::BottomLeft || c == Corner::TopLeft; }
bool rightSide(Corner c) { return c == Corner::BottomRight || c == Corner::TopRight; }
bool topSide(Corner c) { return c == Corner::TopLeft || c == Corner::TopRight || c == Corner::TopCenter; }

// Ширина, от которой считается размер знака: ширина страницы, а у длинной ленты (выше двух ширин) —
// не больше трёх четвертей высоты, то есть не больше, чем у обычной страницы
int baseOf(QSize page) {
    return page.height() > page.width() * 2 ? std::min(page.width(), int(page.height() * 0.75)) : page.width();
}

// Надпись: белые буквы с тёмной обводкой, строки выровнены по углу
QImage textMark(const QString &text, int px, Corner corner, int spacing, const QString &fontPath) {
    const std::shared_ptr<FontFace> font = fontAt(fontPath, px);
    if (!font)
        return {};
    const QStringList lines = text.split(QLatin1Char('\n'));
    const int stroke = std::max(1, px / 10);
    // От базовой линии до базовой линии: высота строки (от верха высоких букв до низа хвостов, с обводкой сверху
    // и снизу) плюс промежуток «Между строками» в % высоты букв. Высота строки меряется по одному и тому же набору
    // букв, а не по самой строке — так расстояние между строками не зависит от того, какие в них буквы.
    const QRect tall = font->bbox(QStringLiteral("ЁЙДЩЦрдуHbdfghkjlpqy"));
    const double step = tall.height() + 2.0 * stroke + px * spacing / 100.0;
    // рамка каждой строки от её базовой линии — по настоящим краям нарисованного (буквы с обводкой):
    // рамка шрифта начинается с отступа буквы, и строки с разной первой буквой встали бы неровно
    QList<QRect> boxes;
    double widest = 0;
    for (const QString &l : lines) {
        QRect b;
        if (!l.isEmpty()) {
            const FontFace::TextMask m = font->mask(l, stroke, QStringLiteral("ls"));
            int x0 = m.image.width(), x1 = -1, y0 = m.image.height(), y1 = -1;
            for (int y = 0; y < m.image.height(); ++y) {
                const uchar *row = m.image.constScanLine(y);
                for (int x = 0; x < m.image.width(); ++x)
                    if (row[x]) {
                        x0 = std::min(x0, x); x1 = std::max(x1, x);
                        y0 = std::min(y0, y); y1 = std::max(y1, y);
                    }
            }
            if (x1 >= 0)
                b = QRect(m.offsetX + x0, m.offsetY + y0, x1 - x0 + 1, y1 - y0 + 1);
        }
        boxes << b;
        widest = std::max(widest, double(b.width()));
    }
    // строки по вертикали: базовая линия первой — в 0, дальше через step; общая рамка
    int top = 0, bottom = 0;
    bool any = false;
    for (int i = 0; i < lines.size(); ++i) {
        if (boxes[i].isNull())
            continue;
        const int base = int(std::lround(i * step));
        top = any ? std::min(top, base + boxes[i].top()) : base + boxes[i].top();
        bottom = any ? std::max(bottom, base + boxes[i].bottom() + 1) : base + boxes[i].bottom() + 1;
        any = true;
    }
    if (!any)
        return {};
    const int pad = 2;
    const int W = int(std::ceil(widest)) + pad * 2, H = bottom - top + pad * 2;
    QImage im(W, H, QImage::Format_RGBA8888);
    im.fill(Qt::transparent);
    for (int pass = 0; pass < 2; ++pass) { // сначала обводка, поверх — сами буквы
        for (int i = 0; i < lines.size(); ++i) {
            if (boxes[i].isNull())
                continue;
            const QRect &b = boxes[i];
            // строка ставится так, чтобы её рамка встала к нужному краю общей рамки (или по центру)
            double left;
            if (leftSide(corner))
                left = pad;
            else if (rightSide(corner))
                left = W - pad - b.width();
            else
                left = (W - b.width()) / 2.0;
            const QPointF at(std::round(left - b.left()), double(pad - top + int(std::lround(i * step))));
            if (pass == 0)
                drawText(im, at, lines[i], *font, kOutline, QStringLiteral("ls"), stroke);
            else
                drawText(im, at, lines[i], *font, kInk, QStringLiteral("ls"), 0);
        }
    }
    return im;
}

// Картинка, уменьшенная или увеличенная до размера w × h тем же расчётом, что трансформация слоёв
QImage resized(const QImage &image, int w, int h) {
    if (image.width() == w && image.height() == h)
        return image.convertToFormat(QImage::Format_RGBA8888);
    Transform::Params p;
    p.matrix = QTransform::fromScale(double(w) / image.width(), double(h) / image.height());
    const Transform::Result r = Transform::apply(image, p);
    if (r.image.isNull())
        return {};
    // ровно w × h от левого верхнего угла (край в одну точку мог выйти наружу или срезаться как пустой)
    QImage out(w, h, QImage::Format_RGBA8888);
    out.fill(Qt::transparent);
    QPainter g(&out);
    g.setCompositionMode(QPainter::CompositionMode_Source);
    g.drawImage(r.offset, r.image);
    g.end();
    return out;
}

}

Settings normalized(const Settings &s) {
    Settings c = s;
    c.size = std::clamp(c.size, 3, 60);
    c.opacity = std::clamp(c.opacity, 5, 100);
    c.margin = std::clamp(c.margin, 0, 15);
    c.spacing = std::clamp(c.spacing, -30, 200);
    c.text = cleanText(c.text);
    return c;
}

bool active(const Settings &settings) {
    const Settings s = normalized(settings);
    if (!s.on)
        return false;
    if (s.kind == Kind::Image)
        return !s.logo.isNull();
    return !s.text.isEmpty() && !usedFont(s).isEmpty();
}

QString usedFont(const Settings &settings) {
    for (const QString &path : {settings.fontPath, settings.defaultFontPath})
        if (!path.isEmpty() && fontAt(path, 32))
            return path;
    return {};
}

bool fontMissing(const Settings &settings) {
    return !settings.fontPath.isEmpty() && !fontAt(settings.fontPath, 32);
}

QByteArray fingerprint(const Settings &settings) {
    const Settings s = normalized(settings);
    if (!active(s))
        return {};
    QByteArray data;
    QDataStream st(&data, QIODevice::WriteOnly);
    st << qint32(s.kind) << qint32(s.corner) << qint32(s.size) << qint32(s.opacity) << qint32(s.margin);
    if (s.kind == Kind::Text) {
        st << s.text << qint32(s.spacing) << usedFont(s); // каким шрифтом на деле: пропал свой — знак другой
    } else {
        // сам логотип по точкам: поменяли картинку — меняется и отпечаток
        const QImage logo = s.logo.convertToFormat(QImage::Format_RGBA8888);
        st << qint32(logo.width()) << qint32(logo.height());
        QCryptographicHash h(QCryptographicHash::Sha1);
        for (int y = 0; y < logo.height(); ++y)
            h.addData(QByteArrayView(reinterpret_cast<const char *>(logo.constScanLine(y)), logo.width() * 4));
        st << h.result();
    }
    return QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex().left(16);
}

Layer layer(QSize page, const Settings &settings) {
    Layer l;
    l.id = QStringLiteral("watermark");
    l.name = QStringLiteral("Водяной знак");
    l.role = QStringLiteral("watermark");
    const Settings s = normalized(settings);
    if (!active(s) || page.isEmpty())
        return l;
    const int W = page.width(), H = page.height();
    const int base = baseOf(page);
    QImage mark;
    if (s.kind == Kind::Image) {
        const int width = std::max(8, int(base * s.size / 100.0));
        const int height = std::max(1, int(std::lround(double(s.logo.height()) * width / s.logo.width())));
        mark = resized(s.logo, width, height);
    } else {
        const int px = std::max(8, int(std::lround(base * s.size / 400.0)));
        mark = textMark(s.text, px, s.corner, s.spacing, usedFont(s));
    }
    if (mark.isNull())
        return l;
    // не больше страницы: иначе уменьшается до 95% того, что влезает
    if (mark.width() > W || mark.height() > H) {
        const double k = std::min(double(W) / mark.width(), double(H) / mark.height()) * 0.95;
        mark = resized(mark, std::max(1, int(mark.width() * k)), std::max(1, int(mark.height() * k)));
    }
    const int m = int(std::min(W, H) * s.margin / 100.0);
    const int x = leftSide(s.corner) ? m : rightSide(s.corner) ? W - mark.width() - m : (W - mark.width()) / 2;
    const int y = topSide(s.corner) ? m : H - mark.height() - m;
    l.image = mark;
    l.pos = QPoint(x, y);
    l.opacity = float(s.opacity / 100.0);
    return l;
}

std::vector<Layer> withWatermark(const std::vector<Layer> &layers, QSize page, const Settings &settings) {
    std::vector<Layer> out = layers;
    Layer mark = layer(page, settings);
    if (!mark.image.isNull())
        out.push_back(std::move(mark));
    return out;
}

QImage apply(const QImage &page, const Settings &settings) {
    const Layer mark = layer(page.size(), settings);
    if (mark.image.isNull())
        return page;
    Layer base;
    base.id = QStringLiteral("page");
    base.image = page.convertToFormat(QImage::Format_RGBA8888);
    QImage out = Compositor::flatten({base, mark}, page.size());
    // формат и прозрачность — как у пришедшей картинки (непрозрачная страница остаётся непрозрачной)
    if (!page.hasAlphaChannel())
        out = out.convertToFormat(QImage::Format_RGB888);
    return out;
}

QImage preview(const QImage &page, const Settings &settings, int width) {
    QImage src = page.isNull() ? QImage() : page.convertToFormat(QImage::Format_RGBA8888);
    if (src.isNull()) {
        src = QImage(1000, 1400, QImage::Format_RGBA8888);
        src.fill(QColor(200, 200, 200));
    }
    // знак ставится на страницу настоящего размера, потом всё вместе уменьшается — так видно, каким он будет
    QImage marked = apply(src, settings).convertToFormat(QImage::Format_RGBA8888);
    const int w = std::max(16, width);
    int h = std::max(1, int(std::lround(double(marked.height()) * w / marked.width())));
    const int maxH = int(std::lround(w * 620.0 / 360.0));
    if (h > maxH) { // длинная лента — только верх
        marked = marked.copy(0, 0, marked.width(), int(std::lround(double(maxH) * marked.width() / w)));
        h = maxH;
    }
    return resized(marked, w, h);
}

QImage previewZoom(const QImage &page, const Settings &settings, QSize box) {
    QImage src = page.isNull() ? QImage() : page.convertToFormat(QImage::Format_RGBA8888);
    if (src.isNull()) {
        src = QImage(1000, 1400, QImage::Format_RGBA8888);
        src.fill(QColor(200, 200, 200));
    }
    const Layer mark = layer(src.size(), settings);
    if (mark.image.isNull())
        return {};
    const QImage marked = apply(src, settings);
    const int pad = std::max(30, int(0.15 * std::max(mark.image.width(), mark.image.height())));
    const QRect area = QRect(mark.pos, mark.image.size()).adjusted(-pad, -pad, pad, pad).intersected(src.rect());
    QImage crop = marked.copy(area).convertToFormat(QImage::Format_RGBA8888);
    const double k = std::min({1.0, double(box.width()) / crop.width(), double(box.height()) / crop.height()});
    if (k < 1.0)
        crop = resized(crop, std::max(1, int(crop.width() * k)), std::max(1, int(crop.height() * k)));
    return crop;
}

}
