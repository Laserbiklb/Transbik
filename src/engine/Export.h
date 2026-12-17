#pragma once
#include <QByteArray>
#include <QColorSpace>
#include <QImage>
#include <QString>

// Запись готовой страницы в файл: PNG, JPG, WebP. Сжимает сама программа (libjpeg-turbo, libwebp),
// а не готовые модули Qt: у тех нет нужных настроек (цветность JPG, резкие края в WebP).
// При заданном пределе веса сама подбирает сжатие и говорит, насколько от этого пострадало качество.
namespace Export {
enum class Format { Png, Jpg, Webp };

struct Options {
    Format format = Format::Png;
    int quality = 90;       // JPG и WebP с потерями: 1…100
    bool lossless = false;  // WebP без потерь
    qint64 maxBytes = 0;    // предел веса файла; 0 — без предела
};

// Что едет в файл вместе с картинкой: цветовой профиль (цвета не сдвигаются) и плотность точек
struct Meta {
    QColorSpace colorSpace;
    int dotsPerMeterX = 0, dotsPerMeterY = 0;
};

// Насколько предел веса испортил картинку (сравнение с файлом без предела): пометка поля в настройках
// Красный — ещё и когда предел не выдержан: PNG и WebP «без потерь» с потерями не сжимаются и остаются как есть
enum class Loss { None, Slight, Strong }; // без пометки / жёлтый / красный

struct Result {
    bool ok = false;
    QString error;
    QByteArray data;
    int quality = 0;        // с каким качеством записано (JPG, WebP с потерями)
    bool lossless = false;  // записано без потерь
    bool fits = true;       // уложились в предел веса (или предела нет)
    double psnr = 0;        // сходство с файлом без предела, дБ; 0 — предел не понадобился
    Loss loss = Loss::None;
    int tries = 0;          // сколько раз сжимали при подборе
};

QString extension(Format f);
// Сжать страницу по настройкам. Картинка — любая; прозрачность в JPG кладётся на белое.
Result encode(const QImage &page, const Options &options, const Meta &meta = {});

// Отдельные кодировщики (для подбора и автотестов). level PNG: 0…9. Пустой результат — ошибка.
QByteArray encodePng(const QImage &page, int level, const Meta &meta = {});
// PNG силами Qt (libpng + zlib) — прежний способ, для автотеста своего
QByteArray encodePngQt(const QImage &page, int level, const Meta &meta = {});
namespace detail {
// Строки PNG после фильтров (байт фильтра + строка); simd — по 16 байт сразу, иначе простой способ (для автотеста)
QByteArray pngFilteredRows(const QImage &img, int bpp, bool simd);
}
QByteArray encodeJpg(const QImage &page, int quality, const Meta &meta = {});
QByteArray encodeWebp(const QImage &page, int quality, bool lossless, const Meta &meta = {});

// Сходство двух картинок одного размера, дБ (больше — ближе; одинаковые — 100)
double psnr(const QImage &a, const QImage &b);
Loss lossOf(double psnr);
// Запись файла целиком или никак: сбой посреди записи не портит прежний файл
bool writeFile(const QString &path, const QByteArray &data, QString *error = nullptr);
}
