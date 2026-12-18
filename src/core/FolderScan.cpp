#include "FolderScan.h"
#include "ChapterFolder.h"
#include "NaturalSort.h"
#include <QDir>
#include <QFileInfo>
#include <algorithm>

namespace FolderScan {
FolderInfo info(const QString &folder) {
    const QFileInfo fi(folder);
    FolderInfo f;
    f.path = fi.absoluteFilePath();
    f.name = fi.fileName().isEmpty() ? QDir::toNativeSeparators(f.path) : fi.fileName();
    f.modifiedMs = fi.lastModified().toMSecsSinceEpoch();
    const QStringList pages = ChapterFolder::pages(f.path);
    f.pictures = int(pages.size());
    f.firstPictures = pages.mid(0, 3);
    f.hasFolders = !QDir(f.path).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
    return f;
}

QList<FolderInfo> subfolders(const QString &folder) {
    QList<FolderInfo> out;
    const auto dirs = QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable);
    for (const QFileInfo &d : dirs)
        if (!d.isHidden())
            out << info(d.absoluteFilePath());
    sort(out, ByName);
    return out;
}

QList<FolderInfo> files(const QString &folder, const QStringList &exts) {
    QList<FolderInfo> out;
    const auto list = QDir(folder).entryInfoList(QDir::Files | QDir::Readable);
    for (const QFileInfo &fi : list) {
        if (fi.isHidden() || !exts.contains(fi.suffix(), Qt::CaseInsensitive))
            continue;
        FolderInfo f;
        f.path = fi.absoluteFilePath();
        f.name = fi.fileName();
        f.modifiedMs = fi.lastModified().toMSecsSinceEpoch();
        f.isFile = true;
        f.bytes = fi.size();
        out << f;
    }
    return out;
}

void sort(QList<FolderInfo> &list, Sort by) {
    if (by == ByDate)
        std::stable_sort(list.begin(), list.end(), [](const FolderInfo &a, const FolderInfo &b) { return a.modifiedMs > b.modifiedMs; });
    else
        std::sort(list.begin(), list.end(), [](const FolderInfo &a, const FolderInfo &b) { return naturalLess(a.name, b.name); });
    std::stable_partition(list.begin(), list.end(), [](const FolderInfo &f) { return !f.isFile; });
}

QList<FolderInfo> filtered(const QList<FolderInfo> &list, const QString &text) {
    const QString t = text.trimmed();
    if (t.isEmpty())
        return list;
    QList<FolderInfo> out;
    for (const FolderInfo &f : list)
        if (f.name.contains(t, Qt::CaseInsensitive))
            out << f;
    return out;
}

QString picturesText(int n) {
    if (n <= 0)
        return QStringLiteral("нет картинок");
    const int m10 = n % 10, m100 = n % 100;
    const char *w = (m10 == 1 && m100 != 11) ? "картинка" : (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) ? "картинки" : "картинок";
    return QStringLiteral("%1 %2").arg(n).arg(QString::fromUtf8(w));
}

QString sizeText(qint64 bytes) {
    if (bytes >= 1000LL * 1000 * 1000)
        return QString::number(bytes / 1e9, 'f', 1).replace(QLatin1Char('.'), QLatin1Char(',')) + QStringLiteral(" ГБ");
    return QStringLiteral("%1 МБ").arg(qMax<qint64>(1, qRound64(bytes / 1e6)));
}

QString subtitle(const FolderInfo &f) {
    if (f.isFile)
        return sizeText(f.bytes);
    if (f.pictures > 0)
        return picturesText(f.pictures);
    return f.hasFolders ? QStringLiteral("папки внутри") : QStringLiteral("нет картинок");
}
}
