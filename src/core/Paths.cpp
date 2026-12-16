#include "Paths.h"
#include <QDir>

namespace {
QString g_program;
QString ensured(const QString &dir) {
    QDir().mkpath(dir);
    return dir;
}
QString inData(const QString &name) { return QDir(Paths::dataDir()).filePath(name); }
}

namespace Paths {
void init(const QString &programDir) {
    g_program = QDir(programDir).absolutePath();
    ensured(dataDir());
    ensured(modelsDir());
}
QString programDir() { return g_program; }
QString dataDir() { return QDir(g_program).filePath(QStringLiteral("data")); }
QString modelsDir() { return QDir(g_program).filePath(QStringLiteral("models")); }
QString projectsDir() { return ensured(inData(QStringLiteral("Проекты"))); }
QString logsDir() { return ensured(inData(QStringLiteral("logs"))); }
QString crashesDir() { return ensured(inData(QStringLiteral("crashes"))); }
QString cacheDir() { return ensured(inData(QStringLiteral("cache"))); }
QString settingsFile() { return inData(QStringLiteral("settings.json")); }
QString recentFile() { return inData(QStringLiteral("recent.json")); }
}
