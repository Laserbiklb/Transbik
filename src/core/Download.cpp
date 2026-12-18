#include "Download.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStorageInfo>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent>

namespace Download {

namespace {
const QString kDetRepo = QStringLiteral("ogkalu/comic-text-and-bubble-detector");
const QString kDetRev = QStringLiteral("16e8a622f91fabc6b5b65c96d32d1183f8843546");
const QString kOcrRepo = QStringLiteral("PaddlePaddle/PP-OCRv6_medium_rec_onnx");
const QString kOcrRev = QStringLiteral("50c7eacafc52fa7bcf4194e8cd08e46f8558504b");

QString mb(qint64 bytes) { return QString::number(qRound64(bytes / 1e6)); }

QString hostName(const QString &url) { return QUrl(url).host(); }

// Ошибка связи по-русски: что случилось и с каким сайтом
QString netError(QNetworkReply *r, const QString &host) {
    switch (r->error()) {
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::UnknownNetworkError:
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
        return QStringLiteral("нет связи с интернетом или сайт %1 недоступен").arg(host);
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral("сайт %1 недоступен").arg(host);
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("сайт %1 оборвал соединение").arg(host);
    case QNetworkReply::OperationCanceledError: // так кончается ожидание без данных (transferTimeout)
    case QNetworkReply::TimeoutError:
        return QStringLiteral("сайт %1 не отвечает").arg(host);
    case QNetworkReply::SslHandshakeFailedError:
        return QStringLiteral("не получилось защищённое соединение с %1").arg(host);
    default:
        return QStringLiteral("ошибка связи с %1 (%2)").arg(host, r->errorString());
    }
}
} // namespace

QList<File> findModels() {
    return {
        {QStringLiteral("detector.onnx"), kDetRepo, kDetRev, QStringLiteral("detector.onnx"), 168481531,
         "065744e91c0594ad8663aa8b870ce3fb27222942eded5a3cc388ce23421bd195"},
        {QStringLiteral("ppocrv6/inference.onnx"), kOcrRepo, kOcrRev, QStringLiteral("inference.onnx"), 76554979,
         "9c09abf0957f7968c7586464b7397b84ad2387a0497a351af40e9acc71b673ba"},
        {QStringLiteral("ppocrv6/inference.yml"), kOcrRepo, kOcrRev, QStringLiteral("inference.yml"), 150580,
         "991b700facf5b50a7de193468207d5f4255b538dde0d312ae3b7c7a9b6873129"},
    };
}

QList<File> lamaModels() {
    return {{QStringLiteral("lama/lama_fp32.onnx"), QStringLiteral("Carve/LaMa-ONNX"), QStringLiteral("c3c0c9e468934d62e79c329e35d82dd09ff8c444"),
             QStringLiteral("lama_fp32.onnx"), 208044816, "1faef5301d78db7dda502fe59966957ec4b79dd64e16f03ed96913c7a4eb68d6"}};
}

QList<File> samModels() {
    const QString repo = QStringLiteral("onnx-community/sam2.1-hiera-tiny-ONNX"), rev = QStringLiteral("b9034919d2d898944252ac8984061e0efa48ed21");
    return {
        {QStringLiteral("sam2/onnx/vision_encoder.onnx"), repo, rev, QStringLiteral("onnx/vision_encoder.onnx"), 354238,
         "4f30aacd3aaefbca81a0b7fe4c1fc96345570ea0a6f80ced599493d1b3be2e8c"},
        {QStringLiteral("sam2/onnx/vision_encoder.onnx_data"), repo, rev, QStringLiteral("onnx/vision_encoder.onnx_data"), 134084864,
         "e83df9866a5afe68ea7f0f721f18f65137fc3acbf0da1c74e946d363e09c69cc"},
        {QStringLiteral("sam2/onnx/prompt_encoder_mask_decoder.onnx"), repo, rev, QStringLiteral("onnx/prompt_encoder_mask_decoder.onnx"), 213114,
         "874414704c5d686db7d206a35f6e15d26563d50c8c4468fccc6739bd7e491dcf"},
        {QStringLiteral("sam2/onnx/prompt_encoder_mask_decoder.onnx_data"), repo, rev, QStringLiteral("onnx/prompt_encoder_mask_decoder.onnx_data"), 20958208,
         "e9874d900dd4134ed60eab1e97910327c2419e0b2954485d8fd6e7f1a1470f47"},
    };
}

QList<File> readModels() {
    QList<File> out;
    for (const File &f : findModels())
        if (f.rel.startsWith(QLatin1String("ppocrv6/")))
            out << f;
    return out;
}

QList<File> missing(const QString &dir, const QList<File> &files) {
    QList<File> out;
    for (const File &f : files) {
        const QFileInfo fi(QDir(dir).filePath(f.rel));
        if (!fi.isFile() || fi.size() != f.size)
            out << f;
    }
    return out;
}

qint64 totalSize(const QList<File> &files) {
    qint64 n = 0;
    for (const File &f : files)
        n += f.size;
    return n;
}

QStringList defaultHosts() { return {QStringLiteral("https://huggingface.co"), QStringLiteral("https://hf-mirror.com")}; }

Job::Job(const QString &dir, const QList<File> &files, const QStringList &hosts, QObject *parent)
    : QObject(parent), m_dir(dir), m_files(files), m_hosts(hosts) {}

Job::~Job() {
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
    }
}

void Job::start() {
    if (m_running)
        return;
    m_files = missing(m_dir, m_files);
    m_total = totalSize(m_files);
    // уже скачанные куски (.part) считаются сделанными: полоса продолжается с того же места
    qint64 have = 0;
    for (const File &f : std::as_const(m_files))
        have += qMin(f.size, QFileInfo(QDir(m_dir).filePath(f.rel) + QStringLiteral(".part")).size());
    m_done = have;
    m_doneBefore = 0;
    m_index = -1;
    m_running = true;
    m_stopping = false;
    QDir().mkpath(m_dir);
    const QStorageInfo disk(m_dir);
    const qint64 need = m_total - have;
    if (disk.isValid() && disk.bytesAvailable() >= 0 && disk.bytesAvailable() < need + 20 * 1000 * 1000) {
        QTimer::singleShot(0, this, [this, need, disk] {
            fail(QStringLiteral("не хватает места на диске: нужно ещё %1 МБ, свободно %2 МБ").arg(mb(need), mb(disk.bytesAvailable())));
        });
        return;
    }
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QTimer::singleShot(0, this, &Job::nextFile);
}

void Job::stop() {
    if (!m_running)
        return;
    m_stopping = true;
    if (m_reply)
        m_reply->abort(); // finished придёт из onFinished
}

void Job::nextFile() {
    if (m_stopping) {
        m_running = false;
        emit finished(false, true, {});
        return;
    }
    if (++m_index >= m_files.size()) {
        m_running = false;
        m_done = m_total;
        emit progress(m_done, m_total);
        emit finished(true, false, {});
        return;
    }
    m_host = 0;
    m_firstError.clear();
    m_retriedHash = false;
    const QString target = QDir(m_dir).filePath(m_files[m_index].rel);
    QDir().mkpath(QFileInfo(target).absolutePath());
    request();
}

void Job::request() {
    const File &f = m_files[m_index];
    const QString target = QDir(m_dir).filePath(f.rel);
    m_part.setFileName(target + QStringLiteral(".part"));
    if (!m_part.open(QIODevice::ReadWrite | QIODevice::Append)) {
        fail(QStringLiteral("не получилось записать файл «%1»: %2").arg(QDir::toNativeSeparators(m_part.fileName()), m_part.errorString()));
        return;
    }
    const qint64 have = m_part.size();
    m_done = m_doneBefore + have;
    emit progress(m_done, m_total);
    if (have >= f.size) { // уже целиком (или больше — проверка скажет)
        m_part.close();
        verify();
        return;
    }
    QNetworkRequest rq(QUrl(!f.url.isEmpty() ? f.url
                                             : m_hosts.value(m_host) + QLatin1Char('/') + f.repo + QStringLiteral("/resolve/") + f.rev + QLatin1Char('/') + f.name));
    rq.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    rq.setTransferTimeout(60000); // минута без данных — сайт не отвечает
    rq.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Transbik/2"));
    if (have > 0)
        rq.setRawHeader("Range", "bytes=" + QByteArray::number(have) + '-');
    m_firstChunk = true;
    m_reply = m_net->get(rq);
    connect(m_reply, &QNetworkReply::readyRead, this, &Job::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &Job::onFinished);
}

void Job::onReadyRead() {
    if (!m_reply)
        return;
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status < 200 || status >= 300) {
        m_reply->readAll(); // тело ошибки не пишется в файл
        return;
    }
    if (m_firstChunk) {
        m_firstChunk = false;
        if (status == 200 && m_part.size() > 0) // сайт не умеет продолжать — качаем файл заново
            m_part.resize(0);
    }
    const QByteArray chunk = m_reply->readAll();
    if (m_part.write(chunk) != chunk.size()) {
        const QString err = QStringLiteral("не получилось записать файл «%1»: %2").arg(QDir::toNativeSeparators(m_part.fileName()), m_part.errorString());
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        fail(err);
        return;
    }
    m_done = m_doneBefore + m_part.size();
    emit progress(m_done, m_total);
}

void Job::onFinished() {
    QNetworkReply *r = m_reply;
    if (!r)
        return;
    m_reply = nullptr;
    r->deleteLater();
    if (r->bytesAvailable() > 0) { // остаток данных до конца ответа
        m_reply = r;
        onReadyRead();
        if (!m_running) // запись не удалась — ошибка уже сказана
            return;
        m_reply = nullptr;
    }
    m_part.close();
    if (m_stopping) {
        m_running = false;
        emit finished(false, true, {});
        return;
    }
    const File &f = m_files[m_index];
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString host = hostName(f.url.isEmpty() ? m_hosts.value(m_host) : f.url); // сайт, с которого начали (после пересылки адрес другой)
    if (status == 416 && QFileInfo(m_part.fileName()).size() > 0) { // уже целиком
        verify();
        return;
    }
    if (status == 401 || status == 403 || status == 404) { // файла нет — зеркало не поможет
        fail(QStringLiteral("файл «%1» не найден на сайте %2 (код %3)").arg(f.rel, host).arg(status));
        return;
    }
    QString err;
    if (r->error() != QNetworkReply::NoError)
        err = netError(r, host);
    else if (status < 200 || status >= 300)
        err = QStringLiteral("сайт %1 ответил ошибкой (код %2)").arg(host).arg(status);
    else if (QFileInfo(m_part.fileName()).size() < f.size)
        err = QStringLiteral("связь оборвалась на %1 из %2 МБ").arg(mb(m_doneBefore + QFileInfo(m_part.fileName()).size()), mb(m_total));
    if (err.isEmpty()) {
        verify();
        return;
    }
    qWarning().noquote() << "Скачивание" << f.rel << ":" << err;
    if (m_firstError.isEmpty())
        m_firstError = err;
    if (f.url.isEmpty() && ++m_host < m_hosts.size()) { // связь оборвалась или сайт недоступен — зеркало, с того же места
        request();
        return;
    }
    fail(m_firstError);
}

void Job::verify() {
    const File f = m_files[m_index];
    const QString part = QDir(m_dir).filePath(f.rel) + QStringLiteral(".part");
    auto *w = new QFutureWatcher<QByteArray>(this);
    connect(w, &QFutureWatcher<QByteArray>::finished, this, [this, w, f, part] {
        const QByteArray hash = w->result();
        w->deleteLater();
        const qint64 size = QFileInfo(part).size();
        if (size == f.size && hash == f.sha256) {
            const QString target = QDir(m_dir).filePath(f.rel);
            QFile::remove(target);
            if (!QFile::rename(part, target)) {
                fail(QStringLiteral("не получилось переименовать «%1»").arg(QDir::toNativeSeparators(part)));
                return;
            }
            m_doneBefore += f.size;
            nextFile();
            return;
        }
        // испорченный кусок (обрыв посреди, чужой файл на зеркале) — один раз скачать файл заново целиком
        qWarning().noquote() << "Скачивание" << f.rel << ": не совпала контрольная сумма, размер" << size;
        QFile::remove(part);
        if (m_stopping) {
            m_running = false;
            emit finished(false, true, {});
            return;
        }
        if (!m_retriedHash) {
            m_retriedHash = true;
            m_host = 0;
            request();
            return;
        }
        fail(QStringLiteral("файл «%1» скачался с ошибкой (не совпала контрольная сумма)").arg(f.rel));
    });
    w->setFuture(QtConcurrent::run([part, f]() -> QByteArray {
        QFile file(part);
        if (file.size() != f.size || !file.open(QIODevice::ReadOnly))
            return {};
        QCryptographicHash h(QCryptographicHash::Sha256);
        if (!h.addData(&file))
            return {};
        return h.result().toHex();
    }));
}

void Job::fail(const QString &error) {
    m_part.close();
    m_running = false;
    emit finished(false, false, error);
}

} // namespace Download
