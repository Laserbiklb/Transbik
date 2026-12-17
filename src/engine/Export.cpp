#include "Export.h"
#include <QBuffer>
#include <QColorSpace>
#include <QImageWriter>
#include <QSaveFile>
#include <QSysInfo>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include <jpeglib.h>
}
#include <webp/encode.h>
#include <webp/mux.h>
#include <libdeflate.h>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace Export {
namespace {
bool hasAlpha(const QImage &img) {
    if (!img.hasAlphaChannel())
        return false;
    // у этих форматов прозрачность — четвёртый байт точки (ARGB32 в памяти: B, G, R, A), смотрим без копии
    const bool direct = img.format() == QImage::Format_RGBA8888 || img.format() == QImage::Format_RGBA8888_Premultiplied ||
                        ((img.format() == QImage::Format_ARGB32 || img.format() == QImage::Format_ARGB32_Premultiplied) && QSysInfo::ByteOrder == QSysInfo::LittleEndian);
    const QImage a = direct ? img : img.convertToFormat(QImage::Format_RGBA8888);
    for (int y = 0; y < a.height(); ++y) {
        const uchar *p = a.constScanLine(y) + 3;
        for (int x = 0; x < a.width(); ++x, p += 4)
            if (*p != 255)
                return true;
    }
    return false;
}

// Непрозрачная картинка тройками R, G, B; прозрачность кладётся на белое
QImage toRgb(const QImage &img) {
    if (!img.hasAlphaChannel())
        return img.convertToFormat(QImage::Format_RGB888);
    const QImage a = img.convertToFormat(QImage::Format_RGBA8888);
    QImage out(a.size(), QImage::Format_RGB888);
    for (int y = 0; y < a.height(); ++y) {
        const uchar *s = a.constScanLine(y);
        uchar *d = out.scanLine(y);
        for (int x = 0; x < a.width(); ++x, s += 4, d += 3) {
            const int al = s[3];
            d[0] = uchar((s[0] * al + 255 * (255 - al) + 127) / 255);
            d[1] = uchar((s[1] * al + 255 * (255 - al) + 127) / 255);
            d[2] = uchar((s[2] * al + 255 * (255 - al) + 127) / 255);
        }
    }
    return out;
}

struct JpegError {
    jpeg_error_mgr base;
    jmp_buf jump;
};
void jpegFail(j_common_ptr c) { longjmp(reinterpret_cast<JpegError *>(c->err)->jump, 1); }
}

QString extension(Format f) { return f == Format::Png ? QStringLiteral("png") : f == Format::Jpg ? QStringLiteral("jpg") : QStringLiteral("webp"); }

namespace {
// --- Свой PNG: те же точки, что у Qt, но сжатие libdeflate (в 2–3 раза быстрее zlib при том же или меньшем весе) ---
void putU32(QByteArray &out, quint32 v) {
    const char b[4] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    out.append(b, 4);
}
void putChunk(QByteArray &out, const char type[4], const char *data, qsizetype n) {
    putU32(out, quint32(n));
    const qsizetype at = out.size();
    out.append(type, 4);
    if (n > 0)
        out.append(data, n);
    putU32(out, quint32(libdeflate_crc32(0, out.constData() + at, size_t(n + 4))));
}
inline int paethPredict(int a, int b, int c) {
    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}
// сумма байтов строки как знаковых чисел по модулю (простые циклы — компилятор считает по 16–32 байта сразу)
unsigned long long rowWeight(const uint8_t *v, size_t n) {
    unsigned long long sum = 0;
    for (size_t i = 0; i < n; ++i) {
        const int x = int8_t(v[i]);
        sum += unsigned(x < 0 ? -x : x);
    }
    return sum;
}
// Пять вариантов фильтра одной строки (0 — без, 1 — левый, 2 — верхний, 3 — среднее, 4 — Paeth), простой способ
void filtersScalar(const uint8_t *cur, const uint8_t *up, size_t from, size_t stride, size_t k, uint8_t *const f[5]) {
    for (size_t i = from; i < stride; ++i) {
        const int x = cur[i], a = i >= k ? cur[i - k] : 0, b = up[i], c = i >= k ? up[i - k] : 0;
        f[0][i] = uint8_t(x);
        f[1][i] = uint8_t(x - a);
        f[2][i] = uint8_t(x - b);
        f[3][i] = uint8_t(x - ((a + b) >> 1));
        f[4][i] = uint8_t(x - paethPredict(a, b, c));
    }
}
#if defined(__SSE2__) || defined(_M_X64)
// То же по 16 байт сразу (SSE2 есть у любого 64-битного процессора x86). Paeth — в 16-битных числах, как у libpng
inline __m128i absDiff16(__m128i x, __m128i y) {
    const __m128i d = _mm_sub_epi16(x, y);
    return _mm_max_epi16(d, _mm_sub_epi16(_mm_setzero_si128(), d));
}
inline __m128i paeth8(__m128i a, __m128i b, __m128i c) { // 8 чисел по 16 бит
    const __m128i pa = absDiff16(b, c), pb = absDiff16(a, c);
    const __m128i pc = absDiff16(_mm_add_epi16(a, b), _mm_add_epi16(c, c));
    // a, если pa <= pb и pa <= pc; иначе b, если pb <= pc; иначе c
    const __m128i useA = _mm_andnot_si128(_mm_or_si128(_mm_cmpgt_epi16(pa, pb), _mm_cmpgt_epi16(pa, pc)), _mm_set1_epi16(-1));
    const __m128i useB = _mm_andnot_si128(_mm_cmpgt_epi16(pb, pc), _mm_set1_epi16(-1));
    const __m128i bc = _mm_or_si128(_mm_and_si128(useB, b), _mm_andnot_si128(useB, c));
    return _mm_or_si128(_mm_and_si128(useA, a), _mm_andnot_si128(useA, bc));
}
void filtersSimd(const uint8_t *cur, const uint8_t *up, size_t stride, size_t k, uint8_t *const f[5]) {
    const size_t start = qMin(k, stride);
    filtersScalar(cur, up, 0, start, k, f);
    const __m128i zero = _mm_setzero_si128(), one = _mm_set1_epi8(1);
    size_t i = start;
    for (; i + 16 <= stride; i += 16) {
        const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cur + i));
        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cur + i - k));
        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i *>(up + i));
        const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i *>(up + i - k));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(f[0] + i), x);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(f[1] + i), _mm_sub_epi8(x, a));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(f[2] + i), _mm_sub_epi8(x, b));
        // среднее вниз: avg_epu8 округляет вверх, вычитаем младший бит (a xor b)
        const __m128i avg = _mm_sub_epi8(_mm_avg_epu8(a, b), _mm_and_si128(_mm_xor_si128(a, b), one));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(f[3] + i), _mm_sub_epi8(x, avg));
        const __m128i lo = paeth8(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero), _mm_unpacklo_epi8(c, zero));
        const __m128i hi = paeth8(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero), _mm_unpackhi_epi8(c, zero));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(f[4] + i), _mm_sub_epi8(x, _mm_packus_epi16(lo, hi)));
    }
    filtersScalar(cur, up, i, stride, k, f);
}
unsigned long long rowWeightSimd(const uint8_t *v, size_t n) {
    __m128i acc = _mm_setzero_si128();
    const __m128i zero = _mm_setzero_si128();
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v + i));
        // |байт как знаковое| = min(x, 256 − x) в беззнаковых
        const __m128i w = _mm_min_epu8(x, _mm_sub_epi8(zero, x));
        acc = _mm_add_epi64(acc, _mm_sad_epu8(w, zero));
    }
    alignas(16) unsigned long long parts[2];
    _mm_store_si128(reinterpret_cast<__m128i *>(parts), acc);
    return parts[0] + parts[1] + rowWeight(v + i, n - i);
}
constexpr bool kSimd = true;
#else
constexpr bool kSimd = false;
#endif
// Фильтр каждой строки — как libpng по умолчанию: из пяти тот, у которого меньше сумма байтов по модулю
std::vector<uint8_t> filterRows(const QImage &img, int bpp, bool simd) {
    const int W = img.width(), H = img.height();
    const size_t stride = size_t(W) * bpp, k = size_t(bpp);
    std::vector<uint8_t> out(size_t(H) * (stride + 1));
    std::vector<uint8_t> zero(stride, 0), buf[5];
    for (auto &v : buf)
        v.resize(stride + 16);
    uint8_t *const f[5] = {buf[0].data(), buf[1].data(), buf[2].data(), buf[3].data(), buf[4].data()};
    simd = simd && kSimd;
    for (int y = 0; y < H; ++y) {
        const uint8_t *cur = img.constScanLine(y), *up = y > 0 ? img.constScanLine(y - 1) : zero.data();
#if defined(__SSE2__) || defined(_M_X64)
        if (simd)
            filtersSimd(cur, up, stride, k, f);
        else
#endif
            filtersScalar(cur, up, 0, stride, k, f);
        int best = 0;
        unsigned long long bestSum = ~0ull;
        for (int t = 0; t < 5; ++t) {
#if defined(__SSE2__) || defined(_M_X64)
            const unsigned long long sum = simd ? rowWeightSimd(f[t], stride) : rowWeight(f[t], stride);
#else
            const unsigned long long sum = rowWeight(f[t], stride);
#endif
            if (sum < bestSum) {
                bestSum = sum;
                best = t;
            }
        }
        uint8_t *o = out.data() + size_t(y) * (stride + 1);
        o[0] = uint8_t(best);
        std::memcpy(o + 1, f[best], stride);
    }
    return out;
}
// Имя профиля в iCCP: латиница 1–79 знаков, как пишет Qt (описание цветового пространства)
QByteArray iccName(const QColorSpace &cs) {
    QByteArray n;
    for (QChar ch : cs.description()) {
        const ushort u = ch.unicode();
        if (u >= 32 && u <= 126 && !(u == ' ' && (n.isEmpty() || n.endsWith(' '))))
            n.append(char(u));
    }
    while (n.endsWith(' '))
        n.chop(1);
    if (n.isEmpty())
        n = "ICC Profile";
    return n.left(79);
}
}

// Сила сжатия PNG (как у zlib 0…9) → уровень libdeflate. Обычная (6) — 7: быстрее Qt и легче (решение Дмитрия
// 17 декабря: «чуть медленнее, но легче»); самая сильная (9) — 9: по скорости, как решил Дмитрий 17 декабря
// (в 2–3 раза быстрее zlib 9, файл примерно на 2% тяжелее; уровень 10 был бы легче, но дольше zlib 9)
int deflateLevelFor(int level) {
    level = qBound(0, level, 9);
    return level == 6 ? 7 : level;
}

QByteArray encodePng(const QImage &page, int level, const Meta &meta) {
    QImage img = hasAlpha(page) ? page.convertToFormat(QImage::Format_RGBA8888) : page.convertToFormat(QImage::Format_RGB888);
    if (img.isNull() || img.width() <= 0 || img.height() <= 0)
        return {};
    const bool alpha = img.format() == QImage::Format_RGBA8888;
    const std::vector<uint8_t> raw = filterRows(img, alpha ? 4 : 3, true);
    libdeflate_compressor *c = libdeflate_alloc_compressor(deflateLevelFor(level));
    if (!c)
        return {};
    QByteArray z(qsizetype(libdeflate_zlib_compress_bound(c, raw.size())), Qt::Uninitialized);
    const size_t zn = libdeflate_zlib_compress(c, raw.data(), raw.size(), z.data(), size_t(z.size()));
    libdeflate_free_compressor(c);
    if (zn == 0)
        return {};
    QByteArray out;
    out.reserve(qsizetype(zn) + 4096);
    out.append("\x89PNG\r\n\x1a\n", 8);
    QByteArray ihdr;
    putU32(ihdr, quint32(img.width()));
    putU32(ihdr, quint32(img.height()));
    ihdr.append(char(8));                 // 8 бит на канал
    ihdr.append(char(alpha ? 6 : 2));     // RGBA или RGB
    ihdr.append(char(0)).append(char(0)).append(char(0));
    putChunk(out, "IHDR", ihdr.constData(), ihdr.size());
    if (meta.colorSpace.isValid()) {
        const QByteArray icc = meta.colorSpace.iccProfile();
        if (!icc.isEmpty()) {
            // профиль сжимается обычным zlib-потоком (как требует PNG)
            libdeflate_compressor *pc = libdeflate_alloc_compressor(9);
            if (pc) {
                QByteArray pz(qsizetype(libdeflate_zlib_compress_bound(pc, size_t(icc.size()))), Qt::Uninitialized);
                const size_t pn = libdeflate_zlib_compress(pc, icc.constData(), size_t(icc.size()), pz.data(), size_t(pz.size()));
                libdeflate_free_compressor(pc);
                if (pn > 0) {
                    QByteArray body = iccName(meta.colorSpace);
                    body.append(char(0)).append(char(0)); // конец имени, способ сжатия 0
                    body.append(pz.constData(), qsizetype(pn));
                    putChunk(out, "iCCP", body.constData(), body.size());
                }
            }
        }
    }
    // плотность точек — как Qt: из картинки (свою задаёт Meta)
    const int dpmX = meta.dotsPerMeterX > 0 && meta.dotsPerMeterY > 0 ? meta.dotsPerMeterX : img.dotsPerMeterX();
    const int dpmY = meta.dotsPerMeterX > 0 && meta.dotsPerMeterY > 0 ? meta.dotsPerMeterY : img.dotsPerMeterY();
    if (dpmX > 0 && dpmY > 0) {
        QByteArray phys;
        putU32(phys, quint32(dpmX));
        putU32(phys, quint32(dpmY));
        phys.append(char(1)); // точек на метр
        putChunk(out, "pHYs", phys.constData(), phys.size());
    }
    // данные кусками по 1 МБ
    const qsizetype part = 1 << 20;
    for (qsizetype at = 0; at < qsizetype(zn); at += part)
        putChunk(out, "IDAT", z.constData() + at, qMin(part, qsizetype(zn) - at));
    putChunk(out, "IEND", nullptr, 0);
    return out;
}

QByteArray detail::pngFilteredRows(const QImage &img, int bpp, bool simd) {
    const std::vector<uint8_t> v = filterRows(img, bpp, simd);
    return QByteArray(reinterpret_cast<const char *>(v.data()), qsizetype(v.size()));
}

QByteArray encodePngQt(const QImage &page, int level, const Meta &meta) {
    QImage img = hasAlpha(page) ? page.convertToFormat(QImage::Format_RGBA8888) : page.convertToFormat(QImage::Format_RGB888);
    if (meta.colorSpace.isValid())
        img.setColorSpace(meta.colorSpace);
    if (meta.dotsPerMeterX > 0 && meta.dotsPerMeterY > 0) {
        img.setDotsPerMeterX(meta.dotsPerMeterX);
        img.setDotsPerMeterY(meta.dotsPerMeterY);
    }
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    QImageWriter w(&buf, "png");
    // Qt: 0…100 → сила сжатия zlib 0…9 (на качество не влияет, PNG всегда без потерь)
    w.setCompression(qBound(0, level, 9) * 100 / 9);
    if (!w.write(img))
        return {};
    return buf.data();
}

QByteArray encodeJpg(const QImage &page, int quality, const Meta &meta) {
    const QImage img = toRgb(page);
    if (img.isNull())
        return {};
    quality = qBound(1, quality, 100);
    jpeg_compress_struct c;
    JpegError err;
    c.err = jpeg_std_error(&err.base);
    err.base.error_exit = jpegFail;
    unsigned char *mem = nullptr;
    unsigned long size = 0;
    if (setjmp(err.jump)) {
        jpeg_destroy_compress(&c);
        if (mem)
            free(mem);
        return {};
    }
    jpeg_create_compress(&c);
    jpeg_mem_dest(&c, &mem, &size);
    c.image_width = JDIMENSION(img.width());
    c.image_height = JDIMENSION(img.height());
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    // Цветность как в Photoshop «Сохранить для Web»: от 51 — полная (цветные буквы и линии не мажутся),
    // ниже — половинная (файл заметно легче)
    const int s = quality >= 51 ? 1 : 2;
    c.comp_info[0].h_samp_factor = s;
    c.comp_info[0].v_samp_factor = s;
    for (int i = 1; i < 3; ++i) {
        c.comp_info[i].h_samp_factor = 1;
        c.comp_info[i].v_samp_factor = 1;
    }
    c.optimize_coding = TRUE;       // таблицы под эту картинку: файл легче при том же качестве
    c.dct_method = JDCT_ISLOW;      // точный расчёт
    jpeg_simple_progression(&c);    // прогрессивный: ещё легче, читается везде
    if (meta.dotsPerMeterX > 0 && meta.dotsPerMeterY > 0) {
        c.density_unit = 2; // точек на сантиметр
        c.X_density = UINT16(qBound(1, int(std::lround(meta.dotsPerMeterX / 100.0)), 65535));
        c.Y_density = UINT16(qBound(1, int(std::lround(meta.dotsPerMeterY / 100.0)), 65535));
    }
    jpeg_start_compress(&c, TRUE);
    if (meta.colorSpace.isValid()) {
        const QByteArray icc = meta.colorSpace.iccProfile();
        if (!icc.isEmpty())
            jpeg_write_icc_profile(&c, reinterpret_cast<const JOCTET *>(icc.constData()), unsigned(icc.size()));
    }
    while (c.next_scanline < c.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(img.constScanLine(int(c.next_scanline)));
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    QByteArray out(reinterpret_cast<const char *>(mem), qsizetype(size));
    free(mem);
    return out;
}

QByteArray encodeWebp(const QImage &page, int quality, bool lossless, const Meta &meta) {
    const bool alpha = hasAlpha(page);
    const QImage img = alpha ? page.convertToFormat(QImage::Format_RGBA8888) : toRgb(page);
    if (img.isNull() || img.width() > WEBP_MAX_DIMENSION || img.height() > WEBP_MAX_DIMENSION)
        return {};
    WebPConfig cfg;
    if (!WebPConfigInit(&cfg))
        return {};
    if (lossless) {
        if (!WebPConfigLosslessPreset(&cfg, 6))
            return {};
        cfg.exact = 0;
    } else {
        cfg.quality = float(qBound(1, quality, 100));
        cfg.method = 4;
        cfg.use_sharp_yuv = 1;      // резкие цветные края (буквы, линии) вместо размазанных
        cfg.alpha_quality = 100;
    }
    cfg.thread_level = 1;
    if (!WebPValidateConfig(&cfg))
        return {};
    WebPPicture pic;
    if (!WebPPictureInit(&pic))
        return {};
    pic.width = img.width();
    pic.height = img.height();
    pic.use_argb = 1;
    const int ok = alpha ? WebPPictureImportRGBA(&pic, img.constBits(), int(img.bytesPerLine()))
                         : WebPPictureImportRGB(&pic, img.constBits(), int(img.bytesPerLine()));
    if (!ok) {
        WebPPictureFree(&pic);
        return {};
    }
    WebPMemoryWriter wr;
    WebPMemoryWriterInit(&wr);
    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &wr;
    const int done = WebPEncode(&cfg, &pic);
    WebPPictureFree(&pic);
    if (!done) {
        WebPMemoryWriterClear(&wr);
        return {};
    }
    QByteArray out(reinterpret_cast<const char *>(wr.mem), qsizetype(wr.size));
    WebPMemoryWriterClear(&wr);
    const QByteArray icc = meta.colorSpace.isValid() ? meta.colorSpace.iccProfile() : QByteArray();
    if (icc.isEmpty())
        return out;
    // Цветовой профиль кладётся в файл отдельным блоком
    WebPMux *mux = WebPMuxNew();
    WebPData image{reinterpret_cast<const uint8_t *>(out.constData()), size_t(out.size())};
    WebPData profile{reinterpret_cast<const uint8_t *>(icc.constData()), size_t(icc.size())};
    WebPData packed{nullptr, 0};
    QByteArray withIcc;
    if (mux && WebPMuxSetImage(mux, &image, 1) == WEBP_MUX_OK && WebPMuxSetChunk(mux, "ICCP", &profile, 1) == WEBP_MUX_OK
        && WebPMuxAssemble(mux, &packed) == WEBP_MUX_OK)
        withIcc = QByteArray(reinterpret_cast<const char *>(packed.bytes), qsizetype(packed.size));
    WebPDataClear(&packed);
    if (mux)
        WebPMuxDelete(mux);
    return withIcc.isEmpty() ? out : withIcc;
}

double psnr(const QImage &a, const QImage &b) {
    if (a.size() != b.size() || a.isNull())
        return 0;
    const QImage x = toRgb(a), y = toRgb(b);
    double sum = 0;
    for (int r = 0; r < x.height(); ++r) {
        const uchar *p = x.constScanLine(r), *q = y.constScanLine(r);
        qint64 rowSum = 0;
        for (int i = 0, n = x.width() * 3; i < n; ++i) {
            const int d = int(p[i]) - int(q[i]);
            rowSum += d * d;
        }
        sum += double(rowSum);
    }
    const double mse = sum / (double(x.width()) * x.height() * 3);
    return mse <= 1e-12 ? 100.0 : qMin(100.0, 10.0 * std::log10(255.0 * 255.0 / mse));
}

// Пороги пометки: 40 дБ и выше — разницу с файлом без предела глазом не найти; 33…40 — видно при сравнении
// вплотную (жёлтый); ниже 33 — видно сразу (красный).
Loss lossOf(double db) { return db >= 40.0 ? Loss::None : db >= 33.0 ? Loss::Slight : Loss::Strong; }

bool writeFile(const QString &path, const QByteArray &data, QString *error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

Result encode(const QImage &page, const Options &o, const Meta &meta) {
    Result r;
    if (page.isNull()) {
        r.error = QStringLiteral("Пустая страница");
        return r;
    }
    auto fail = [&r](const QString &what) {
        r.ok = false;
        r.error = what;
        return r;
    };
    const qint64 limit = qMax<qint64>(0, o.maxBytes);
    auto fits = [limit](const QByteArray &d) { return limit == 0 || d.size() <= limit; };
    auto decode = [](const QByteArray &d) {
        QImage img;
        img.loadFromData(d);
        return img;
    };

    if (o.format == Format::Png) {
        // PNG всегда без потерь; сила сжатия 6 — обычная. Не влез в предел — самая сильная (9, примерно в 4 раза дольше).
        r.data = encodePng(page, 6, meta);
        r.tries = 1;
        if (r.data.isEmpty())
            return fail(QStringLiteral("Не удалось сжать PNG"));
        r.lossless = true;
        if (!fits(r.data)) {
            const QByteArray hard = encodePng(page, 9, meta);
            ++r.tries;
            if (!hard.isEmpty() && hard.size() < r.data.size())
                r.data = hard;
        }
        r.fits = fits(r.data);
        // PNG не ужимается с потерями (число цветов не трогаем): не влез — остаётся как есть, поле красное
        if (!r.fits)
            r.loss = Loss::Strong;
        r.ok = true;
        return r;
    }

    const bool webp = o.format == Format::Webp;
    auto lossy = [&](int q) { return webp ? encodeWebp(page, q, false, meta) : encodeJpg(page, q, meta); };
    const int wanted = qBound(1, o.quality, 100);

    // Файл без предела — то, что просили
    QByteArray base = webp && o.lossless ? encodeWebp(page, 100, true, meta) : lossy(wanted);
    r.tries = 1;
    if (base.isEmpty())
        return fail(webp ? QStringLiteral("Не удалось сжать WebP") : QStringLiteral("Не удалось сжать JPG"));
    if (fits(base)) {
        r.ok = true;
        r.data = base;
        r.quality = webp && o.lossless ? 100 : wanted;
        r.lossless = webp && o.lossless;
        return r;
    }

    // WebP «без потерь» остаётся без потерь: не влез — файл как есть, поле красное (решение 16 декабря)
    if (webp && o.lossless) {
        r.ok = true;
        r.data = base;
        r.quality = 100;
        r.lossless = true;
        r.fits = false;
        r.loss = Loss::Strong;
        return r;
    }
    // Не влез: ищем самое высокое качество, при котором влезает (делением пополам)
    int lo = 1, hi = wanted - 1, best = 0;
    QByteArray bestData;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const QByteArray d = lossy(mid);
        ++r.tries;
        if (d.isEmpty())
            return fail(QStringLiteral("Не удалось сжать страницу при подборе веса"));
        if (fits(d)) {
            best = mid;
            bestData = d;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    r.ok = true;
    if (best == 0) {
        // Даже самое сильное сжатие не влезает — отдаём самый лёгкий файл и говорим, что предел не выдержан
        bestData = lossy(1);
        ++r.tries;
        best = 1;
        r.fits = fits(bestData);
    }
    r.data = bestData;
    r.quality = best;
    // Насколько хуже стало из-за предела: сравнение с файлом без предела
    r.psnr = psnr(decode(base), decode(bestData));
    r.loss = lossOf(r.psnr);
    return r;
}
}
