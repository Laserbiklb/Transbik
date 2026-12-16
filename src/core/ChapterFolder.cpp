#include "ChapterFolder.h"
#include "NaturalSort.h"
#include <QDir>
#include <QFileInfo>
#include <algorithm>

namespace ChapterFolder {
const QStringList &suffixes() {
    static const QStringList s{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
                               QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("avif"),
                               QStringLiteral("gif"), QStringLiteral("apng"), QStringLiteral("mp4")};
    return s;
}

bool isPage(const QString &fileName) {
    return suffixes().contains(QFileInfo(fileName).suffix().toLower());
}

QStringList pageNames(const QString &folder) {
    QStringList names;
    const QStringList all = QDir(folder).entryList(QDir::Files | QDir::Readable);
    for (const QString &n : all)
        if (isPage(n))
            names << n;
    std::sort(names.begin(), names.end(), naturalLess);
    return names;
}

QStringList pages(const QString &folder) {
    const QDir d(folder);
    QStringList out;
    for (const QString &n : pageNames(folder))
        out << d.filePath(n);
    return out;
}

int pageCount(const QString &folder) { return int(pageNames(folder).size()); }
}
