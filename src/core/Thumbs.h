#pragma once
#include <QImage>
#include <QString>

// Миниатюры страниц: читаются сразу уменьшенными и запоминаются в data/cache/thumbs.
// Ключ — путь, время файла и размер, поэтому миниатюра показывается и когда папка пропала.
namespace Thumbs {
QString cacheFile(const QString &path, qint64 mtimeMs, int box);
QImage load(const QString &path, qint64 mtimeMs, int box);
}
