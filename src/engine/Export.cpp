#include "Export.h"
#include <QBuffer>
#include <QImageWriter>
#include <QSaveFile>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <vector>

extern "C" {
#include <jpeglib.h>
}
#include <webp/encode.h>
#include <webp/mux.h>

namespace Export {
namespace {
bool hasAlpha(const QImage &img) {
    if (!img.hasAlphaChannel())
        return false;
    const QImage a = img.convertToFormat(QImage::Format_RGBA8888);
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

QByteArray encodePng(const QImage &page, int level, const Meta &meta) {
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
        // PNG всегда без потерь; сила сжатия 6 — обычная. Не влез в предел — самая сильная (9, в разы дольше).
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
