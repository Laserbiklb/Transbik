#pragma once
#include <QList>
#include <QString>
#include <QStringList>

// Что лежит в папке — для своего окна выбора папки: подпапки, сколько в каждой картинок,
// первые картинки для миниатюр.
struct FolderInfo {
    QString name;
    QString path;
    int pictures = 0;
    bool hasFolders = false;
    QStringList firstPictures;  // до 3 штук, полные пути
    qint64 modifiedMs = 0;
};

namespace FolderScan {
enum Sort { ByName = 0, ByDate = 1 };
FolderInfo info(const QString &folder);
QList<FolderInfo> subfolders(const QString &folder);
void sort(QList<FolderInfo> &list, Sort by);
QList<FolderInfo> filtered(const QList<FolderInfo> &list, const QString &text);
QString picturesText(int n);   // «18 картинок», «21 картинка», «24 картинки», «нет картинок»
QString subtitle(const FolderInfo &f);  // число картинок, иначе «папки внутри» или «нет картинок»
}
