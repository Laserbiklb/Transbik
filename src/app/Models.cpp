#include "Models.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include <QDebug>
#include <cmath>

namespace {
QString mb(qint64 bytes) { return QString::number(qRound64(bytes / 1e6)); }
QString etaText(double seconds) {
    if (seconds < 60)
        return QStringLiteral("осталось ≈ %1 с").arg(qMax(1, int(std::ceil(seconds / 5.0) * 5)));
    return QStringLiteral("осталось ≈ %1 мин").arg(int(std::ceil(seconds / 60.0)));
}
}

Models *Models::instance() {
    static Models *m = new Models;
    return m;
}

Models *Models::create(QQmlEngine *, QJSEngine *) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

Models::Models(QObject *parent) : QObject(parent) {}

void Models::init(Settings *settings) {
    m_settings = settings;
    connect(settings, &Settings::changed, this, [this](const QString &key) {
        if (key == QLatin1String("models/autoDownload"))
            emit autoDownloadChanged();
    });
}

bool Models::findReady() const { return Download::ready(Paths::modelsDir(), Download::findModels()); }

QString Models::title() const {
    return QStringLiteral("Скачиваю модели поиска текста · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
}

bool Models::autoDownload() const { return m_settings && m_settings->value(QStringLiteral("models/autoDownload"), false).toBool(); }

void Models::setAutoDownload(bool on) {
    if (m_settings && on != autoDownload())
        m_settings->setValue(QStringLiteral("models/autoDownload"), on);
}

int Models::findMb() const { return int(qRound64(Download::totalSize(Download::findModels()) / 1e6)); }

void Models::downloadFind() {
    if (m_job)
        return;
    if (findReady()) {
        emit finished(true, false, {});
        return;
    }
    // для проверки разработчиком: свои адреса вместо Hugging Face (файлы всё равно сверяются по SHA-256)
    QStringList hosts = Download::defaultHosts();
    const QString dev = qEnvironmentVariable("TRANSBIK_DEV_MODEL_HOSTS");
    if (!dev.isEmpty())
        hosts = dev.split(QLatin1Char(','), Qt::SkipEmptyParts);
    m_job = new Download::Job(Paths::modelsDir(), Download::findModels(), hosts, this);
    m_done = m_total = 0;
    m_eta.clear();
    m_speed = 0;
    m_clock.start();
    m_lastMs = 0;
    m_lastDone = -1;
    connect(m_job, &Download::Job::progress, this, [this](qint64 done, qint64 total) {
        m_done = done;
        m_total = total;
        const qint64 now = m_clock.elapsed();
        if (m_lastDone < 0) { // первый замер — от уже скачанного куска
            m_lastDone = done;
            m_lastMs = now;
        } else if (now - m_lastMs >= 1000) {
            const double v = double(done - m_lastDone) * 1000.0 / double(now - m_lastMs);
            m_speed = m_speed > 0 ? m_speed * 0.7 + v * 0.3 : v;
            m_lastDone = done;
            m_lastMs = now;
            m_eta = m_speed > 1000 && total > done ? etaText(double(total - done) / m_speed) : QString();
        }
        emit progressChanged();
    });
    connect(m_job, &Download::Job::finished, this, [this](bool ok, bool stopped, const QString &error) {
        Download::Job *job = m_job;
        m_job = nullptr;
        job->deleteLater();
        QString msg;
        if (ok) {
            msg = QStringLiteral("Модели поиска текста скачаны");
            qInfo().noquote() << QStringLiteral("Модели поиска текста скачаны: %1 МБ за %2 с").arg(mb(m_total)).arg(m_clock.elapsed() / 1000.0, 0, 'f', 1);
        } else if (stopped) {
            msg = QStringLiteral("Скачивание остановлено: %1 из %2 МБ. Скачанное не пропадёт — продолжится с того же места").arg(mb(m_done), mb(m_total));
            qInfo().noquote() << msg;
        } else {
            msg = QStringLiteral("Модели не скачались: %1. Скачанное не пропадёт — попробуй ещё раз позже").arg(error);
            qWarning().noquote() << msg;
        }
        emit stateChanged();
        emit readyChanged();
        emit finished(ok, stopped, msg);
    });
    emit stateChanged();
    emit progressChanged();
    qInfo().noquote() << "Скачиваю модели поиска текста";
    m_job->start();
}

void Models::stop() {
    if (m_job)
        m_job->stop();
}
