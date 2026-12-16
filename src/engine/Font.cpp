#include "Font.h"
#include <QFile>
#include <QMutex>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_SIZES_H
#include FT_STROKER_H
#include FT_BITMAP_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <climits>
#include <vector>
#include <cmath>
#include <cstring>

namespace {
// Округление 26.6 → точки, как макрос PIXEL в Pillow
inline long pixel(long x) { return ((x + 32) & -64) >> 6; }

FT_Library library() {
    static FT_Library lib = nullptr;
    if (!lib)
        FT_Init_FreeType(&lib);
    return lib;
}
QMutex g_ft; // FreeType-шрифт нельзя трогать из двух потоков сразу
}

struct FontFace::Impl {
    FT_Face face = nullptr;
    QByteArray data; // файл шрифта целиком: путь с русскими буквами на Windows FreeType сам не откроет
    bool kerning = false;
};

FontFace::~FontFace() {
    QMutexLocker lock(&g_ft);
    if (d && d->face)
        FT_Done_Face(d->face);
}

std::shared_ptr<FontFace> FontFace::load(const QString &path, int size, QString *error) {
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return std::shared_ptr<FontFace>();
    };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("Не удалось открыть шрифт «%1»").arg(path));
    std::shared_ptr<FontFace> font(new FontFace);
    font->d = std::make_unique<Impl>();
    font->d->data = f.readAll();
    font->m_path = path;
    font->m_size = size;
    QMutexLocker lock(&g_ft);
    if (FT_New_Memory_Face(library(), reinterpret_cast<const FT_Byte *>(font->d->data.constData()), FT_Long(font->d->data.size()), 0, &font->d->face))
        return fail(QStringLiteral("Файл «%1» — не шрифт").arg(path));
    // Размер задаётся как в Pillow: «настоящая» высота size точек
    FT_Size_RequestRec req;
    req.type = FT_SIZE_REQUEST_TYPE_NOMINAL;
    req.width = FT_Long(size) * 64;
    req.height = FT_Long(size) * 64;
    req.horiResolution = 0;
    req.vertResolution = 0;
    if (FT_Request_Size(font->d->face, &req))
        return fail(QStringLiteral("Шрифт «%1» не поддерживает размер %2").arg(path).arg(size));
    font->d->kerning = FT_HAS_KERNING(font->d->face);
    return font;
}

bool FontFace::hasGlyph(char32_t ch) const {
    QMutexLocker lock(&g_ft);
    return FT_Get_Char_Index(d->face, ch) != 0;
}

bool FontFace::draws(char32_t ch) const {
    if (QChar::isSpace(ch))
        return true;
    if (!hasGlyph(ch))
        return false;
    // знак в шрифте числится, но пустой (нулевой ширины) — старый код считал, что его нет
    return bbox(QString::fromUcs4(&ch, 1)).width() > 0;
}

namespace {
struct Glyph {
    FT_UInt index;
    long advance; // 26.6
};
// Раскладка «basic» из Pillow: буква за буквой, ширина — metrics.horiAdvance со сглаживанием по сетке,
// кернинг из таблицы шрифта прибавляется к предыдущей букве (в Pillow — уже округлённым до точек числом).
QList<Glyph> layoutBasic(FT_Face face, bool kerning, const QString &text) {
    QList<Glyph> out;
    FT_UInt last = 0;
    const QList<uint> ucs = text.toUcs4();
    for (uint ch : ucs) {
        Glyph g{FT_Get_Char_Index(face, ch), 0};
        if (FT_Load_Glyph(face, g.index, FT_LOAD_DEFAULT))
            return {};
        if (kerning && last && g.index && !out.isEmpty()) {
            FT_Vector delta;
            if (!FT_Get_Kerning(face, last, g.index, FT_KERNING_DEFAULT, &delta))
                out.last().advance += pixel(delta.x);
        }
        g.advance = face->glyph->metrics.horiAdvance;
        last = g.index;
        out << g;
    }
    return out;
}
}

double FontFace::length(const QString &text) const {
    if (text.isEmpty())
        return 0;
    QMutexLocker lock(&g_ft);
    const auto it = m_lengths.constFind(text);
    if (it != m_lengths.constEnd())
        return *it;
    long sum = 0;
    for (const Glyph &g : layoutBasic(d->face, d->kerning, text))
        sum += g.advance;
    const double v = double(sum) / 64.0;
    if (m_lengths.size() > 50000)
        m_lengths.clear();
    m_lengths.insert(text, v);
    return v;
}

QRect FontFace::bbox(const QString &text) const {
    QMutexLocker lock(&g_ft);
    long position = 0;
    long xMin = 0, xMax = 0, yMin = 0, yMax = 0;
    for (const Glyph &g : layoutBasic(d->face, d->kerning, text)) {
        const long px = pixel(position);
        position += g.advance;
        xMax = qMax(xMax, pixel(position));
        if (FT_Load_Glyph(d->face, g.index, FT_LOAD_DEFAULT))
            continue;
        FT_Glyph glyph;
        if (FT_Get_Glyph(d->face->glyph, &glyph))
            continue;
        FT_BBox box;
        FT_Glyph_Get_CBox(glyph, FT_GLYPH_BBOX_PIXELS, &box);
        xMax = qMax(xMax, long(box.xMax + px));
        xMin = qMin(xMin, long(box.xMin + px));
        yMax = qMax(yMax, long(box.yMax));
        yMin = qMin(yMin, long(box.yMin));
        FT_Done_Glyph(glyph);
    }
    // от базовой линии: верх — минус yMax, низ — минус yMin
    return QRect(QPoint(int(xMin), int(-yMax)), QPoint(int(xMax) - 1, int(-yMin) - 1));
}

FontFace::TextMask FontFace::mask(const QString &text, double stroke, const QString &anchorIn, double startX, double startY) const {
    QMutexLocker lock(&g_ft);
    TextMask out;
    FT_Face face = d->face;
    const QList<Glyph> glyphs = layoutBasic(face, d->kerning, text);
    FT_Int32 loadFlags = stroke != 0 ? FT_LOAD_NO_BITMAP : FT_LOAD_DEFAULT;
    // --- рамка текста и точка привязки (bounding_box_and_anchors) ---
    long position = 0, xMin = 0, xMax = 0, yMin = 0, yMax = 0;
    for (const Glyph &g : glyphs) {
        const long px = pixel(position);
        position += g.advance;
        xMax = qMax(xMax, pixel(position));
        if (FT_Load_Glyph(face, g.index, loadFlags))
            return out;
        FT_Glyph glyph;
        if (FT_Get_Glyph(face->glyph, &glyph))
            return out;
        FT_BBox box;
        FT_Glyph_Get_CBox(glyph, FT_GLYPH_BBOX_PIXELS, &box);
        xMax = qMax(xMax, long(box.xMax + px));
        xMin = qMin(xMin, long(box.xMin + px));
        yMax = qMax(yMax, long(box.yMax));
        yMin = qMin(yMin, long(box.yMin));
        FT_Done_Glyph(glyph);
    }
    const QString anchor = anchorIn.size() == 2 ? anchorIn : QStringLiteral("la");
    long xAnchor = 0, yAnchor = 0;
    if (!glyphs.isEmpty()) {
        const char ax = anchor[0].toLatin1(), ay = anchor[1].toLatin1();
        xAnchor = ax == 'm' ? pixel(position / 2) : ax == 'r' ? pixel(position) : 0;
        const long asc = face->size->metrics.ascender, desc = face->size->metrics.descender;
        yAnchor = ay == 'a' ? pixel(asc) : ay == 't' ? yMax : ay == 'm' ? pixel((asc + desc) / 2) : ay == 'b' ? yMin : ay == 'd' ? pixel(desc) : 0;
    }
    qint64 width = xMax - xMin, height = yMax - yMin;
    double xOffset = double(-xAnchor + xMin), yOffset = double(yAnchor - yMax);
    width += qint64(std::ceil(stroke * 2 + startX));
    height += qint64(std::ceil(stroke * 2 + startY));
    out.offsetX = int(std::round(xOffset - stroke));
    out.offsetY = int(std::round(yOffset - stroke));
    out.image = QImage(int(qMax<qint64>(0, width)), int(qMax<qint64>(0, height)), QImage::Format_Grayscale8);
    if (glyphs.isEmpty() || width <= 0 || height <= 0)
        return out;
    out.image.fill(0);
    FT_Stroker stroker = nullptr;
    if (stroke != 0) {
        if (FT_Stroker_New(library(), &stroker))
            return out;
        FT_Stroker_Set(stroker, FT_Fixed(std::round(stroke * 64)), FT_STROKER_LINECAP_ROUND, FT_STROKER_LINEJOIN_ROUND, 0);
    }
    // --- где на самом деле лежат точки букв: левый край и верх ---
    long x = 0, bxMin = 0, byMax = 0;
    for (const Glyph &g : glyphs) {
        const long px = pixel(x);
        if (FT_Load_Glyph(face, g.index, loadFlags | FT_LOAD_RENDER)) {
            if (stroker)
                FT_Stroker_Done(stroker);
            return out;
        }
        byMax = qMax(byMax, long(face->glyph->bitmap_top));
        bxMin = qMin(bxMin, long(face->glyph->bitmap_left + px));
        x += g.advance;
    }
    x = long(std::round((double(-bxMin) + stroke + startX) * 64));
    const long y = long(std::round((double(-byMax) + (-stroke) - startY) * 64));
    if (!stroker)
        loadFlags |= FT_LOAD_RENDER;
    const int W = out.image.width(), H = out.image.height();
    for (const Glyph &g : glyphs) {
        const long px = pixel(x), py = pixel(y);
        if (FT_Load_Glyph(face, g.index, loadFlags))
            break;
        FT_Glyph glyph = nullptr;
        FT_Bitmap bitmap;
        long xx, yy;
        if (stroker) {
            if (FT_Get_Glyph(face->glyph, &glyph))
                break;
            FT_Vector origin{0, 0};
            if (FT_Glyph_StrokeBorder(&glyph, stroker, 0, 1) || FT_Glyph_To_Bitmap(&glyph, FT_RENDER_MODE_NORMAL, &origin, 1)) {
                FT_Done_Glyph(glyph);
                break;
            }
            const FT_BitmapGlyph bg = FT_BitmapGlyph(glyph);
            bitmap = bg->bitmap;
            xx = px + bg->left;
            yy = -(py + bg->top);
        } else {
            bitmap = face->glyph->bitmap;
            xx = px + face->glyph->bitmap_left;
            yy = -(py + face->glyph->bitmap_top);
        }
        if (bitmap.buffer && bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
            long x0 = 0, x1 = long(bitmap.width);
            if (xx < 0)
                x0 = -xx;
            if (xx + x1 > W)
                x1 = W - xx;
            const unsigned char *source = bitmap.buffer;
            for (unsigned int by = 0; by < bitmap.rows; ++by, ++yy, source += bitmap.pitch) {
                if (yy < 0 || yy >= H)
                    continue;
                uchar *target = out.image.scanLine(int(yy)) + xx;
                for (long k = x0; k < x1; ++k) {
                    const unsigned int a = source[k];
                    if (a > 0) {
                        // буквы и обводки соседних букв накладываются друг на друга как полупрозрачные
                        unsigned int tmp = target[k] * (255 - a) + 128;
                        const unsigned int v = a + (((tmp >> 8) + tmp) >> 8);
                        target[k] = target[k] > 0 ? uchar(v < 256 ? v : 255) : uchar(a);
                    }
                }
            }
        }
        if (glyph)
            FT_Done_Glyph(glyph);
        x += g.advance;
    }
    if (stroker)
        FT_Stroker_Done(stroker);
    return out;
}

FontFace::TextMask FontFace::maskRotated(const QString &text, double angle, double stroke, double startX, double startY, double shear, double grow, double soft,
                                         bool outline) const {
    // Ровно четверть оборота (90°, 180°, 270°): обычная прямая строка, повёрнутая перестановкой точек, — это без потерь
    // и буквы остаются подогнанными под точки экрана, как в прямом тексте
    const double quarters = angle / 90.0;
    if (shear == 0 && grow == 0 && soft == 0 && !outline && std::abs(quarters - std::round(quarters)) < 1e-4) {
        TextMask m = mask(text, stroke, QStringLiteral("ls"), 0, 0);
        const int turns = ((int(std::lround(quarters)) % 4) + 4) % 4;
        for (int t = 0; t < turns && !m.image.isNull(); ++t) {
            // против часовой стрелки: точка (x, y) от привязки переходит в (y, −x)
            TextMask r;
            const int w = m.image.width(), h = m.image.height();
            r.image = QImage(h, w, QImage::Format_Grayscale8);
            for (int y = 0; y < h; ++y) {
                const uchar *src = m.image.constScanLine(y);
                for (int x = 0; x < w; ++x)
                    r.image.scanLine(w - 1 - x)[y] = src[x];
            }
            r.offsetX = m.offsetY;
            r.offsetY = -(m.offsetX + w - 1);
            m = r;
        }
        return m;
    }
    QMutexLocker lock(&g_ft);
    TextMask out;
    FT_Face face = d->face;
    const QList<Glyph> glyphs = layoutBasic(face, d->kerning, text);
    if (glyphs.isEmpty())
        return out;
    const double rad = angle * 3.14159265358979323846 / 180.0, co = std::cos(rad), si = std::sin(rad);
    FT_Matrix matrix;
    matrix.xx = FT_Fixed(std::lround(co * 65536.0));
    // поворот, а перед ним наклон букв вправо (x += shear · y)
    matrix.xy = FT_Fixed(std::lround((co * shear - si) * 65536.0));
    matrix.yx = FT_Fixed(std::lround(si * 65536.0));
    matrix.yy = FT_Fixed(std::lround((si * shear + co) * 65536.0));
    FT_Stroker stroker = nullptr;
    if (stroke != 0) {
        if (FT_Stroker_New(library(), &stroker))
            return out;
        FT_Stroker_Set(stroker, FT_Fixed(std::round(stroke * 64)), FT_STROKER_LINECAP_ROUND, FT_STROKER_LINEJOIN_ROUND, 0);
    }
    struct Bit { QImage image; long left, top; };
    std::vector<Bit> bits;
    long pen = 0, xMin = LONG_MAX, yMin = LONG_MAX, xMax = LONG_MIN, yMax = LONG_MIN;
    for (const Glyph &g : glyphs) {
        // контур без подгонки под точки экрана: подгонка рассчитана на прямую строку и на повёрнутой искажает буквы
        FT_Glyph glyph = nullptr;
        if (!FT_Load_Glyph(face, g.index, FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING) && !FT_Get_Glyph(face->glyph, &glyph)) {
            bool ok = glyph->format == FT_GLYPH_FORMAT_OUTLINE;
            // сдвиг края: контур «полнеет» или «худеет» на grow с каждой стороны
            if (ok && grow != 0)
                FT_Outline_Embolden(&FT_OutlineGlyph(glyph)->outline, FT_Pos(std::lround(grow * 2.0 * 64.0)));
            if (ok && stroker)
                ok = !FT_Glyph_StrokeBorder(&glyph, stroker, 0, 1);
            if (ok) {
                FT_Vector delta;
                // FT_Outline_Embolden двигает контур вправо вверх на свою толщину — возвращаем его на место
                delta.x = FT_Pos(std::lround(pen * co + startX * 64.0 - grow * 64.0 * (co - si)));
                delta.y = FT_Pos(std::lround(pen * si - startY * 64.0 - grow * 64.0 * (si + co)));
                ok = !FT_Glyph_Transform(glyph, &matrix, &delta) && !FT_Glyph_To_Bitmap(&glyph, FT_RENDER_MODE_NORMAL, nullptr, 1);
            }
            if (ok) {
                const FT_BitmapGlyph bg = FT_BitmapGlyph(glyph);
                if (bg->bitmap.buffer && bg->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && bg->bitmap.width > 0 && bg->bitmap.rows > 0) {
                    Bit b;
                    b.image = QImage(int(bg->bitmap.width), int(bg->bitmap.rows), QImage::Format_Grayscale8);
                    for (unsigned int y = 0; y < bg->bitmap.rows; ++y)
                        memcpy(b.image.scanLine(int(y)), bg->bitmap.buffer + qsizetype(y) * bg->bitmap.pitch, bg->bitmap.width);
                    b.left = bg->left;
                    b.top = -bg->top;
                    xMin = qMin(xMin, b.left);
                    yMin = qMin(yMin, b.top);
                    xMax = qMax(xMax, b.left + long(bg->bitmap.width));
                    yMax = qMax(yMax, b.top + long(bg->bitmap.rows));
                    bits.push_back(std::move(b));
                }
            }
            if (glyph)
                FT_Done_Glyph(glyph);
        }
        pen += g.advance;
    }
    if (stroker)
        FT_Stroker_Done(stroker);
    if (bits.empty())
        return out;
    out.offsetX = int(xMin);
    out.offsetY = int(yMin);
    out.image = QImage(int(xMax - xMin), int(yMax - yMin), QImage::Format_Grayscale8);
    out.image.fill(0);
    for (const Bit &b : bits)
        for (int y = 0; y < b.image.height(); ++y) {
            const uchar *source = b.image.constScanLine(y);
            uchar *target = out.image.scanLine(int(b.top - yMin) + y) + (b.left - xMin);
            for (int x = 0; x < b.image.width(); ++x) {
                const unsigned int a = source[x];
                if (a > 0) {
                    const unsigned int tmp = target[x] * (255 - a) + 128; // соседние буквы накладываются как полупрозрачные
                    const unsigned int v = a + (((tmp >> 8) + tmp) >> 8);
                    target[x] = target[x] > 0 ? uchar(v < 256 ? v : 255) : uchar(a);
                }
            }
        }
    if (soft > 0.01) {
        // лёгкое размытие края: окно в три точки с весами по колоколу ширины soft
        // веса окна такие, чтобы «ширина» размытия была ровно soft (для окна [w, 1−2w, w] это w = soft² / 2)
        const double wing = std::min(0.25, soft * soft / 2.0), mid = 1.0 - 2.0 * wing;
        const int w = out.image.width() + 2, h = out.image.height() + 2;
        std::vector<float> a(size_t(w) * h, 0.0f), b(size_t(w) * h, 0.0f);
        for (int y = 0; y < h - 2; ++y)
            for (int x = 0; x < w - 2; ++x)
                a[size_t(y + 1) * w + x + 1] = out.image.constScanLine(y)[x];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                b[size_t(y) * w + x] = float(a[size_t(y) * w + x] * mid + ((x > 0 ? a[size_t(y) * w + x - 1] : 0) + (x + 1 < w ? a[size_t(y) * w + x + 1] : 0)) * wing);
        QImage blurred(w, h, QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double v = b[size_t(y) * w + x] * mid + ((y > 0 ? b[size_t(y - 1) * w + x] : 0) + (y + 1 < h ? b[size_t(y + 1) * w + x] : 0)) * wing;
                blurred.scanLine(y)[x] = uchar(std::clamp(int(std::lround(v)), 0, 255));
            }
        out.image = blurred;
        out.offsetX -= 1;
        out.offsetY -= 1;
    }
    return out;
}

void drawText(QImage &img, QPointF at, const QString &text, const FontFace &font, QColor inkColor, const QString &anchor, int stroke, double angle, double shear,
              Smoothing smoothing) {
    Q_ASSERT(img.format() == QImage::Format_RGBA8888);
    double ix, iy;
    const double fx = std::modf(at.x(), &ix), fy = std::modf(at.y(), &iy);
    // сдвиг и смягчение края для каждого вида сглаживания — по образцам из Photoshop
    double grow = 0, soft = 0;
    switch (smoothing) {
    case Smoothing::Sharp: break;
    case Smoothing::Crisp: grow = -0.10; soft = 0.25; break;
    case Smoothing::Strong: grow = 0.05; break;
    case Smoothing::Smooth: grow = -0.10; soft = 0.15; break;
    }
    const bool outline = smoothing != Smoothing::Sharp;
    const FontFace::TextMask m = (angle != 0 || shear != 0 || outline) ? font.maskRotated(text, angle, stroke, fx, fy, shear, grow, soft, outline)
                                                                         : font.mask(text, stroke, anchor, fx, fy);
    if (m.image.isNull() || m.image.width() == 0 || m.image.height() == 0)
        return;
    const int dx = int(ix) + m.offsetX, dy = int(iy) + m.offsetY;
    const uchar ink[4] = {uchar(inkColor.red()), uchar(inkColor.green()), uchar(inkColor.blue()), uchar(inkColor.alpha())};
    for (int y = 0; y < m.image.height(); ++y) {
        const int ty = y + dy;
        if (ty < 0 || ty >= img.height())
            continue;
        const uchar *mask = m.image.constScanLine(y);
        uchar *row = img.scanLine(ty);
        for (int x = 0; x < m.image.width(); ++x) {
            const int tx = x + dx;
            if (tx < 0 || tx >= img.width())
                continue;
            uchar *out = row + tx * 4;
            for (int i = 0; i < 4; ++i) {
                unsigned int cm = mask[x];
                // на пустом месте цвет берётся целиком, а прозрачность — по маске (как fill_mask_L в Pillow)
                if (i != 3 && cm != 0)
                    cm = 255 - (255 - cm) * (1 - (255 - out[3]) / 255);
                const unsigned int tmp = out[i] * (255 - cm) + ink[i] * cm + 128;
                out[i] = uchar(((tmp >> 8) + tmp) >> 8);
            }
        }
    }
}

std::shared_ptr<FontFace> fontAt(const QString &path, int size) {
    static QMutex m;
    static QHash<QString, std::shared_ptr<FontFace>> cache;
    QMutexLocker lock(&m);
    const QString key = path + QLatin1Char('|') + QString::number(size);
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return *it;
    if (cache.size() > 256)
        cache.clear();
    auto f = FontFace::load(path, size);
    cache.insert(key, f);
    return f;
}

double capRatio(const QString &path) {
    static QMutex m;
    static QHash<QString, double> cache;
    {
        QMutexLocker lock(&m);
        auto it = cache.constFind(path);
        if (it != cache.constEnd())
            return *it;
    }
    double v = 0.7;
    if (auto f = fontAt(path, 200)) {
        for (const QString &ch : {QStringLiteral("Н"), QStringLiteral("H"), QStringLiteral("П"), QStringLiteral("A")}) {
            const QRect b = f->bbox(ch);
            if (b.height() > 20) {
                v = b.height() / 200.0;
                break;
            }
        }
    }
    QMutexLocker lock(&m);
    cache.insert(path, v);
    return v;
}

namespace {
FaceInfo readInfo(const QString &path) {
    FaceInfo info;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return info;
    // файл не читаем целиком (в папке шрифтов Windows их сотни): отображаем в память, FreeType возьмёт только заголовки
    const qint64 size = f.size();
    uchar *mapped = size > 0 ? f.map(0, size) : nullptr;
    QByteArray whole;
    if (!mapped)
        whole = f.readAll();
    const FT_Byte *bytes = mapped ? mapped : reinterpret_cast<const FT_Byte *>(whole.constData());
    QMutexLocker lock(&g_ft);
    FT_Face face = nullptr;
    if (FT_New_Memory_Face(library(), bytes, FT_Long(mapped ? size : whole.size()), 0, &face) == 0) {
        info.ok = true;
        info.family = QString::fromUtf8(face->family_name ? face->family_name : "").trimmed().toLower();
        info.bold = face->style_flags & FT_STYLE_FLAG_BOLD;
        info.italic = face->style_flags & FT_STYLE_FLAG_ITALIC;
        if (const auto *os2 = static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2))) {
            info.weight = os2->usWeightClass;
            info.bold = info.bold || info.weight >= 600;
        } else if (info.bold) {
            info.weight = 700;
        }
        FT_Done_Face(face);
    }
    return info;
}
}

FaceInfo faceInfo(const QString &path) {
    static QMutex m;
    static QHash<QString, FaceInfo> cache;
    {
        QMutexLocker lock(&m);
        const auto it = cache.constFind(path);
        if (it != cache.constEnd())
            return *it;
    }
    const FaceInfo info = readInfo(path);
    QMutexLocker lock(&m);
    cache.insert(path, info);
    return info;
}

QString styleSibling(const QString &path, bool bold, bool italic) {
    const FaceInfo own = faceInfo(path);
    if (!own.ok || own.family.isEmpty() || (own.bold == bold && own.italic == italic))
        return {};
    if (own.bold && !bold)
        return {}; // «менее жирного» брата не ищем
    static QMutex m;
    static QHash<QString, QStringList> folders; // папка → файлы шрифтов (по алфавиту, чтобы выбор не зависел от порядка на диске)
    const QString dir = QFileInfo(path).absolutePath();
    QStringList files;
    {
        QMutexLocker lock(&m);
        auto it = folders.constFind(dir);
        if (it == folders.constEnd()) {
            QStringList found;
            for (const QFileInfo &fi : QDir(dir).entryInfoList({QStringLiteral("*.ttf"), QStringLiteral("*.otf"), QStringLiteral("*.ttc")}, QDir::Files, QDir::Name | QDir::IgnoreCase))
                found << fi.absoluteFilePath();
            it = folders.insert(dir, found);
        }
        files = *it;
    }
    QString best;
    int bestWeight = 0;
    for (const QString &file : std::as_const(files)) {
        if (file == QFileInfo(path).absoluteFilePath())
            continue;
        const FaceInfo fi = faceInfo(file);
        if (!fi.ok || fi.family != own.family || fi.bold != bold || fi.italic != italic)
            continue;
        // из нескольких жирных — ближайший к обычному «жирному» (700)
        if (best.isEmpty() || std::abs(fi.weight - 700) < std::abs(bestWeight - 700)) {
            best = file;
            bestWeight = fi.weight;
        }
    }
    return best;
}
