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
    bool isFile = false;        // файл (окно выбора файла), а не папка
    qint64 bytes = 0;           // размер файла
};

namespace FolderScan {
enum Sort { ByName = 0, ByDate = 1 };
FolderInfo info(const QString &folder);
QList<FolderInfo> subfolders(const QString &folder);
// Файлы с такими расширениями («gguf», «safetensors») — для окна выбора файла
QList<FolderInfo> files(const QString &folder, const QStringList &exts);
void sort(QList<FolderInfo> &list, Sort by);   // папки — впереди файлов
QList<FolderInfo> filtered(const QList<FolderInfo> &list, const QString &text);
QString picturesText(int n);   // «18 картинок», «21 картинка», «24 картинки», «нет картинок»
QString subtitle(const FolderInfo &f);  // число картинок, иначе «папки внутри» или «нет картинок»; у файла — размер
QString sizeText(qint64 bytes);         // «8,1 ГБ», «640 МБ»
}
