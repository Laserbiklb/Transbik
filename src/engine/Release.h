#pragma once
#include "Export.h"
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

// Запись готовых файлов главы — логика кнопки «Релиз». В папке Transbik\Готово страницы названы 1, 2, 3…
// по порядку в главе, в каждом включённом формате. Пишутся только новые и изменённые с прошлой записи;
// если порядок страниц изменился — готовые файлы переименовываются; файлы выключенного формата и убранных
// страниц удаляются. Программа трогает только файлы, которые записала сама (список хранится в проекте).
namespace Release {
struct Page {
    QString pid;    // постоянный номер страницы
    QString stamp;  // отметка содержимого: меняется, когда меняется то, что будет на готовой странице
    bool layered = true; // есть что класть в PSD (страница с текстом или правками); без этого PSD не пишется
};

struct Record {     // что лежит в «Готово» с прошлой записи
    QString pid, ext, file, stamp;
};

struct Write {
    QString pid;
    int number = 0;             // номер страницы по порядку, с 1
    Export::Options options;
    bool psd = false;           // это PSD со слоями (options тогда не используются)
    QString file;               // имя файла в папке
    QString stamp;              // отметка, с которой файл будет записан
};

struct Rename {
    QString pid, ext, from, to;
};

struct Plan {
    QList<Write> writes;
    QList<Rename> renames;
    QStringList deletes;        // свои файлы, которые больше не нужны
    int pagesToWrite = 0;       // сколько страниц будет записано заново (число на кнопке)
    bool empty() const { return writes.isEmpty() && renames.isEmpty() && deletes.isEmpty(); }
};

// Отметка файла: содержимое страницы + настройки формата (сменили качество или предел — файл пишется заново)
QString stampFor(const QString &pageStamp, const Export::Options &options);
QString fileName(int number, Export::Format format);

// Что нужно сделать. filesOnDisk — имена файлов, которые сейчас есть в папке (пропавший файл пишется заново).
// formats — включённые форматы (каждый не больше одного раза).
// psd — включён ли PSD: пишется только у страниц со слоями (layered); у остальных свой старый PSD удаляется.
// psdStamp — настройки PSD одной строкой (например, «оригинал скрытым слоем»): сменились — PSD пишутся заново.
Plan plan(const QList<Page> &pages, const QList<Export::Options> &formats, const QList<Record> &records, const QStringList &filesOnDisk,
          bool psd = false, const QString &psdStamp = {});

struct FileResult {
    QString pid, file;
    int number = 0;
    Export::Format format = Export::Format::Png;
    bool psd = false;
    bool ok = false;
    QString error;
    qint64 bytes = 0;
    int quality = 0;
    bool fits = true;
    Export::Loss loss = Export::Loss::None;
};

struct Outcome {
    QList<Record> records;      // новый список того, что лежит в «Готово» (записать в проект)
    QList<FileResult> files;    // что получилось по каждому записанному файлу
    QStringList errors;
    int written = 0, renamed = 0, deleted = 0;
    bool ok() const { return errors.isEmpty(); }
};

// Картинка готовой страницы по её pid (вызывается из нескольких потоков сразу)
using Render = std::function<QImage(const QString &pid, Export::Meta *meta)>;
// Готовый PSD страницы целиком (байты файла); пусто — не удалось, причина в error
using RenderPsd = std::function<QByteArray(const QString &pid, QString *error)>;
using Progress = std::function<void(int done, int total)>;

// Выполнить: переименования, запись (страницы сжимаются одновременно на всех ядрах), удаления.
// Сбой на одной странице не мешает остальным; её запись в списке остаётся прежней — следующий «Релиз» допишет.
Outcome apply(const QString &dir, const Plan &plan, const QList<Record> &records, const Render &render,
              int threads = 0, const Progress &progress = {}, const RenderPsd &renderPsd = {});
}
