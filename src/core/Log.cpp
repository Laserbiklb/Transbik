#include "Log.h"
#include "Paths.h"
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <cstdio>

namespace {
QFile g_file;
QMutex g_mutex;
QElapsedTimer g_clock;
constexpr qint64 kMaxSize = 8 * 1024 * 1024; // больше — старый журнал уходит в .1

const char *levelName(QtMsgType t) {
    switch (t) {
    case QtDebugMsg: return "debug";
    case QtInfoMsg: return "info";
    case QtWarningMsg: return "warn";
    case QtCriticalMsg: return "error";
    case QtFatalMsg: return "fatal";
    }
    return "?";
}

void handler(QtMsgType type, const QMessageLogContext &, const QString &msg) {
    const QByteArray line = QStringLiteral("%1 [%2] %3\n")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
             QString::fromLatin1(levelName(type)), msg).toUtf8();
    QMutexLocker lock(&g_mutex);
    if (g_file.isOpen()) {
        g_file.write(line);
        g_file.flush();
    }
    std::fputs(line.constData(), stderr);
}
}

namespace Log {
void init() {
    g_clock.start();
    const QString path = filePath();
    if (QFileInfo(path).size() > kMaxSize) {
        QFile::remove(path + QStringLiteral(".1"));
        QFile::rename(path, path + QStringLiteral(".1"));
    }
    g_file.setFileName(path);
    if (!g_file.open(QIODevice::Append))
        std::fputs("Не удалось открыть журнал\n", stderr);
    qInstallMessageHandler(handler);
}
QString filePath() { return QDir(Paths::logsDir()).filePath(QStringLiteral("transbik.log")); }
qint64 msSinceStart() { return g_clock.isValid() ? g_clock.elapsed() : 0; }
}
