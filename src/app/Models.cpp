#include "Models.h"
#include "core/ComfySetup.h"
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
        emit comfyChanged();     // от видеокарты зависят сборка ComfyUI и совет модели Qwen
    });
    watch->setFuture(QtConcurrent::run([] {
        // для проверки разработчиком без NVIDIA: TRANSBIK_DEV_NVIDIA="имя,драйвер[,память МБ]"
        const QString dev = qEnvironmentVariable("TRANSBIK_DEV_NVIDIA");
        if (!dev.isEmpty()) {
            Cuda::Gpu g;
            g.name = dev.section(QLatin1Char(','), 0, 0);
            g.driver = dev.section(QLatin1Char(','), 1, 1);
            g.driverOk = g.driver.section(QLatin1Char('.'), 0, 0).toInt() >= Cuda::kMinDriver;
            g.vramMb = dev.section(QLatin1Char(','), 2, 2).toInt();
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
    if (m_kind == Kind::Qwen) {
        if (!m_qTitle.isEmpty())
            return m_qTitle;
        auto gb = [](qint64 b) { return QString::number(b / 1e9, 'f', 1).replace(QLatin1Char('.'), QLatin1Char(',')); };
        if (m_qStage == QStage::Download)
            return QStringLiteral("Скачиваю ComfyUI · %1 из %2 ГБ").arg(gb(m_done), gb(m_total));
        const ComfySetup::Tier *t = ComfySetup::tier(m_qTier);
        return QStringLiteral("Качаю модель Qwen «%1» · %2 из %3 ГБ").arg(t ? t->title : QString(), gb(m_done), gb(m_total));
    }
    switch (m_kind) {
    case Kind::Cuda: return QStringLiteral("Скачиваю дополнение CUDA · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
    case Kind::Lama: return QStringLiteral("Скачиваю умную заливку LaMa · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
    case Kind::Sam: return QStringLiteral("Скачиваю модель «По объекту» · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
    default: return QStringLiteral("Скачиваю модели поиска текста · %1 из %2 МБ").arg(mb(m_done), mb(m_total));
    }
}

bool Models::autoDownload() const { return m_settings && m_settings->value(QStringLiteral("models/autoDownload"), false).toBool(); }

void Models::setAutoDownload(bool on) {
    if (m_settings && on != autoDownload())
        m_settings->setValue(QStringLiteral("models/autoDownload"), on);
}

int Models::findMb() const { return int(qRound64(Download::totalSize(Download::findModels()) / 1e6)); }

bool Models::lamaReady() const { return Download::ready(Paths::modelsDir(), Download::lamaModels()); }
int Models::lamaMb() const { return int(qRound64(Download::totalSize(Download::lamaModels()) / 1e6)); }
bool Models::samReady() const { return Download::ready(Paths::modelsDir(), Download::samModels()); }
int Models::samMb() const { return int(qRound64(Download::totalSize(Download::samModels()) / 1e6)); }

void Models::downloadFind() { enqueue(Kind::Find); }
void Models::downloadLama() { enqueue(Kind::Lama); }
void Models::downloadSam() { enqueue(Kind::Sam); }

void Models::enqueue(Kind kind) {
    if (m_kind == kind || m_queue.contains(kind))
        return;                              // уже качается или ждёт
    if (m_kind != Kind::None) {
        m_queue << kind;
        emit stateChanged();
        return;
    }
    startKind(kind);
}

void Models::startKind(Kind kind) {
    if (kind == Kind::Qwen) {
        m_kind = kind;
        m_qStage = QStage::None;
        m_qCancel = std::make_shared<std::atomic_bool>(false);
        emit stateChanged();
        qwenStep();
        return;
    }
    const bool ready = kind == Kind::Find ? findReady() : kind == Kind::Lama ? lamaReady() : kind == Kind::Sam ? samReady() : false;
    if (ready) {                             // уже на месте
        if (kind == Kind::Find)
            emit finished(true, false, {});
        else if (kind == Kind::Lama)
            emit lamaFinished(true, false, {});
        else if (kind == Kind::Sam)
            emit samFinished(true, false, {});
        next();
        return;
    }
    m_kind = kind;
    if (kind == Kind::Cuda) {
        startJob(Cuda::downloadDir(), Cuda::wheels(), {});
        qInfo().noquote() << QStringLiteral("Скачиваю дополнение CUDA (%1 ГБ)").arg(cudaGb());
    } else {
        // для проверки разработчиком: свои адреса вместо Hugging Face (файлы всё равно сверяются по SHA-256)
        QStringList hosts = Download::defaultHosts();
        const QString dev = qEnvironmentVariable("TRANSBIK_DEV_MODEL_HOSTS");
        if (!dev.isEmpty())
            hosts = dev.split(QLatin1Char(','), Qt::SkipEmptyParts);
        const QList<Download::File> files = kind == Kind::Find ? Download::findModels() : kind == Kind::Lama ? Download::lamaModels() : Download::samModels();
        startJob(Paths::modelsDir(), files, hosts);
        qInfo().noquote() << (kind == Kind::Find ? QStringLiteral("Скачиваю модели поиска текста")
                              : kind == Kind::Lama ? QStringLiteral("Скачиваю умную заливку LaMa") : QStringLiteral("Скачиваю модель «По объекту» SAM"));
    }
    m_job->start();
}

void Models::next() {
    m_kind = Kind::None;
    if (!m_queue.isEmpty())
        startKind(m_queue.takeFirst());
    emit stateChanged();
    emit progressChanged();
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
        if (m_kind == Kind::Cuda) {
            cudaDownloaded(ok, stopped, error);
            return;
        }
        if (m_kind == Kind::Qwen) {
            qwenJobDone(ok, stopped, error);
            return;
        }
        const Kind kind = m_kind;
        const QString what = kind == Kind::Lama ? QStringLiteral("Умная заливка LaMa") : kind == Kind::Sam ? QStringLiteral("Модель «По объекту»")
                                                                                            : QStringLiteral("Модели поиска текста");
        QString msg;
        if (ok) {
            msg = what + (kind == Kind::Find ? QStringLiteral(" скачаны") : QStringLiteral(" скачана"));
            qInfo().noquote() << QStringLiteral("%1: %2 МБ за %3 с").arg(msg, mb(m_total)).arg(m_clock.elapsed() / 1000.0, 0, 'f', 1);
        } else if (stopped) {
            msg = QStringLiteral("Скачивание остановлено: %1 из %2 МБ. Скачанное не пропадёт — продолжится с того же места").arg(mb(m_done), mb(m_total));
            qInfo().noquote() << msg;
        } else {
            msg = (kind == Kind::Find ? QStringLiteral("Модели не скачались: %1").arg(error) : QStringLiteral("%1 не скачалась: %2").arg(what, error))
                  + QStringLiteral(". Скачанное не пропадёт — попробуй ещё раз позже");
            qWarning().noquote() << msg;
        }
        // остановили — очередь тоже снимается (каждое ждавшее узнаёт, что не скачано)
        QList<Kind> dropped;
        if (stopped)
            dropped.swap(m_queue);
        next();
        emit readyChanged();
        if (kind == Kind::Lama)
            emit lamaFinished(ok, stopped, msg);
        else if (kind == Kind::Sam)
            emit samFinished(ok, stopped, msg);
        else
            emit finished(ok, stopped, msg);
        for (Kind k : dropped)
            finishDropped(k, msg);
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

void Models::downloadCuda() { enqueue(Kind::Cuda); }

void Models::cudaDownloaded(bool ok, bool stopped, const QString &error) {
    auto done = [this](bool ok, bool stopped, const QString &msg) {
        m_unpacking = false;
        m_unpackStop.reset();
        if (ok)
            qInfo().noquote() << msg;
        else
            qWarning().noquote() << msg;
        QList<Kind> dropped;
        if (stopped)
            dropped.swap(m_queue);
        next();
        emit cudaFinished(ok, stopped, msg);
        for (Kind k : dropped)
            finishDropped(k, msg);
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

void Models::finishDropped(Kind kind, const QString &msg) {
    if (kind == Kind::Find)
        emit finished(false, true, msg);
    else if (kind == Kind::Lama)
        emit lamaFinished(false, true, msg);
    else if (kind == Kind::Sam)
        emit samFinished(false, true, msg);
    else if (kind == Kind::Cuda)
        emit cudaFinished(false, true, msg);
    else if (kind == Kind::Qwen)
        emit qwenFinished(false, true, msg);
}

void Models::stop() {
    if (m_qCancel)
        m_qCancel->store(true);           // распаковка, пакет gguf, копирование моделей
    if (m_job)
        m_job->stop();
    if (m_unpackStop)
        m_unpackStop->store(true);
}
