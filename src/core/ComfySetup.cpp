#include "ComfySetup.h"
#include "ComfyServer.h"
#include "Paths.h"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStorageInfo>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace ComfySetup {

namespace {
const QString kRelease = QStringLiteral("https://github.com/comfyanonymous/ComfyUI/releases/download/v%1/").arg(QString::fromLatin1(kVersion));
const QString kCo = QStringLiteral("Comfy-Org/Qwen-Image-2.1"), kCoRev = QStringLiteral("aacf31a6d48e707f352ecba714cee0680da3479b");
const QString kGguf = QStringLiteral("Abiray/Qwen-Image-2.1-GGUF"), kGgufRev = QStringLiteral("c9dd12108f53974cd1e0abd708df042d6df0ca8d");

Download::File hf(const QString &folder, const QString &name, const QString &repo, const QString &rev, const QString &path, qint64 size,
                  const char *sha) {
    return Download::File{QStringLiteral("qwen/%1/%2").arg(folder, name), repo, rev, path, size, QByteArray(sha), {}};
}
Download::File vae() {
    return hf(QStringLiteral("vae"), QStringLiteral("qwen_image_2.1_vae_bf16.safetensors"), kCo, kCoRev,
              QStringLiteral("vae/qwen_image_2.1_vae_bf16.safetensors"), 675509688, "bb21f7473051e1ac368515dd3f2e15cd44d7a11748ee8823e1ddca3e4876b7c9");
}
QString nameOf(const Download::File &f) { return QFileInfo(f.rel).fileName(); }
QString folderOf(const Download::File &f) { return f.rel.section(QLatin1Char('/'), 1, 1); }
}

Portable portable(const Cuda::Gpu &gpu) {
    // свежая сборка (CUDA 13) — драйвер 580+ и видеокарта не старше RTX 20; иначе — на CUDA 12.6
    static const QRegularExpression oldCard(QStringLiteral(R"(GTX\s*(9\d\d|10\d\d)|Quadro [MP]\d|TITAN X)"), QRegularExpression::CaseInsensitiveOption);
    const int drv = gpu.driver.section(QLatin1Char('.'), 0, 0).toInt();
    if (drv >= Cuda::kMinDriver && !oldCard.match(gpu.name).hasMatch())
        return {Download::File{QStringLiteral("downloads/ComfyUI_windows_portable_nvidia.7z"), {}, {}, {}, 2061674932,
                               "e9b0c0ca2cb171082f814489e106e377aaa20034aa3a9acb3ffd32667e95405d",
                               kRelease + QStringLiteral("ComfyUI_windows_portable_nvidia.7z")},
                4609171843};
    return {Download::File{QStringLiteral("downloads/ComfyUI_windows_portable_nvidia_cu126.7z"), {}, {}, {}, 1953377203,
                           "5ee30187506bd2414dc83d8cc5d48002aa91b93d04f2bba8a2a40df2339ffc9c",
                           kRelease + QStringLiteral("ComfyUI_windows_portable_nvidia_cu126.7z")},
            5784032282};
}

Download::File sevenZip() {
    return Download::File{QStringLiteral("tools/7zr.exe"), {}, {}, {}, 600064, "e80db2dad715a6c5adabe292d31ed54e11f4e9b99ca349827b50573b175891bc",
                          QStringLiteral("https://github.com/ip7z/7zip/releases/download/26.06/7zr.exe")};
}

qint64 Tier::bytes() const {
    qint64 b = 0;
    for (const Download::File &f : files)
        b += f.size;
    return b;
}

QList<Tier> tiers() {
    return {
        {QStringLiteral("light"), QStringLiteral("Лёгкий"), QStringLiteral("видеокарта 8–12 ГБ"), QStringLiteral("8–12 ГБ"), QStringLiteral("сжатая, на сложном рисунке чуть хуже"),
         QStringLiteral("qwen_image_2.1_Q4_K_M.gguf"), QStringLiteral("qwen3vl_8b_w4a8.safetensors"), QStringLiteral("qwen_image_2.1_vae_bf16.safetensors"),
         {hf(QStringLiteral("diffusion_models"), QStringLiteral("qwen_image_2.1_Q4_K_M.gguf"), kGguf, kGgufRev, QStringLiteral("qwen_image_2.1_Q4_K_M.gguf"),
             4189343904, "dc956c958fbfa1d5c64ec316d7e865283d17d97a9eb332a4a74a4d63afaae9a5"),
          hf(QStringLiteral("text_encoders"), QStringLiteral("qwen3vl_8b_w4a8.safetensors"), kCo, kCoRev, QStringLiteral("text_encoders/qwen3vl_8b_w4a8.safetensors"),
             6312105364, "7754425e55e7bea2bfde4dde59a4cc236cb44e5ee9c215ea66ef8d47012824eb"),
          vae()}},
        {QStringLiteral("std"), QStringLiteral("Стандарт"), QStringLiteral("12–24 ГБ"), QStringLiteral("12–24 ГБ"), QStringLiteral("почти без потерь и быстро"),
         QStringLiteral("qwen_image_2.1_int8_convrot.safetensors"), QStringLiteral("qwen3vl_8b_int8_convrot.safetensors"), QStringLiteral("qwen_image_2.1_vae_bf16.safetensors"),
         {hf(QStringLiteral("diffusion_models"), QStringLiteral("qwen_image_2.1_int8_convrot.safetensors"), kCo, kCoRev,
             QStringLiteral("diffusion_models/qwen_image_2.1_int8_convrot.safetensors"), 7256783064, "cb74113cb03faecd79611b01fd7fd642f0aa60d6f0b95086abee214d75eaa57d"),
          hf(QStringLiteral("text_encoders"), QStringLiteral("qwen3vl_8b_int8_convrot.safetensors"), kCo, kCoRev,
             QStringLiteral("text_encoders/qwen3vl_8b_int8_convrot.safetensors"), 9350798360, "8bfd0f6e12abf2d2d697ecc888e5e90b0d6741d6708f05799f53afa560452e8f"),
          vae()}},
        {QStringLiteral("max"), QStringLiteral("Максимум"), QStringLiteral("от 24 ГБ видеокарты и 32 ГБ памяти"), QStringLiteral("от 24 ГБ"), QStringLiteral("без сжатия"),
         QStringLiteral("qwen_image_2.1_bf16.safetensors"), QStringLiteral("qwen3vl_8b_bf16.safetensors"), QStringLiteral("qwen_image_2.1_vae_bf16.safetensors"),
         {hf(QStringLiteral("diffusion_models"), QStringLiteral("qwen_image_2.1_bf16.safetensors"), kCo, kCoRev,
             QStringLiteral("diffusion_models/qwen_image_2.1_bf16.safetensors"), 14230280616, "89f4158d066cc33906a199fca85634f766892dd78f49b6698dabf187ac86c4bc"),
          hf(QStringLiteral("text_encoders"), QStringLiteral("qwen3vl_8b_bf16.safetensors"), kCo, kCoRev,
             QStringLiteral("text_encoders/qwen3vl_8b_bf16.safetensors"), 17534334616, "68bdc82bc1b66851162ae656225e7e2068166b603db19bd5d5a3b90eb12669a9"),
          vae()}},
    };
}

const Tier *tier(const QString &key) {
    static const QList<Tier> all = tiers();
    for (const Tier &t : all)
        if (t.key == key)
            return &t;
    return nullptr;
}

QString recommend(int vramMb, double ramGb) {
    // как в старом Transbik: видеокарта меньше 12 ГБ — «Лёгкий», от 23 ГБ (и памяти от 31 ГБ) — «Максимум»
    const double vram = vramMb / 1024.0;
    if (vram > 0 && vram < 12)
        return QStringLiteral("light");
    if (vram >= 23 && (ramGb <= 0 || ramGb >= 31))
        return QStringLiteral("max");
    return QStringLiteral("std");
}

double ramGb() {
#ifdef Q_OS_WIN
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st))
        return std::round(double(st.ullTotalPhys) / (1ull << 30) * 10) / 10;
    return 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && size > 0 ? std::round(double(pages) * size / (1ull << 30) * 10) / 10 : 0;
#endif
}

QString tierOf(const QString &unet, const QString &clip, const QString &vae) {
    for (const Tier &t : tiers())
        if (t.unet == unet && t.clip == clip && t.vae == vae)
            return t.key;
    return {};
}

bool modelsReady(const QString &unet, const QString &clip, const QString &vae) {
    const QDir q(ComfyServer::qwenModels());
    return QFileInfo(q.filePath(QStringLiteral("diffusion_models/") + unet)).isFile() && QFileInfo(q.filePath(QStringLiteral("text_encoders/") + clip)).isFile()
           && QFileInfo(q.filePath(QStringLiteral("vae/") + vae)).isFile();
}

bool installed() {
    const auto inst = ComfyServer::find();
    return inst && inst->own;
}

QString version() {
    QFile f(QDir(ComfyServer::ownDir()).filePath(QStringLiteral("ComfyUI/comfyui_version.py")));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression re(QStringLiteral(R"(__version__\s*=\s*['"]([^'"]+))"));
    return re.match(QString::fromUtf8(f.readAll())).captured(1);
}

qint64 freeBytes(const QString &path) {
    QString p = path;
    while (!p.isEmpty() && !QFileInfo::exists(p))
        p = QFileInfo(p).absolutePath() == p ? QString() : QFileInfo(p).absolutePath();
    return QStorageInfo(p.isEmpty() ? Paths::programDir() : p).bytesAvailable();
}

// ---------------------------------------------------------------- модели у другого ComfyUI

namespace {
bool hasModelFolders(const QDir &d) {
    for (const char *s : {"diffusion_models", "unet", "text_encoders", "clip", "vae"})
        if (QFileInfo(d.filePath(QString::fromLatin1(s))).isDir())
            return true;
    return false;
}
}

QStringList modelsDirsOf(const QString &folder) {
    QStringList out;
    if (folder.isEmpty())
        return out;
    const QDir d(folder);
    if (QFileInfo::exists(d.filePath(QStringLiteral("main.py")))) {
        // ComfyUI Desktop держит модели в ComfyUI-Shared на уровень-другой выше
        for (const QString &up : {QStringLiteral("../../.."), QStringLiteral("../.."), QStringLiteral("..")}) {
            const QString shared = QDir::cleanPath(d.filePath(up + QStringLiteral("/ComfyUI-Shared/models")));
            if (QFileInfo(shared).isDir()) {
                out << shared;
                break;
            }
        }
    }
    // папка ComfyUI (или portable: внутри ещё ComfyUI) — её models; или сама папка models
    for (const QString &sub : {QStringLiteral("models"), QStringLiteral("ComfyUI/models")}) {
        const QString m = QDir::cleanPath(d.filePath(sub));
        if (QFileInfo(m).isDir() && !out.contains(m))
            out << m;
    }
    if (out.isEmpty() && hasModelFolders(d))
        out << QDir::cleanPath(d.absolutePath());
    return out;
}

QStringList legacyModelDirs(const QStringList &extra) {
    QStringList out;
    for (const QString &e : extra)
        for (const QString &m : modelsDirsOf(e))
            if (!out.contains(m))
                out << m;
    QStringList cands;
#ifdef Q_OS_WIN
    for (const char d : QByteArrayLiteral("CDEFG")) {
        const QDir base(QStringLiteral("%1:/Comfy-Desktop/ComfyUI-Installs").arg(QLatin1Char(d)));
        if (base.exists())
            for (const QString &e : base.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
                cands << base.filePath(e + QStringLiteral("/ComfyUI"));
        cands << QStringLiteral("%1:/ComfyUI").arg(QLatin1Char(d));
    }
#endif
    cands << QDir::home().filePath(QStringLiteral("Documents/ComfyUI")) << QDir::home().filePath(QStringLiteral("ComfyUI"));
    const QString own = QDir::cleanPath(QDir(ComfyServer::ownDir()).absolutePath());
    for (const QString &c : cands) {
        const QDir d(c);
        if (!QFileInfo::exists(d.filePath(QStringLiteral("main.py"))) || QDir::cleanPath(QFileInfo(d.absolutePath()).absolutePath()) == own)
            continue;
        for (const QString &m : modelsDirsOf(c))
            if (!out.contains(m))
                out << m;
    }
    return out;
}

QString findLegacy(const QStringList &roots, const QString &folder, const QString &name) {
    // у разных установок папки называются по-разному
    QStringList aliases{folder};
    if (folder == QLatin1String("diffusion_models"))
        aliases << QStringLiteral("unet");
    else if (folder == QLatin1String("text_encoders"))
        aliases << QStringLiteral("clip");
    for (const QString &r : roots)
        for (const QString &a : aliases) {
            const QString p = QDir(r).filePath(a + QLatin1Char('/') + name);
            if (QFileInfo(p).isFile())
                return p;
        }
    return {};
}

int adopt(const QList<Download::File> &files, const QStringList &roots, const std::function<void(qint64, qint64, QString)> &progress,
          const std::shared_ptr<std::atomic_bool> &cancel, QString *error) {
    QList<Copy> todo;
    for (const Download::File &f : files) {
        const QString dst = QDir(Paths::modelsDir()).filePath(f.rel);
        if (QFileInfo(dst).isFile())
            continue;
        const QString src = findLegacy(roots, folderOf(f), nameOf(f));
        if (src.isEmpty())
            continue;
        const qint64 sz = QFileInfo(src).size();
        // тот же файл, что закреплён (по размеру; содержимое проверить можно только чтением всех гигабайт)
        if (f.size > 0 && sz != f.size)
            continue;
        todo << Copy{src, dst, sz};
    }
    return linkOrCopy(todo, progress, cancel, error);
}

int linkOrCopy(const QList<Copy> &todo, const std::function<void(qint64, qint64, QString)> &progress,
               const std::shared_ptr<std::atomic_bool> &cancel, QString *error) {
    qint64 total = 0;
    for (const Copy &it : todo)
        total += it.size;
    int n = 0;
    qint64 done = 0;
    for (const Copy &it : todo) {
        QDir().mkpath(QFileInfo(it.dst).absolutePath());
#ifdef Q_OS_WIN
        const bool linked = CreateHardLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(it.dst).utf16()),
                                            reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(it.src).utf16()), nullptr);
#else
        const bool linked = ::link(QFile::encodeName(it.src).constData(), QFile::encodeName(it.dst).constData()) == 0;
#endif
        if (!linked) {
            // другой диск — копия (с местом проверить заранее)
            if (freeBytes(QFileInfo(it.dst).absolutePath()) < it.size + (qint64(1) << 30)) {
                if (error)
                    *error = QStringLiteral("Чтобы скопировать модель %1 (%2 ГБ), на диске не хватает места.")
                                 .arg(QFileInfo(it.src).fileName()).arg(QString::number(it.size / 1e9, 'f', 1).replace(QLatin1Char('.'), QLatin1Char(',')));
                return n;
            }
            QFile in(it.src), out(it.dst + QStringLiteral(".part"));
            if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) {
                if (error)
                    *error = QStringLiteral("Не копируется модель %1").arg(QFileInfo(it.src).fileName());
                return n;
            }
            qint64 copied = 0;
            QByteArray buf;
            while (!(buf = in.read(8 << 20)).isEmpty()) {
                if (cancel && cancel->load()) {
                    out.close();
                    QFile::remove(out.fileName());
                    if (error)
                        *error = QStringLiteral("Остановлено");
                    return n;
                }
                out.write(buf);
                copied += buf.size();
                if (progress)
                    progress(done + copied, total, QFileInfo(it.src).fileName());
            }
            out.close();
            QFile::remove(it.dst);
            if (!QFile::rename(out.fileName(), it.dst)) {
                if (error)
                    *error = QStringLiteral("Не копируется модель %1").arg(QFileInfo(it.src).fileName());
                return n;
            }
        }
        done += it.size;
        if (progress)
            progress(done, total, QFileInfo(it.src).fileName());
        ++n;
    }
    return n;
}

// ---------------------------------------------------------------- распаковка

QString extract(const QString &sevenZip, const QString &archive, const std::function<void(int)> &progress,
                const std::shared_ptr<std::atomic_bool> &cancel) {
    const QString root = Paths::programDir();
    const QString tmp = QDir(root).filePath(QStringLiteral("comfy.part"));
    QDir(tmp).removeRecursively();
    QDir().mkpath(tmp);
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= CREATE_NO_WINDOW; });
#endif
    p.start(sevenZip, {QStringLiteral("x"), archive, QStringLiteral("-o") + tmp, QStringLiteral("-y"), QStringLiteral("-bsp1"), QStringLiteral("-bso0"),
                       QStringLiteral("-bse1")});
    if (!p.waitForStarted(30000)) {
        QDir(tmp).removeRecursively();
        return QStringLiteral("Не запускается распаковщик 7-Zip: %1").arg(p.errorString());
    }
    static const QRegularExpression pct(QStringLiteral(R"((\d{1,3})%)"));
    QByteArray tail;
    int shown = -1;
    while (p.state() != QProcess::NotRunning) {
        p.waitForReadyRead(500);
        tail = (tail + p.readAll()).right(4000);
        QRegularExpressionMatch last;
        for (auto it = pct.globalMatch(QString::fromLatin1(tail)); it.hasNext();)
            last = it.next();
        if (last.hasMatch()) {
            const int v = std::min(100, last.captured(1).toInt());
            if (v != shown && progress)
                progress(shown = v);
        }
        if (cancel && cancel->load()) {
            p.kill();
            p.waitForFinished(5000);
            QDir(tmp).removeRecursively();
            return QStringLiteral("Остановлено");
        }
    }
    tail += p.readAll();
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        QDir(tmp).removeRecursively();
        QFile::remove(archive);          // архив, скорее всего, битый — в следующий раз скачается заново
        return QStringLiteral("Архив ComfyUI не распаковался (%1). Нажми «Скачать» ещё раз.")
            .arg(QString::fromLocal8Bit(tail).remove(QLatin1Char('\b')).trimmed().right(300));
    }
    QString inner = QDir(tmp).filePath(QStringLiteral("ComfyUI_windows_portable"));
    if (!QFileInfo(inner).isDir()) {
        const QStringList dirs = QDir(tmp).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        inner = dirs.size() == 1 ? QDir(tmp).filePath(dirs[0]) : tmp;
    }
    if (!QFileInfo::exists(QDir(inner).filePath(QStringLiteral("ComfyUI/main.py"))) ||
        !QFileInfo::exists(QDir(inner).filePath(QStringLiteral("python_embeded/python.exe")))) {
        QDir(tmp).removeRecursively();
        return QStringLiteral("В архиве ComfyUI не оказалось нужных файлов. Нажми «Скачать» ещё раз.");
    }
    const QString dst = ComfyServer::ownDir();
    if (QFileInfo::exists(dst)) {            // прежняя (сломанная) установка
        const QString old = QDir(root).filePath(QStringLiteral("comfy.old"));
        QDir(old).removeRecursively();
        QDir().rename(dst, old);
        QDir(old).removeRecursively();
    }
    if (!QDir().rename(inner, dst)) {
        QDir(tmp).removeRecursively();
        return QStringLiteral("Не получилось переложить ComfyUI в %1").arg(QDir::toNativeSeparators(dst));
    }
    QDir(tmp).removeRecursively();
    if (progress)
        progress(100);
    return {};
}

QString ensureGguf(const QString &python) {
    QProcess p;
#ifdef Q_OS_WIN
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= CREATE_NO_WINDOW; });
#endif
    p.start(python, {QStringLiteral("-s"), QStringLiteral("-c"), QStringLiteral("import gguf")});
    if (p.waitForFinished(60000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0)
        return {};
    p.start(python, {QStringLiteral("-s"), QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"), QStringLiteral("--disable-pip-version-check"),
                     QStringLiteral("--no-warn-script-location"), QStringLiteral("gguf>=0.13.0")});
    if (!p.waitForFinished(600000) || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
        return QStringLiteral("Не получилось поставить пакет gguf для «Лёгкой» модели: %1")
            .arg(QString::fromLocal8Bit(p.readAllStandardError() + p.readAllStandardOutput()).trimmed().right(300));
    return {};
}

qint64 removeTier(const Tier &t, const QStringList &keep) {
    qint64 freed = 0;
    for (const Download::File &f : t.files) {
        const QString p = QDir(Paths::modelsDir()).filePath(f.rel);
        if (keep.contains(nameOf(f)) || !QFileInfo(p).isFile())
            continue;
        const qint64 sz = QFileInfo(p).size();
        if (QFile::remove(p))
            freed += sz;
    }
    return freed;
}

bool removeComfy() {
    const QString d = ComfyServer::ownDir();
    if (!QFileInfo::exists(d))
        return true;
    const QString old = QDir(Paths::programDir()).filePath(QStringLiteral("comfy.old"));
    QDir(old).removeRecursively();
    if (!QDir().rename(d, old))
        return QDir(d).removeRecursively();
    return QDir(old).removeRecursively();
}

}
