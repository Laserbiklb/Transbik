#pragma once
#include <QString>

// Общий журнал программы: у каждой строки время. Файл data/logs/transbik.log.
namespace Log {
void init();               // после Paths::init
QString filePath();
qint64 msSinceStart();     // секундомер от запуска — для замеров скорости
}
