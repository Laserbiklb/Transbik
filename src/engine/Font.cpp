#include "Font.h"
#include <QFile>
#include <QMutex>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_SIZES_H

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
