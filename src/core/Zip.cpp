#include "Zip.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <zlib.h>

namespace {
void u16(QByteArray &b, quint32 v) { b.append(char(v & 0xff)); b.append(char((v >> 8) & 0xff)); }
void u32(QByteArray &b, quint32 v) { u16(b, v & 0xffff); u16(b, v >> 16); }
void u64(QByteArray &b, quint64 v) { u32(b, quint32(v & 0xffffffffu)); u32(b, quint32(v >> 32)); }

// время файла в формате MS-DOS (zip хранит его так)
void dosTime(const QDateTime &t, quint16 *time, quint16 *date) {
    const QDate d = t.date();
    const QTime h = t.time();
    *time = quint16((h.hour() << 11) | (h.minute() << 5) | (h.second() / 2));
    *date = quint16((qMax(0, d.year() - 1980) << 9) | (d.month() << 5) | d.day());
}

struct Done {
    QByteArray name;
    quint32 crc = 0;
    quint64 size = 0, offset = 0;
    quint16 time = 0, date = 0;
};
constexpr quint64 kMax32 = 0xffffffffu;
}

QString Zip::write(const QString &zipPath, const QList<Entry> &entries, const std::function<void(qint64, qint64)> &progress,
                   const std::shared_ptr<std::atomic_bool> &cancel) {
    qint64 total = 0;
    for (const Entry &e : entries)
        total += QFileInfo(e.path).size();
    QSaveFile out(zipPath);
    if (!out.open(QIODevice::WriteOnly))
        return QStringLiteral("Не создаётся файл %1: %2").arg(QFileInfo(zipPath).fileName(), out.errorString());
    QList<Done> done;
    quint64 pos = 0, copied = 0;
    QByteArray buf;
    auto put = [&](const QByteArray &b) {
        if (out.write(b) != b.size())
            return false;
        pos += quint64(b.size());
        return true;
    };
    for (const Entry &e : entries) {
        QFile in(e.path);
        if (!in.open(QIODevice::ReadOnly)) {
            out.cancelWriting();
            return QStringLiteral("Не читается %1").arg(QFileInfo(e.path).fileName());
        }
        // первый проход — контрольная сумма (без неё заголовок не записать: zip читается и без конца файла)
        uLong crc = crc32(0, nullptr, 0);
        while (!(buf = in.read(4 << 20)).isEmpty())
            crc = crc32(crc, reinterpret_cast<const Bytef *>(buf.constData()), uInt(buf.size()));
        Done d;
        d.name = e.name.toUtf8();
        d.crc = quint32(crc);
        d.size = quint64(in.size());
        d.offset = pos;
        dosTime(QFileInfo(e.path).lastModified(), &d.time, &d.date);
        const bool big = d.size >= kMax32;
        QByteArray h;
        u32(h, 0x04034b50);
        u16(h, big ? 45 : 20);           // нужна версия: 4.5 — ZIP64
        u16(h, 0x0800);                  // имя в UTF-8
        u16(h, 0);                       // без сжатия
        u16(h, d.time);
        u16(h, d.date);
        u32(h, d.crc);
        u32(h, big ? quint32(kMax32) : quint32(d.size));
        u32(h, big ? quint32(kMax32) : quint32(d.size));
        u16(h, quint32(d.name.size()));
        u16(h, big ? 20 : 0);
        h += d.name;
        if (big) {
            u16(h, 0x0001);
            u16(h, 16);
            u64(h, d.size);
            u64(h, d.size);
        }
        if (!put(h)) {
            out.cancelWriting();
            return QStringLiteral("Не записывается zip: %1").arg(out.errorString());
        }
        in.seek(0);
        while (!(buf = in.read(4 << 20)).isEmpty()) {
            if (cancel && cancel->load()) {
                out.cancelWriting();
                return QStringLiteral("Остановлено");
            }
            if (!put(buf)) {
                out.cancelWriting();
                return QStringLiteral("Не записывается zip: %1").arg(out.errorString());
            }
            copied += quint64(buf.size());
            if (progress)
                progress(qint64(copied), total);
        }
        done << d;
    }
    // оглавление архива
    const quint64 cdStart = pos;
    for (const Done &d : done) {
        const bool bigSize = d.size >= kMax32, bigOff = d.offset >= kMax32;
        QByteArray extra;
        if (bigSize || bigOff) {
            QByteArray z;
            if (bigSize) {
                u64(z, d.size);
                u64(z, d.size);
            }
            if (bigOff)
                u64(z, d.offset);
            u16(extra, 0x0001);
            u16(extra, quint32(z.size()));
            extra += z;
        }
        QByteArray c;
        u32(c, 0x02014b50);
        u16(c, (0 << 8) | 45);           // сделан: MS-DOS / Windows, версия 4.5
        u16(c, extra.isEmpty() ? 20 : 45);
        u16(c, 0x0800);
        u16(c, 0);
        u16(c, d.time);
        u16(c, d.date);
        u32(c, d.crc);
        u32(c, bigSize ? quint32(kMax32) : quint32(d.size));
        u32(c, bigSize ? quint32(kMax32) : quint32(d.size));
        u16(c, quint32(d.name.size()));
        u16(c, quint32(extra.size()));
        u16(c, 0);                       // комментарий
        u16(c, 0);                       // диск
        u16(c, 0);                       // внутренние атрибуты
        u32(c, 0);                       // внешние атрибуты
        u32(c, bigOff ? quint32(kMax32) : quint32(d.offset));
        c += d.name;
        c += extra;
        if (!put(c)) {
            out.cancelWriting();
            return QStringLiteral("Не записывается zip: %1").arg(out.errorString());
        }
    }
    const quint64 cdSize = pos - cdStart, count = quint64(done.size());
    QByteArray end;
    const bool zip64 = count >= 0xffff || cdStart >= kMax32 || cdSize >= kMax32;
    if (zip64) {
        const quint64 eocd64 = pos;
        u32(end, 0x06064b50);
        u64(end, 44);
        u16(end, 45);
        u16(end, 45);
        u32(end, 0);
        u32(end, 0);
        u64(end, count);
        u64(end, count);
        u64(end, cdSize);
        u64(end, cdStart);
        u32(end, 0x07064b50);            // указатель на запись ZIP64
        u32(end, 0);
        u64(end, eocd64);
        u32(end, 1);
    }
    u32(end, 0x06054b50);
    u16(end, 0);
    u16(end, 0);
    u16(end, zip64 ? 0xffff : quint32(count));
    u16(end, zip64 ? 0xffff : quint32(count));
    u32(end, zip64 ? quint32(kMax32) : quint32(cdSize));
    u32(end, zip64 ? quint32(kMax32) : quint32(cdStart));
    u16(end, 0);
    if (!put(end) || !out.commit())
        return QStringLiteral("Не записывается zip: %1").arg(out.errorString());
    return {};
}
