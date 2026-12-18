#pragma once
#include <QList>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

// Свой упаковщик zip: файлы кладутся как есть, без сжатия (картинки и PSD уже сжаты — так быстро и не хуже),
// по частям, без загрузки файла в память; имена в UTF-8 (русские имена читаются в Проводнике); архив больше 4 ГБ
// и больше 65 535 файлов — формат ZIP64. Пишется во временный файл и переименовывается в конце: оборвавшаяся сборка
// не оставляет битый zip.
namespace Zip {
struct Entry {
    QString path;       // файл на диске
    QString name;       // имя внутри архива
};
// progress(готово байт, всего байт). Пусто — получилось, иначе что не так («Остановлено» — cancel)
QString write(const QString &zipPath, const QList<Entry> &entries, const std::function<void(qint64, qint64)> &progress = {},
              const std::shared_ptr<std::atomic_bool> &cancel = {});
}
