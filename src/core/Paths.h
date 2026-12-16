#pragma once
#include <QString>

// Всё внутри одной папки программы. data — всё пользователя (настройки, проекты глав,
// недавние главы, журналы, отчёты); models — модели. Папку можно переносить целиком.
namespace Paths {
void init(const QString &programDir);
QString programDir();
QString dataDir();
QString modelsDir();
QString projectsDir();   // data/Проекты
QString logsDir();       // data/logs
QString crashesDir();    // data/crashes
QString cacheDir();      // data/cache — временное, удаляется без потерь
QString settingsFile();  // data/settings.json
QString recentFile();    // data/recent.json
}
