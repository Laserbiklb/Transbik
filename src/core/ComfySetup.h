#pragma once
#include "Cuda.h"
#include "Download.h"
#include <QList>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

// Установка своего ComfyUI и моделей Qwen (comfy_setup.py старого Transbik).
// ComfyUI — официальный portable с GitHub (закреплённая версия, размер и SHA-256 проверяются), сборка под драйвер:
// свежая (CUDA 13) при драйвере 580+ и не старой видеокарте, иначе на CUDA 12.6 (она же для GTX 9xx/10xx).
// Распаковка — консольным 7-Zip (7zr.exe, официальный выпуск на GitHub). Всё — в папке программы: ComfyUI — comfy,
// модели Qwen — models\qwen, 7-Zip — libs\tools, архив на время загрузки — libs\downloads (после распаковки удаляется).
// Модель Qwen-Image 2.1 на выбор — «Лёгкий», «Стандарт», «Максимум» — с советом по памяти видеокарты.
namespace ComfySetup {

constexpr const char *kVersion = "0.49.0";      // выпуск ComfyUI portable, на котором проверены граф и свои узлы

struct Portable {
    Download::File file;      // архив
    qint64 diskBytes;         // сколько займёт распакованный
};
// Какая сборка нужна этой видеокарте
Portable portable(const Cuda::Gpu &gpu);
Download::File sevenZip();    // 7zr.exe

// Модель Qwen
struct Tier {
    QString key;              // light | std | max
    QString title;            // «Лёгкий»
    QString forText;          // «видеокарта 8–12 ГБ» (настройки «ComfyUI и Qwen»)
    QString vram;             // «8–12 ГБ» («советую для видеокарты …»)
    QString note;             // «сжатая, на сложном рисунке чуть хуже»
    QString unet, clip, vae;  // имена файлов для графа
    QList<Download::File> files;   // models/qwen/<папка>/<файл>
    qint64 bytes() const;
};
QList<Tier> tiers();
const Tier *tier(const QString &key);
// Какую модель советовать: по памяти видеокарты (МБ) и обычной памяти (ГБ)
QString recommend(int vramMb, double ramGb);
double ramGb();                // обычная память компьютера, ГБ (0 — неизвестно)
// Какая из трёх выбрана (по именам файлов в графе); пусто — своя, не из списка
QString tierOf(const QString &unet, const QString &clip, const QString &vae);
// Все три файла выбранной модели лежат в models\qwen
bool modelsReady(const QString &unet, const QString &clip, const QString &vae);

bool installed();              // свой ComfyUI в папке программы
QString version();             // его версия (comfyui_version.py); пусто — нет
qint64 freeBytes(const QString &path);

// ---- Модели у ComfyUI, установленного отдельно (ComfyUI Desktop, portable): взять, чтобы не качать заново ----
// Папки models установки, которую указали сами («Взять модели у другого ComfyUI…»): папка ComfyUI, portable
// (внутри ComfyUI), ComfyUI Desktop (ComfyUI-Shared) или сама папка models. Пусто — моделей там нет
QStringList modelsDirsOf(const QString &folder);
QStringList legacyModelDirs(const QStringList &extra = {});   // папки models: указанных сами (extra) и найденных установок
QString findLegacy(const QStringList &roots, const QString &folder, const QString &name);   // файл модели у них; пусто — нет
// Взять файлы (что найдутся у другого ComfyUI): на том же диске — жёсткой ссылкой (мгновенно, места не занимает,
// файл останется, даже если тот ComfyUI удалить), на другом — копией. progress(готово, всего байт, имя).
// Возвращает, сколько взято; error — что не так ("Остановлено" — «Стоп»)
int adopt(const QList<Download::File> &files, const QStringList &roots, const std::function<void(qint64, qint64, QString)> &progress,
          const std::shared_ptr<std::atomic_bool> &cancel, QString *error);

// Взять файлы: на том же диске — жёсткой ссылкой, на другом — копией (с проверкой места). Возвращает, сколько взято
struct Copy { QString src, dst; qint64 size; };
int linkOrCopy(const QList<Copy> &todo, const std::function<void(qint64, qint64, QString)> &progress,
               const std::shared_ptr<std::atomic_bool> &cancel, QString *error);

// ---- Распаковка и установка (в фоне) ----
// Распаковать архив ComfyUI 7-Zip'ом (sevenZip — путь к 7zr.exe или 7z) в comfy (прежнюю установку — заменить).
// progress(проценты). Пусто — получилось, иначе что не так
QString extract(const QString &sevenZip, const QString &archive, const std::function<void(int)> &progress,
                const std::shared_ptr<std::atomic_bool> &cancel);
// Узлу ComfyUI-GGUF («Лёгкая» модель) нужен пакет gguf в Python самого ComfyUI. Пусто — есть или поставился
QString ensureGguf(const QString &python);
// Удалить файлы модели, кроме тех, что нужны выбранной сейчас (keep). Возвращает, сколько байт освободилось
qint64 removeTier(const Tier &t, const QStringList &keep);
// Удалить свой ComfyUI (перед этим его надо закрыть)
bool removeComfy();
}
