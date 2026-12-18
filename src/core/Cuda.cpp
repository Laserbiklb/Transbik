#include "Cuda.h"
#include "Paths.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtEndian>
#include <algorithm>
#include <zlib.h>

namespace Cuda {

namespace {
// Какие DLL взять из архивов и их размеры после распаковки (сверено со списком архивов).
// TensorRT, nvBLAS и cuFFTW не нужны.
struct Want {
    const char *entry;
    qint64 size;
};
const Want kWant[] = {
    {"onnxruntime/capi/onnxruntime.dll", 22056248},
    {"onnxruntime/capi/onnxruntime_providers_cuda.dll", 186558776},
    {"onnxruntime/capi/onnxruntime_providers_shared.dll", 21856},
    {"nvidia/cu13/bin/x86_64/cudart64_13.dll", 551024},
    {"nvidia/cu13/bin/x86_64/nvrtc-builtins64_135.dll", 7404656},
    {"nvidia/cu13/bin/x86_64/nvrtc64_130_0.dll", 111767152},
    {"nvidia/cu13/bin/x86_64/nvJitLink_130_0.dll", 103557232},
    {"nvidia/cu13/bin/x86_64/cublas64_13.dll", 45290096},
    {"nvidia/cu13/bin/x86_64/cublasLt64_13.dll", 462043760},
    {"nvidia/cu13/bin/x86_64/cufft64_12.dll", 236194928},
    {"nvidia/cu13/bin/x86_64/curand64_10.dll", 105042032},
    {"nvidia/cudnn/bin/cudnn64_9.dll", 275056},
    {"nvidia/cudnn/bin/cudnn_adv64_9.dll", 89197168},
    {"nvidia/cudnn/bin/cudnn_cnn64_9.dll", 1462384},
    {"nvidia/cudnn/bin/cudnn_engines_precompiled64_9.dll", 220987504},
    {"nvidia/cudnn/bin/cudnn_engines_runtime_compiled64_9.dll", 35322992},
    {"nvidia/cudnn/bin/cudnn_engines_tensor_ir64_9.dll", 156784},
    {"nvidia/cudnn/bin/cudnn_ext64_9.dll", 130672},
    {"nvidia/cudnn/bin/cudnn_graph64_9.dll", 126057584},
    {"nvidia/cudnn/bin/cudnn_heuristic64_9.dll", 97306224},
    {"nvidia/cudnn/bin/cudnn_ops64_9.dll", 33081968},
};
const char kVersion[] = "onnxruntime-gpu 1.32.0 · CUDA 13 · cuDNN 9.29";

// В каком архиве NVIDIA лежит DLL (по имени)
QString wheelOf(const QString &entry) {
    const QString f = QFileInfo(entry).fileName();
    if (f.startsWith(QLatin1String("cudnn"))) return QStringLiteral("nvidia_cudnn_cu13");
    if (f.startsWith(QLatin1String("cudart"))) return QStringLiteral("nvidia_cuda_runtime");
    if (f.startsWith(QLatin1String("nvrtc"))) return QStringLiteral("nvidia_cuda_nvrtc");
    if (f.startsWith(QLatin1String("nvJitLink"))) return QStringLiteral("nvidia_nvjitlink");
    if (f.startsWith(QLatin1String("cublas"))) return QStringLiteral("nvidia_cublas");
    if (f.startsWith(QLatin1String("cufft"))) return QStringLiteral("nvidia_cufft");
    if (f.startsWith(QLatin1String("curand"))) return QStringLiteral("nvidia_curand");
    return {};
}

QString baseName(const char *entry) { return QFileInfo(QString::fromLatin1(entry)).fileName(); }

// ---- Чтение zip (архив .whl) по частям: DLL до 460 МБ не держим в памяти целиком ----
struct Entry {
    QString name;
    quint16 method = 0;
    quint32 crc = 0;
    qint64 packed = 0, size = 0, local = 0; // local — где заголовок файла в архиве
};

template <typename T> T le(const char *p) { return qFromLittleEndian<T>(p); }

// Оглавление архива (центральный каталог), с поддержкой zip64
bool readDirectory(QFile &f, QList<Entry> *out, QString *why) {
    const qint64 n = f.size();
    const qint64 tail = qMin<qint64>(n, 65557 + 20);
    f.seek(n - tail);
    const QByteArray t = f.read(tail);
    int eocd = -1;
    for (int i = int(t.size()) - 22; i >= 0; --i)
        if (le<quint32>(t.constData() + i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd < 0) {
        *why = QStringLiteral("архив повреждён (нет оглавления)");
        return false;
    }
    qint64 count = le<quint16>(t.constData() + eocd + 10);
    qint64 dirSize = le<quint32>(t.constData() + eocd + 12);
    qint64 dirOffset = le<quint32>(t.constData() + eocd + 16);
    if (eocd >= 20 && le<quint32>(t.constData() + eocd - 20) == 0x07064b50) { // zip64
        f.seek(qint64(le<quint64>(t.constData() + eocd - 20 + 8)));
        const QByteArray z = f.read(56);
        if (z.size() < 56 || le<quint32>(z.constData()) != 0x06064b50) {
            *why = QStringLiteral("архив повреждён (zip64)");
            return false;
        }
        count = qint64(le<quint64>(z.constData() + 32));
        dirSize = qint64(le<quint64>(z.constData() + 40));
        dirOffset = qint64(le<quint64>(z.constData() + 48));
    }
    if (dirOffset < 0 || dirSize < 0 || dirOffset + dirSize > n || dirSize > (64 << 20)) {
        *why = QStringLiteral("архив повреждён (оглавление вне файла)");
        return false;
    }
    f.seek(dirOffset);
    const QByteArray d = f.read(dirSize);
    const char *p = d.constData(), *end = p + d.size();
    for (qint64 i = 0; i < count; ++i) {
        if (end - p < 46 || le<quint32>(p) != 0x02014b50) {
            *why = QStringLiteral("архив повреждён (запись оглавления)");
            return false;
        }
        Entry e;
        e.method = le<quint16>(p + 10);
        e.crc = le<quint32>(p + 16);
        e.packed = le<quint32>(p + 20);
        e.size = le<quint32>(p + 24);
        const int nameLen = le<quint16>(p + 28), extraLen = le<quint16>(p + 30), commentLen = le<quint16>(p + 32);
        e.local = le<quint32>(p + 42);
        if (end - p < 46 + nameLen + extraLen + commentLen) {
            *why = QStringLiteral("архив повреждён (запись оглавления)");
            return false;
        }
        e.name = QString::fromUtf8(p + 46, nameLen);
        // zip64: настоящие размеры и место — в дополнительном поле, по порядку тех, что равны 0xFFFFFFFF
        const char *x = p + 46 + nameLen, *xe = x + extraLen;
        while (xe - x >= 4) {
            const quint16 id = le<quint16>(x), len = le<quint16>(x + 2);
            if (xe - x - 4 < len)
                break;
            if (id == 0x0001) {
                const char *v = x + 4, *ve = v + len;
                if (e.size == 0xFFFFFFFF && ve - v >= 8) { e.size = qint64(le<quint64>(v)); v += 8; }
                if (e.packed == 0xFFFFFFFF && ve - v >= 8) { e.packed = qint64(le<quint64>(v)); v += 8; }
                if (e.local == 0xFFFFFFFF && ve - v >= 8) { e.local = qint64(le<quint64>(v)); v += 8; }
            }
            x += 4 + len;
        }
        out->append(e);
        p += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

// Распаковать одну запись в файл, сверяя CRC-32 и размер
const QString kStopped = QStringLiteral("остановлено");

bool extract(QFile &zip, const Entry &e, const QString &target, const std::function<void(qint64)> &step, const std::atomic_bool *stop,
             QString *why) {
    zip.seek(e.local);
    const QByteArray h = zip.read(30);
    if (h.size() < 30 || le<quint32>(h.constData()) != 0x04034b50) {
        *why = QStringLiteral("архив повреждён (%1)").arg(e.name);
        return false;
    }
    zip.seek(e.local + 30 + le<quint16>(h.constData() + 26) + le<quint16>(h.constData() + 28));
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *why = QStringLiteral("не получилось записать %1: %2").arg(QDir::toNativeSeparators(target), out.errorString());
        return false;
    }
    constexpr qint64 kChunk = 1 << 20;
    QByteArray in(kChunk, Qt::Uninitialized), buf(4 * kChunk, Qt::Uninitialized);
    quint32 crc = quint32(crc32(0, nullptr, 0));
    qint64 left = e.packed, written = 0;
    bool stopped = false;
    auto put = [&](const char *data, qint64 len) {
        if (stop && stop->load()) {
            stopped = true;
            return false;
        }
        crc = quint32(crc32_z(crc, reinterpret_cast<const Bytef *>(data), size_t(len)));
        written += len;
        if (out.write(data, len) != len)
            return false;
        if (step)
            step(len);
        return true;
    };
    if (e.method == 0) { // без сжатия
        while (left > 0) {
            const qint64 got = zip.read(in.data(), qMin(left, kChunk));
            if (got <= 0 || !put(in.constData(), got)) {
                *why = stopped ? kStopped : QStringLiteral("не получилось распаковать %1").arg(e.name);
                return false;
            }
            left -= got;
        }
    } else if (e.method == 8) { // deflate
        z_stream z{};
        if (inflateInit2(&z, -MAX_WBITS) != Z_OK) {
            *why = QStringLiteral("не получилось распаковать %1").arg(e.name);
            return false;
        }
        int r = Z_OK;
        while (r != Z_STREAM_END) {
            if (z.avail_in == 0) {
                const qint64 got = left > 0 ? zip.read(in.data(), qMin(left, kChunk)) : 0;
                if (got <= 0)
                    break;
                left -= got;
                z.next_in = reinterpret_cast<Bytef *>(in.data());
                z.avail_in = uInt(got);
            }
            z.next_out = reinterpret_cast<Bytef *>(buf.data());
            z.avail_out = uInt(buf.size());
            r = inflate(&z, Z_NO_FLUSH);
            if (r != Z_OK && r != Z_STREAM_END)
                break;
            if (!put(buf.constData(), buf.size() - z.avail_out)) {
                r = Z_ERRNO;
                break;
            }
        }
        inflateEnd(&z);
        if (r != Z_STREAM_END) {
            *why = stopped ? kStopped : r == Z_ERRNO ? QStringLiteral("не получилось записать %1: %2").arg(QDir::toNativeSeparators(target), out.errorString())
                                : QStringLiteral("архив повреждён (%1)").arg(e.name);
            return false;
        }
    } else {
        *why = QStringLiteral("неизвестное сжатие в архиве (%1)").arg(e.name);
        return false;
    }
    if (written != e.size || crc != e.crc) {
        *why = QStringLiteral("архив повреждён (%1 не сходится)").arg(e.name);
        return false;
    }
    if (!out.flush()) {
        *why = QStringLiteral("не получилось записать %1: %2").arg(QDir::toNativeSeparators(target), out.errorString());
        return false;
    }
    return true;
}
} // namespace

QString unzip(const QString &zipPath, const QHash<QString, QString> &targets, const std::function<void(qint64)> &step,
              const std::atomic_bool *stop) {
    QFile zip(zipPath);
    if (!zip.open(QIODevice::ReadOnly))
        return QStringLiteral("не открылся архив %1").arg(QDir::toNativeSeparators(zipPath));
    QList<Entry> entries;
    QString why;
    if (!readDirectory(zip, &entries, &why))
        return why;
    int found = 0;
    for (const Entry &e : entries) {
        const auto it = targets.constFind(e.name);
        if (it == targets.constEnd())
            continue;
        if (!extract(zip, e, it.value(), step, stop, &why))
            return why;
        ++found;
    }
    if (found < targets.size())
        for (auto it = targets.constBegin(); it != targets.constEnd(); ++it)
            if (!std::any_of(entries.cbegin(), entries.cend(), [&](const Entry &e) { return e.name == it.key(); }))
                return QStringLiteral("в архиве нет %1").arg(it.key());
    return {};
}

QList<Download::File> wheels() {
    return {
        {QStringLiteral("onnxruntime_gpu-1.32.0-cp313-cp313-win_amd64.whl"), {}, {}, QStringLiteral("onnxruntime_gpu-1.32.0-cp313-cp313-win_amd64.whl"), 157777759, "9e7b6b5772c5cd99be9c47dace5f0b2faf4608f6ab638cdc0bccc096405baaee",
         QStringLiteral("https://files.pythonhosted.org/packages/36/6e/1e44789fd69794182cf522455ad39b430794e048e97dd72f423406b1e633/onnxruntime_gpu-1.32.0-cp313-cp313-win_amd64.whl")},
        {QStringLiteral("nvidia_cuda_runtime-13.5.76-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_cuda_runtime-13.5.76-py3-none-win_amd64.whl"), 2799982, "424d690b162ede9cfca058fb9f48a195d34cd67a424040a75fceb467b5caf9c8",
         QStringLiteral("https://files.pythonhosted.org/packages/37/8c/a1a67a5279c74ee8c81645b7525f20fe9a7470015d5af6c6a0146a9b6977/nvidia_cuda_runtime-13.5.76-py3-none-win_amd64.whl")},
        {QStringLiteral("nvidia_cuda_nvrtc-13.5.79-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_cuda_nvrtc-13.5.79-py3-none-win_amd64.whl"), 50215425, "2c0103d6359b7e4cc772545e61cc0e0c7eb2cc5c20065bd6439293f20eea969f",
         QStringLiteral("https://files.pythonhosted.org/packages/9c/ee/fe8d7ad2c5b1622f468679ac61f2d45e046c93e9c53db5a22e8049ce1a02/nvidia_cuda_nvrtc-13.5.79-py3-none-win_amd64.whl")},
        {QStringLiteral("nvidia_nvjitlink-13.5.79-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_nvjitlink-13.5.79-py3-none-win_amd64.whl"), 42267627, "999db16f69b485ca0ce1c81fbdd28a308137662d8f6585790ab75b49510c83b8",
         QStringLiteral("https://files.pythonhosted.org/packages/8c/e0/386cbba6ed9cf24475c44c4e85275c5e3c07fdc7a398c5dc6468cacadb39/nvidia_nvjitlink-13.5.79-py3-none-win_amd64.whl")},
        {QStringLiteral("nvidia_cublas-13.11.0.59-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_cublas-13.11.0.59-py3-none-win_amd64.whl"), 382714188, "d588500dea1bbb55139862456cfb9d869c984ffd408a28f04351a47f19eec3b0",
         QStringLiteral("https://files.pythonhosted.org/packages/a9/c8/1cffcc871945b15f841dc38b0667cc9c47581e355765f6a334e5718bdf5f/nvidia_cublas-13.11.0.59-py3-none-win_amd64.whl")},
        {QStringLiteral("nvidia_cufft-12.5.0.65-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_cufft-12.5.0.65-py3-none-win_amd64.whl"), 165610015, "4c14de5c90208d5d50c1e2edaa2be6777d9bc7938974a55add94606c0ce20ef7",
         QStringLiteral("https://files.pythonhosted.org/packages/29/cc/bcf51cdb1086e551c63af58ec0cd2d2bdf97c1e7319f7f751ef7cd028375/nvidia_cufft-12.5.0.65-py3-none-win_amd64.whl")},
        {QStringLiteral("nvidia_curand-10.4.5.76-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_curand-10.4.5.76-py3-none-win_amd64.whl"), 77153122, "8f74e097b9e3670f5caebf6fe244e89966bbbfb8c1b622da87f0be1b5e9adf1a",
         QStringLiteral("https://files.pythonhosted.org/packages/49/96/71bef818c70455998976d4d45e1d270e1d231e65fa849c681564600ec2fd/nvidia_curand-10.4.5.76-py3-none-win_amd64.whl")},
        {QStringLiteral("nvidia_cudnn_cu13-9.29.0.40-py3-none-win_amd64.whl"), {}, {}, QStringLiteral("nvidia_cudnn_cu13-9.29.0.40-py3-none-win_amd64.whl"), 408467699, "62d58751d449331dd064c94935a8c89b39c8812b27c10b793e1c457f7a87b0c5",
         QStringLiteral("https://files.pythonhosted.org/packages/72/1f/be49a32a69014d8fb1d11542928deb9bb23c187c8164a3b4d091d33986a4/nvidia_cudnn_cu13-9.29.0.40-py3-none-win_amd64.whl")},
    };
}

qint64 downloadSize() { return Download::totalSize(wheels()); }
QString dir() { return QDir(Paths::programDir()).filePath(QStringLiteral("cuda")); }
QString downloadDir() { return QDir(Paths::programDir()).filePath(QStringLiteral("cuda.download")); }

bool installed() {
    const QDir d(dir());
    if (!QFileInfo::exists(d.filePath(QStringLiteral("installed.json"))))
        return false;
    for (const Want &w : kWant)
        if (QFileInfo(d.filePath(baseName(w.entry))).size() != w.size)
            return false;
    return true;
}

QString install(const QString &from, const QString &to, const std::function<void(qint64, qint64)> &progress, const std::atomic_bool *stop) {
    qint64 total = 0;
    for (const Want &w : kWant)
        total += w.size;
    const QString tmp = to + QStringLiteral(".new");
    QDir(tmp).removeRecursively();
    if (!QDir().mkpath(tmp))
        return QStringLiteral("не получилось создать папку %1").arg(QDir::toNativeSeparators(tmp));
    qint64 done = 0;
    QStringList got;
    for (const Download::File &w : wheels()) {
        // какие DLL в этом архиве: по началу имени (onnxruntime/ или nvidia/) и списку
        QHash<QString, QString> targets;
        const bool ort = w.rel.startsWith(QLatin1String("onnxruntime"));
        const QString part = w.rel.section(QLatin1Char('-'), 0, 0); // nvidia_cublas
        for (const Want &x : kWant) {
            const QString entry = QString::fromLatin1(x.entry);
            const bool mine = ort ? entry.startsWith(QLatin1String("onnxruntime/")) : !entry.startsWith(QLatin1String("onnxruntime/")) && wheelOf(entry) == part;
            if (mine)
                targets.insert(entry, QDir(tmp).filePath(baseName(x.entry)));
        }
        const QString why = unzip(QDir(from).filePath(w.rel), targets, [&](qint64 n) {
            done += n;
            if (progress)
                progress(done, total);
        }, stop);
        if (why == kStopped) {
            QDir(tmp).removeRecursively();
            return why;
        }
        if (!why.isEmpty())
            return QStringLiteral("%1: %2").arg(w.rel, why);
        for (const QString &t : std::as_const(targets))
            got << QFileInfo(t).fileName();
    }
    for (const Want &w : kWant) {
        if (!got.contains(baseName(w.entry)))
            return QStringLiteral("в архивах нет %1").arg(baseName(w.entry));
        if (QFileInfo(QDir(tmp).filePath(baseName(w.entry))).size() != w.size)
            return QStringLiteral("не та версия %1").arg(baseName(w.entry));
    }
    QSaveFile mark(QDir(tmp).filePath(QStringLiteral("installed.json")));
    if (!mark.open(QIODevice::WriteOnly))
        return QStringLiteral("не получилось записать %1").arg(QDir::toNativeSeparators(mark.fileName()));
    mark.write(QJsonDocument(QJsonObject{{QStringLiteral("version"), QString::fromUtf8(kVersion)},
                                         {QStringLiteral("files"), QJsonArray::fromStringList(got)}})
                   .toJson());
    if (!mark.commit())
        return QStringLiteral("не получилось записать %1").arg(QDir::toNativeSeparators(mark.fileName()));
    QDir(to).removeRecursively();
    if (!QDir().rename(tmp, to))
        return QStringLiteral("не получилось переименовать %1 в %2").arg(QDir::toNativeSeparators(tmp), QDir::toNativeSeparators(to));
    return {};
}

Gpu detect() {
    Gpu g;
    QString smi = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
#ifdef Q_OS_WIN
    if (smi.isEmpty()) {
        const QString sys = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows")) + QStringLiteral("\\System32\\nvidia-smi.exe");
        if (QFileInfo::exists(sys))
            smi = sys;
    }
#endif
    if (smi.isEmpty())
        return g;
    QProcess p;
    p.start(smi, {QStringLiteral("--query-gpu=name,driver_version,memory.total"), QStringLiteral("--format=csv,noheader,nounits")});
    if (!p.waitForFinished(5000)) {
        p.kill();
        return g;
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
        return g;
    // «NVIDIA GeForce RTX 4060, 581.29, 8188» — в имени тоже может быть запятая, поэтому разбор с конца
    QString line = QString::fromLocal8Bit(p.readAllStandardOutput()).split(QLatin1Char('\n')).value(0).trimmed();
    int comma = line.lastIndexOf(QLatin1Char(','));
    if (comma <= 0)
        return g;
    g.vramMb = line.mid(comma + 1).trimmed().toInt();
    line = line.left(comma);
    comma = line.lastIndexOf(QLatin1Char(','));
    if (comma <= 0)
        return g;
    g.name = line.left(comma).trimmed();
    g.driver = line.mid(comma + 1).trimmed();
    g.driverOk = g.driver.section(QLatin1Char('.'), 0, 0).toInt() >= kMinDriver;
    return g;
}

} // namespace Cuda
