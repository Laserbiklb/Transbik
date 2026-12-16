#pragma once
#include <QStringList>

// Страницы главы — все картинки папки в естественном порядке имён (2 раньше 10):
// png, jpg, jpeg, webp, bmp, avif, а также гифки — gif, анимированные webp, apng, короткие mp4.
namespace ChapterFolder {
const QStringList &suffixes();
bool isPage(const QString &fileName);
QStringList pageNames(const QString &folder);  // имена файлов по порядку
QStringList pages(const QString &folder);      // полные пути по порядку
int pageCount(const QString &folder);
}
