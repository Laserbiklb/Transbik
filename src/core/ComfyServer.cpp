#include "ComfyServer.h"
#include "Comfy.h"
#include "Paths.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QProcess>
#include <QTcpSocket>
#include <QThread>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#include <sys/prctl.h>
#endif

namespace ComfyServer {

namespace {
QMutex g_start;                    // один запуск за раз
QMutex g_mu;                       // g_proc, g_url
QPointer<QProcess> g_proc;
QString g_url;
#ifdef Q_OS_WIN
HANDLE g_job = nullptr;            // задание Windows: ComfyUI умирает вместе с программой
#endif

// Папки моделей ComfyUI, которые отдаём ему из models\qwen (как в старом Transbik)
const char *const kFolders[] = {"checkpoints", "classifiers", "clip_vision", "configs", "controlnet", "diffusers", "diffusion_models",
                                "embeddings", "gligen", "hypernetworks", "latent_upscale_models", "loras", "model_patches",
                                "audio_encoders", "photomaker", "style_models", "text_encoders", "upscale_models", "vae", "vae_approx",
                                "clip", "unet", "detection"};

QString yamlString(const QString &s) {
    QString o = s;
    o.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + o + QLatin1Char('"');
}

bool portBusy(int port) {
    QTcpSocket s;
    s.connectToHost(QStringLiteral("127.0.0.1"), quint16(port));
    const bool busy = s.waitForConnected(300);
    s.abort();
    return busy;
}

void tieToUs(QProcess *p) {
#ifdef Q_OS_WIN
    // Windows: задание с «убить при закрытии» — ComfyUI закроется вместе с Transbik, даже при аварийном закрытии
    // (иначе он остался бы в фоне и держал память видеокарты)
    if (!g_job) {
        g_job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
    if (HANDLE h = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(p->processId()))) {
        AssignProcessToJobObject(g_job, h);
        CloseHandle(h);
    }
#else
    Q_UNUSED(p)
#endif
}
}

QString ownDir() { return QDir(Paths::programDir()).filePath(QStringLiteral("comfy")); }
QString qwenModels() { return QDir(Paths::programDir()).filePath(QStringLiteral("models/qwen")); }
QString logPath() { return QDir(Paths::logsDir()).filePath(QStringLiteral("comfyui.log")); }

QString nodesDir() {
    // рядом с программой; в сборке для проверок — рядом с исполняемым файлом
    for (const QString &d : {QDir(Paths::programDir()).filePath(QStringLiteral("comfy_nodes")),
                             QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("comfy_nodes"))})
        if (QFileInfo::exists(QDir(d).filePath(QStringLiteral("transbik/__init__.py"))))
            return d;
    return QDir(Paths::programDir()).filePath(QStringLiteral("comfy_nodes"));
}

std::optional<Install> find(const QString &pref) {
    QStringList cands;
    if (!pref.trimmed().isEmpty())
        cands << pref.trimmed();
    cands << QDir(ownDir()).filePath(QStringLiteral("ComfyUI"));
    for (const QString &c : cands) {
        const QDir d(c);
        if (!QFileInfo::exists(d.filePath(QStringLiteral("main.py"))))
            continue;
        // portable — python_embeded рядом; ComfyUI Desktop — .venv; standalone — standalone-env
        const QStringList pys{QDir(d.filePath(QStringLiteral(".."))).filePath(QStringLiteral("python_embeded/python.exe")),
                              d.filePath(QStringLiteral(".venv/Scripts/python.exe")),
                              QDir(d.filePath(QStringLiteral(".."))).filePath(QStringLiteral("standalone-env/python.exe")),
                              QDir(d.filePath(QStringLiteral(".."))).filePath(QStringLiteral("venv/bin/python")),   // Linux (проверки)
                              d.filePath(QStringLiteral(".venv/bin/python"))};
        for (const QString &py : pys)
            if (QFileInfo::exists(py))
                return Install{QDir::cleanPath(d.absolutePath()), QDir::cleanPath(QFileInfo(py).absoluteFilePath()),
                               QDir::cleanPath(QFileInfo(QDir(d.filePath(QStringLiteral(".."))).absolutePath()).absoluteFilePath()) == QDir::cleanPath(ownDir())};
    }
    return std::nullopt;
}

QString runningUrl() {
    QMutexLocker lock(&g_mu);
    return g_proc && g_proc->state() != QProcess::NotRunning ? g_url : QString();
}

QString start(const QString &pref, const std::function<void(double)> &tick, const std::shared_ptr<std::atomic_bool> &cancel,
              QString *error) {
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return QString();
    };
    QElapsedTimer t;
    t.start();
    // уже запускают (заранее, в фоне) — ждём тот же запуск
    while (!g_start.tryLock(1000)) {
        if (cancel && cancel->load())
            return fail(QStringLiteral("Остановлено"));
        if (tick)
            tick(t.elapsed() / 1000.0);
    }
    struct Unlock { ~Unlock() { g_start.unlock(); } } unlock;
    if (const QString u = runningUrl(); !u.isEmpty() && Comfy::alive(u))
        return u;
    const std::optional<Install> inst = find(pref);
    if (!inst)
        return fail(QStringLiteral("ComfyUI ещё не установлен: текст поверх рисунка стирает Qwen в ComfyUI. "
                                   "Установить: Настройки → «ComfyUI и Qwen» → «Скачать»."));
    int port = 8188;
    for (int p = 8188; p < 8200; ++p)
        if (!portBusy(p)) {
            port = p;
            break;
        }
    // модели Qwen и свои узлы — из папки программы
    const QDir qm(qwenModels());
    for (const char *f : {"diffusion_models", "text_encoders", "vae"})
        QDir().mkpath(qm.filePath(QString::fromLatin1(f)));
    QStringList yaml{QStringLiteral("transbik:"), QStringLiteral("  base_path: ") + yamlString(QDir::toNativeSeparators(qm.absolutePath()))};
    for (const char *f : kFolders)
        if (qm.exists(QString::fromLatin1(f)))
            yaml << QStringLiteral("  %1: %1").arg(QString::fromLatin1(f));
    yaml << QStringLiteral("  custom_nodes: ") + yamlString(QDir::toNativeSeparators(nodesDir()));
    const QString cfg = QDir(Paths::dataDir()).filePath(QStringLiteral("comfy_paths.yaml"));
    QFile cf(cfg);
    if (!cf.open(QIODevice::WriteOnly | QIODevice::Truncate) || cf.write((yaml.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8()) < 0)
        return fail(QStringLiteral("Не записывается файл настроек ComfyUI: %1").arg(QDir::toNativeSeparators(cfg)));
    cf.close();
    QStringList args{QStringLiteral("-s"), QDir(inst->dir).filePath(QStringLiteral("main.py")), QStringLiteral("--listen"), QStringLiteral("127.0.0.1"),
                     QStringLiteral("--port"), QString::number(port), QStringLiteral("--disable-auto-launch"),
                     QStringLiteral("--extra-model-paths-config"), cfg};
    if (qEnvironmentVariableIsSet("TRANSBIK_DEV_COMFY_CPU"))
        args << QStringLiteral("--cpu");          // проверки без видеокарты
    QFile::remove(logPath());
    auto *proc = new QProcess;
    proc->setWorkingDirectory(inst->dir);
    proc->setProgram(inst->python);
    proc->setArguments(args);
    proc->setStandardOutputFile(logPath());
    proc->setProcessChannelMode(QProcess::MergedChannels);
    proc->setStandardInputFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= CREATE_NO_WINDOW; });
#else
    proc->setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGTERM); });
#endif
    qInfo().noquote() << QStringLiteral("Запускаю ComfyUI: %1 %2").arg(inst->python, args.join(QLatin1Char(' ')));
    proc->start();
    if (!proc->waitForStarted(30000)) {
        const QString why = proc->errorString();
        delete proc;
        return fail(QStringLiteral("ComfyUI не запустился: %1").arg(why));
    }
    tieToUs(proc);
    // процесс живёт дольше этой фоновой работы — отдаём его главному потоку
    if (QCoreApplication::instance())
        proc->moveToThread(QCoreApplication::instance()->thread());
    const QString url = QStringLiteral("http://127.0.0.1:%1").arg(port);
    {
        QMutexLocker lock(&g_mu);
        if (g_proc)
            g_proc->deleteLater();
        g_proc = proc;
        g_url = url;
    }
    for (;;) {
        if (cancel && cancel->load()) {
            stop();
            return fail(QStringLiteral("Остановлено"));
        }
        if (proc->state() == QProcess::NotRunning)
            return fail(QStringLiteral("ComfyUI не запустился (подробности в файле data\\logs\\comfyui.log в папке программы). "
                                       "Нажми «Старт» ещё раз; если повторится — собери отчёт об ошибке."));
        if (Comfy::alive(url)) {
            qInfo().noquote() << QStringLiteral("ComfyUI запущен за %1 с: %2").arg(t.elapsed() / 1000).arg(url);
            return url;
        }
        if (t.elapsed() > 600000) {
            stop();
            return fail(QStringLiteral("ComfyUI не ответил за 10 минут. Нажми «Старт» ещё раз."));
        }
        if (tick)
            tick(t.elapsed() / 1000.0);
        QThread::msleep(2000);
    }
}

namespace {
// Windows: terminate() просит закрыться окно, а у ComfyUI окна нет — просьба не доходит, и программа ждала бы
// 10 секунд при каждом закрытии. Поэтому сразу завершаем (как старый Transbik)
void askToClose(QProcess *p) {
#ifdef Q_OS_WIN
    p->kill();
#else
    p->terminate();
#endif
}
}

void stop() {
    QPointer<QProcess> p;
    {
        QMutexLocker lock(&g_mu);
        p = g_proc;
        g_proc = nullptr;
        g_url.clear();
    }
    if (!p)
        return;
    if (QThread::currentThread() != p->thread()) {      // процесс живёт в главном потоке — закрываем там
        QMetaObject::invokeMethod(p, [p] {
            if (!p)
                return;
            askToClose(p);
            if (!p->waitForFinished(10000))
                p->kill();
            p->deleteLater();
        }, Qt::QueuedConnection);
        return;
    }
    if (p->state() != QProcess::NotRunning) {
        qInfo().noquote() << QStringLiteral("Закрываю ComfyUI");
        askToClose(p);
        if (!p->waitForFinished(10000)) {
            p->kill();
            p->waitForFinished(3000);
        }
    }
    p->deleteLater();
}

}
