#pragma once
#include "Download.h"
#include <QHash>
#include <QString>
#include <atomic>
#include <functional>

// Дополнение CUDA: ускорение поиска текста на видеокартах NVIDIA.
// Это сборка ONNX Runtime с CUDA и библиотеки NVIDIA (cuDNN, cuBLAS и др.) — закреплённые версии с PyPI
// (как делал старый Transbik), ~1,3 ГБ скачивания. Из скачанных архивов (.whl — это zip) берутся только DLL,
// плоско в папку <программа>/cuda; архивы потом удаляются. Пока не установлено — работает DirectML.
namespace Cuda {

QList<Download::File> wheels();          // что скачать (архивы с PyPI, проверка SHA-256)
qint64 downloadSize();                   // ~1,29 ГБ
QString dir();                           // <программа>/cuda — установленное дополнение
QString downloadDir();                   // <программа>/cuda.download — архивы, пока качаются
bool installed();                        // дополнение на месте и целое (все файлы, верные размеры)

// Распаковать DLL из скачанных архивов в папку to (сначала во временную рядом, потом переименование —
// недораспакованное не считается установленным). progress(готово, всего) в байтах распакованного.
// Пусто — получилось, иначе — что не так (по-русски).
// stop — прервать (тогда ответ «остановлено», недораспакованное удаляется).
QString install(const QString &from, const QString &to, const std::function<void(qint64, qint64)> &progress = {},
                const std::atomic_bool *stop = nullptr);

// Распаковать из zip-архива записи (имя в архиве → файл) по частям, сверяя CRC-32 и размер. Поддержан zip64.
// step(n) — сколько ещё байт записано. Пусто — получилось, иначе — что не так. Записи, которых нет в архиве, — ошибка.
QString unzip(const QString &zipPath, const QHash<QString, QString> &targets, const std::function<void(qint64)> &step = {},
              const std::atomic_bool *stop = nullptr);

// Видеокарта NVIDIA (через nvidia-smi, ~0,1–0,5 с — звать не из окна)
struct Gpu {
    QString name;          // «NVIDIA GeForce RTX 4060»; пусто — NVIDIA нет
    QString driver;        // «581.29»
    bool driverOk = false; // драйвер не старше нужного дополнению (580)
    int vramMb = 0;        // память видеокарты, МБ (0 — неизвестно)
};
Gpu detect();
constexpr int kMinDriver = 580;

} // namespace Cuda
