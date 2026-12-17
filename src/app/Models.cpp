#include "Models.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include "engine/Ml.h"
#include <QDir>
#include <QtConcurrent>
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
    // Видеокарта NVIDIA: nvidia-smi отвечает за доли секунды — в фоне, окно не ждёт
    auto *watch = new QFutureWatcher<Cuda::Gpu>(this);
    connect(watch, &QFutureWatcher<Cuda::Gpu>::finished, this, [this, watch] {
        m_gpu = watch->result();
        watch->deleteLater();
        if (!m_gpu.name.isEmpty())
            qInfo().noquote() << QStringLiteral("Видеокарта NVIDIA: %1, драйвер %2%3").arg(m_gpu.name, m_gpu.driver,
                m_gpu.driverOk ? QString() : QStringLiteral(" (для CUDA нужен %1 или новее)").arg(Cuda::kMinDriver));
        emit gpuChanged();
    });
    watch->setFuture(QtConcurrent::run([] {
        // для проверки разработчиком без NVIDIA: TRANSBIK_DEV_NVIDIA="имя,драйвер"
        const QString dev = qEnvironmentVariable("TRANSBIK_DEV_NVIDIA");
        if (!dev.isEmpty()) {
            Cuda::Gpu g;
            g.name = dev.section(QLatin1Char(','), 0, 0);
            g.driver = dev.section(QLatin1Char(','), 1, 1);
            g.driverOk = g.driver.section(QLatin1Char('.'), 0, 0).toInt() >= Cuda::kMinDriver;
            return g;
        }
        return Cuda::detect();
    }));
    connect(settings, &Settings::changed, this, [this](const QString &key) {
        if (key == QLatin1String("models/autoDownload"))
            emit autoDownloadChanged();
    });
}

bool Models::findReady() const { return Download::ready(Paths::modelsDir(), Download::findModels()); }

QString Models::title() const {
    if (m_unpacking)
        return QStringLiteral("Распаковываю дополнение CUDA · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
    if (m_cuda)
        return QStringLiteral("Скачиваю дополнение CUDA · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
    return QStringLiteral("Скачиваю модели поиска текста · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
}

bool Models::autoDownload() const { return m_settings && m_settings->value(QStringLiteral("models/autoDownload"), false).toBool(); }

void Models::setAutoDownload(bool on) {
    if (m_settings && on != autoDownload())
        m_settings->setValue(QStringLiteral("models/autoDownload"), on);
}

int Models::findMb() const { return int(qRound64(Download::totalSize(Download::findModels()) / 1e6)); }

void Models::downloadFind() {
    if (downloading())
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
    m_cuda = false;
    startJob(Paths::modelsDir(), Download::findModels(), hosts);
    qInfo().noquote() << "Скачиваю модели поиска текста";
    m_job->start();
}

void Models::startJob(const QString &dir, const QList<Download::File> &files, const QStringList &hosts) {
    m_job = new Download::Job(dir, files, hosts, this);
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
        if (m_cuda) {
            cudaDownloaded(ok, stopped, error);
            return;
        }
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
}

// ---------------------------------------------------------------- дополнение CUDA

QString Models::cudaGb() const { return QString::number(Cuda::downloadSize() / 1e9, 'f', 1).replace(QLatin1Char('.'), QLatin1Char(',')); }

bool Models::offerCuda() const {
#if !defined(Q_OS_WIN)
    if (qEnvironmentVariableIsEmpty("TRANSBIK_DEV_NVIDIA")) // дополнение есть только для Windows
        return false;
#endif
    return !m_gpu.name.isEmpty() && m_gpu.driverOk && !Ml::runtimeLoaded() && !Cuda::installed()
        && !(m_settings && m_settings->value(QStringLiteral("cuda/offered"), false).toBool());
}

void Models::cudaOffered() {
    if (m_settings)
        m_settings->setValue(QStringLiteral("cuda/offered"), true);
}

void Models::downloadCuda() {
    if (downloading())
        return;
    m_cuda = true;
    startJob(Cuda::downloadDir(), Cuda::wheels(), {});
    qInfo().noquote() << QStringLiteral("Скачиваю дополнение CUDA (%1 ГБ)").arg(cudaGb());
    m_job->start();
}

void Models::cudaDownloaded(bool ok, bool stopped, const QString &error) {
    auto done = [this](bool ok, bool stopped, const QString &msg) {
        m_cuda = m_unpacking = false;
        m_unpackStop.reset();
        if (ok)
            qInfo().noquote() << msg;
        else
            qWarning().noquote() << msg;
        emit stateChanged();
        emit progressChanged();
        emit cudaFinished(ok, stopped, msg);
    };
    if (stopped)
        return done(false, true, QStringLiteral("Скачивание дополнения CUDA остановлено: %1 из %2 МБ. Скачанное не пропадёт. Пока считаю как раньше").arg(mb(m_done), mb(m_total)));
    if (!ok)
        return done(false, false, QStringLiteral("Дополнение CUDA не скачалось: %1. Скачанное не пропадёт. Пока считаю как раньше").arg(error));
    if (m_total > 0)
        qInfo().noquote() << QStringLiteral("Дополнение CUDA скачано: %1 МБ за %2 с, распаковываю").arg(mb(m_total)).arg(m_clock.elapsed() / 1000.0, 0, 'f', 1);
    else
        qInfo().noquote() << "Архивы дополнения CUDA уже скачаны, распаковываю";
    // распаковка (~1,9 ГБ DLL) — в фоне, ход — в той же полосе внизу
    m_unpacking = true;
    m_done = 0;
    m_eta.clear();
    m_unpackStop = std::make_shared<std::atomic_bool>(false);
    emit progressChanged();
    auto stop = m_unpackStop;
    auto *watch = new QFutureWatcher<QString>(this);
    connect(watch, &QFutureWatcher<QString>::finished, this, [this, watch, done, stop] {
        const QString why = watch->result();
        watch->deleteLater();
        if (stop->load() && why == QStringLiteral("остановлено"))
            return done(false, true, QStringLiteral("Распаковка дополнения CUDA остановлена. Пока считаю как раньше"));
        if (!why.isEmpty())
            return done(false, false, QStringLiteral("Дополнение CUDA не распаковалось: %1. Пока считаю как раньше").arg(why));
        QDir(Cuda::downloadDir()).removeRecursively(); // архивы больше не нужны
        if (m_settings)
            m_settings->setValue(QStringLiteral("cuda/failStreak"), 0);
        const bool now = !Ml::runtimeLoaded();
        if (now)
            Ml::setCudaDir(Cuda::dir());
        done(true, false, now ? QStringLiteral("Дополнение CUDA установлено")
                              : QStringLiteral("Дополнение CUDA установлено — заработает после перезапуска программы"));
    });
    watch->setFuture(QtConcurrent::run([this, stop] {
        qint64 shown = -1;
        return Cuda::install(Cuda::downloadDir(), Cuda::dir(), [this, &shown](qint64 d, qint64 all) {
            if (shown >= 0 && d - shown < 8000000 && d != all) // не чаще, чем по 8 МБ
                return;
            shown = d;
            QMetaObject::invokeMethod(this, [this, d, all] {
                if (!m_unpacking)
                    return;
                m_done = d;
                m_total = all;
                emit progressChanged();
            }, Qt::QueuedConnection);
        }, stop.get());
    }));
}

void Models::useCudaIfInstalled() {
    if (!Cuda::installed())
        return;
    const int streak = m_settings ? m_settings->value(QStringLiteral("cuda/failStreak"), 0).toInt() : 0;
    if (streak >= 2) {
        qInfo().noquote() << QStringLiteral("Дополнение CUDA не заработало запусков подряд: %1 — считаю через DirectML").arg(streak);
        return;
    }
    Ml::setCudaDir(Cuda::dir());
}

QString Models::cudaNote() {
    const QString problem = Ml::cudaProblem();
    if (problem.isEmpty()) {
        if (Ml::cudaRuntime() && m_settings && m_settings->value(QStringLiteral("cuda/failStreak"), 0).toInt() != 0)
            m_settings->setValue(QStringLiteral("cuda/failStreak"), 0);
        return {};
    }
    if (m_cudaNoted)
        return {};
    m_cudaNoted = true;
    const int streak = (m_settings ? m_settings->value(QStringLiteral("cuda/failStreak"), 0).toInt() : 0) + 1;
    if (m_settings)
        m_settings->setValue(QStringLiteral("cuda/failStreak"), streak);
    qWarning().noquote() << QStringLiteral("Дополнение CUDA не заработало (запусков подряд: %1): %2").arg(streak).arg(problem);
    // не загрузилась сборка с CUDA — считает обычная (DirectML); загрузилась, но не открыла модель — процессор
    const QString now = Ml::cudaRuntime() ? QStringLiteral("до перезапуска считаю на процессоре") : QStringLiteral("до перезапуска считаю через DirectML");
    return streak >= 2 ? QStringLiteral("Дополнение CUDA установлено, но не заработало — %1, после перезапуска — через DirectML").arg(now)
                       : QStringLiteral("Дополнение CUDA установлено, но не заработало — %1").arg(now);
}

void Models::stop() {
    if (m_job)
        m_job->stop();
    if (m_unpackStop)
        m_unpackStop->store(true);
}
