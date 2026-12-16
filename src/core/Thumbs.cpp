#include "Thumbs.h"
#include "Paths.h"
#include <QCryptographicHash>
#include <QDir>
#include <QImageReader>

namespace Thumbs {
QString cacheFile(const QString &path, qint64 mtimeMs, int box) {
    const QByteArray key = QCryptographicHash::hash(
        (path + QLatin1Char('|') + QString::number(mtimeMs) + QLatin1Char('|') + QString::number(box)).toUtf8(),
        QCryptographicHash::Sha1).toHex();
    const QString dir = QDir(Paths::cacheDir()).filePath(QStringLiteral("thumbs"));
    QDir().mkpath(dir);
    return QDir(dir).filePath(QString::fromLatin1(key) + QStringLiteral(".jpg"));
}

QImage load(const QString &path, qint64 mtimeMs, int box) {
    const QString cached = cacheFile(path, mtimeMs, box);
    QImage img;
    if (img.load(cached))
        return img;
    QImageReader r(path);
    r.setAutoTransform(true);
    const QSize full = r.size();
    if (full.isValid() && (full.width() > box || full.height() > box))
        r.setScaledSize(full.scaled(box, box, Qt::KeepAspectRatio));
    img = r.read();
    if (!img.isNull())
        img.save(cached, "JPG", 90);
    return img;
}
}
