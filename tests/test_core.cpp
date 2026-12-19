#include <QRect>
#include <QCryptographicHash>
#include "core/ChapterFolder.h"
#include "core/FolderScan.h"
#include "core/NaturalSort.h"
#include "core/Fingerprint.h"
#include "core/Paths.h"
#include "core/Project.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include "core/ViewMath.h"
#include "core/RecentStore.h"
#include "core/Settings.h"
#include "core/Download.h"
#include "core/Cuda.h"
#include <QTcpServer>
#include <QTcpSocket>
#include "core/Thumbs.h"
#include "core/Translation.h"
#include "core/Spell.h"
#include "core/ModelApi.h"
#include "core/Comfy.h"
#include "core/Zip.h"
#include "core/ComfySetup.h"
#include "core/ComfyServer.h"
#include <QtConcurrent>
#include <QUrlQuery>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImage>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QProcess>
#include <QtTest>


// Поддельный ComfyUI: принимает задание (/prompt), «считает» несколько опросов /history, кладёт итог туда, куда
// велит узел «Сохранить в папку» (копия первой картинки из папки задания), отвечает на /interrupt.
// mode: ok — всё хорошо; reject — задание не принято (400 и ошибки узлов); fail — ошибка при счёте; nosave — не сохранил
class FakeComfy : public QObject {
public:
    QTcpServer server;
    QString mode = QStringLiteral("ok");
    int polls = 2;                     // столько опросов /history задание «идёт»
    QJsonObject prompt;                // что прислали последним
    int interrupts = 0, seen = 0;
    FakeComfy() {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::readyRead, s, [this, s, buf] {
                    *buf += s->readAll();
                    const int end = int(buf->indexOf("\r\n\r\n"));
                    if (end < 0)
                        return;
                    int len = 0;
                    for (const QByteArray &l : buf->left(end).split('\n'))
                        if (l.toLower().startsWith("content-length:"))
                            len = l.mid(15).trimmed().toInt();
                    if (buf->size() < end + 4 + len)
                        return;
                    const QByteArray first = buf->left(buf->indexOf('\r'));
                    answer(s, QString::fromLatin1(first.split(' ').value(1)), buf->mid(end + 4, len));
                    buf->clear();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }
    void reply(QTcpSocket *s, int code, const QByteArray &body) {
        s->write("HTTP/1.1 " + QByteArray::number(code) + (code == 200 ? " OK" : " Bad Request") + "\r\nContent-Type: application/json\r\nContent-Length: "
                 + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        s->disconnectFromHost();
    }
    void answer(QTcpSocket *s, const QString &path, const QByteArray &body) {
        if (path == QLatin1String("/system_stats"))
            return reply(s, 200, "{}");
        if (path == QLatin1String("/interrupt")) {
            ++interrupts;
            return reply(s, 200, "{}");
        }
        if (path == QLatin1String("/prompt")) {
            prompt = QJsonDocument::fromJson(body).object()["prompt"].toObject();
            seen = 0;
            if (mode == QLatin1String("reject"))
                return reply(s, 400, R"({"error":{"message":"Prompt outputs failed validation"},"node_errors":{"451":{"class_type":"UNETLoader","errors":[{"message":"Value not in list","details":"unet_name"}]}}})");
            return reply(s, 200, R"({"prompt_id":"p1","number":0})");
        }
        if (path == QLatin1String("/history/p1")) {
            if (++seen <= polls)
                return reply(s, 200, "{}");
            if (mode == QLatin1String("fail"))
                return reply(s, 200, R"({"p1":{"status":{"status_str":"error","completed":false,"messages":[["execution_error",{"node_type":"KSampler","exception_message":"нехватка памяти"}]]}}})");
            if (mode != QLatin1String("nosave")) {
                QString folder, sub;
                for (const QJsonValue &n : prompt) {
                    const QJsonObject o = n.toObject();
                    if (o["class_type"].toString() == QLatin1String("SaveImageToFolder")) {
                        folder = o["inputs"].toObject()["folder"].toString();
                        sub = o["inputs"].toObject()["subfolder"].toString();
                    }
                }
                const QStringList imgs = QDir(folder).entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name);
                QDir().mkpath(folder + "/" + sub);
                QImage(folder + "/" + imgs.value(0)).save(folder + "/" + sub + "/" + QFileInfo(imgs.value(0)).completeBaseName() + ".png");
            }
            return reply(s, 200, R"({"p1":{"status":{"status_str":"success","completed":true},"outputs":{}}})");
        }
        reply(s, 404, "{}");
    }
};

// Маленький HTTP-сервер для проверки скачивания: отдаёт файлы по пути, умеет Range и разные поломки
class TinyHttp : public QObject {
public:
    enum Mode { Normal, NoRange, Corrupt, DropHalf, NotFound, Slow };
    QHash<QString, QByteArray> files;  // путь «/repo/resolve/rev/name» → содержимое
    Mode mode = Normal;
    QStringList ranges;                // какие Range просили (пусто — без Range)
    int requests = 0;
    QTcpServer server;
    TinyHttp() {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::readyRead, s, [this, s, buf] {
                    *buf += s->readAll();
                    if (!buf->contains("\r\n\r\n"))
                        return;
                    answer(s, *buf);
                    buf->clear();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }
    void answer(QTcpSocket *s, const QByteArray &rq) {
        ++requests;
        const QList<QByteArray> lines = rq.split('\n');
        const QString path = QString::fromLatin1(lines.value(0).split(' ').value(1));
        qint64 from = 0;
        bool hasRange = false;
        for (const QByteArray &l : lines)
            if (l.toLower().startsWith("range: bytes=")) {
                hasRange = true;
                from = l.trimmed().mid(13).split('-').value(0).toLongLong();
            }
        ranges << (hasRange ? QString::number(from) : QString());
        if (mode == NotFound || !files.contains(path)) {
            s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            s->disconnectFromHost();
            return;
        }
        QByteArray body = files[path];
        if (mode == Corrupt)
            body[body.size() / 2] = char(body[body.size() / 2] ^ 0x5a);
        if (mode == NoRange || !hasRange)
            from = 0;
        QByteArray head = (from > 0 ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n");
        const QByteArray part = body.mid(from);
        head += "Content-Length: " + QByteArray::number(part.size()) + "\r\nConnection: close\r\n\r\n";
        s->write(head);
        if (mode == DropHalf) { // половина и обрыв
            s->write(part.left(part.size() / 2));
            s->flush();
            s->abort();
            return;
        }
        if (mode == Slow) { // понемногу: успеваем нажать «Стоп»
            auto pos = std::make_shared<qint64>(0);
            auto *t = new QTimer(s);
            connect(t, &QTimer::timeout, s, [s, t, part, pos] {
                if (*pos >= part.size()) { t->stop(); s->disconnectFromHost(); return; }
                s->write(part.mid(*pos, 4096));
                *pos += 4096;
            });
            t->start(20);
            return;
        }
        s->write(part);
        s->disconnectFromHost();
    }
};

// Пробный «LanguageTool»: принимает POST, отдаёт заданный ответ или код ошибки, запоминает присланные тексты
class FakeLanguageTool : public QObject {
public:
    QTcpServer server;
    QStringList texts;                 // поле text каждого запроса
    int status = 200;
    std::function<QByteArray(const QString &)> reply;   // текст → JSON
    FakeLanguageTool() {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::readyRead, s, [this, s, buf] {
                    *buf += s->readAll();
                    const int end = int(buf->indexOf("\r\n\r\n"));
                    if (end < 0)
                        return;
                    qsizetype len = 0;
                    for (const QByteArray &l : buf->left(end).split('\n'))
                        if (l.toLower().startsWith("content-length:"))
                            len = l.mid(15).trimmed().toLongLong();
                    if (buf->size() < end + 4 + len)
                        return;
                    const QByteArray body = buf->mid(end + 4, len);
                    buf->clear();
                    const QString text = QUrlQuery(QString::fromUtf8(body)).queryItemValue(QStringLiteral("text"), QUrl::FullyDecoded);
                    texts << text;
                    const QByteArray out = status == 200 ? reply(text) : QByteArray("fail");
                    s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nContent-Length: "
                             + QByteArray::number(out.size()) + "\r\nConnection: close\r\n\r\n" + out);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1/v2/check").arg(server.serverPort()); }
};

// Пробная «модель» с OpenAI-совместимым доступом: /models, /api/v0/models (как у LM Studio), /chat/completions
class FakeModel : public QObject {
public:
    QTcpServer server;
    QList<QJsonObject> asked;          // тела запросов /chat/completions
    QStringList auth;                  // заголовок Authorization каждого запроса
    int status = 200;
    bool garbage = false;              // отвечать не JSON
    bool slow = false;                 // не отвечать (для «Стопа»)
    bool whole = false;                // отвечать целиком, без stream (сервис, который его не понимает)
    QString thinking;                  // рассуждения перед ответом (LM Studio: delta.reasoning_content)
    std::function<QString(const QString &user)> reply;
    FakeModel() {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *s = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::readyRead, s, [this, s, buf] {
                    *buf += s->readAll();
                    const int end = int(buf->indexOf("\r\n\r\n"));
                    if (end < 0)
                        return;
                    qsizetype len = 0;
                    QString a;
                    const QList<QByteArray> head = buf->left(end).split('\n');
                    for (const QByteArray &l : head) {
                        if (l.toLower().startsWith("content-length:"))
                            len = l.mid(15).trimmed().toLongLong();
                        if (l.toLower().startsWith("authorization:"))
                            a = QString::fromUtf8(l.mid(14).trimmed());
                    }
                    if (buf->size() < end + 4 + len)
                        return;
                    const QString path = QString::fromLatin1(head.value(0).split(' ').value(1));
                    const QByteArray body = buf->mid(end + 4, len);
                    buf->clear();
                    auth << a;
                    if (slow)
                        return;
                    QByteArray out;
                    int code = status;
                    if (path.endsWith("/v1/models"))
                        out = R"({"object":"list","data":[{"id":"qwen3-14b"},{"id":"gemma-3-12b"}]})";
                    else if (path.endsWith("/api/v0/models"))
                        out = R"({"data":[{"id":"qwen3-14b","type":"llm","state":"loaded"},{"id":"gemma-3-12b","type":"llm","state":"not-loaded"},{"id":"nomic","type":"embeddings","state":"loaded"}]})";
                    else if (path.endsWith("/v1/chat/completions")) {
                        const QJsonObject j = QJsonDocument::fromJson(body).object();
                        asked << j;
                        const QString user = j.value("messages").toArray().at(1).toObject().value("content").toString();
                        const QString text = reply(user);
                        if (j.value("stream").toBool() && !whole && code == 200 && !garbage) {
                            // по частям, как LM Studio: рассуждения, потом ответ — кусками по 40 знаков
                            QByteArray sse;
                            auto piece = [&sse](const char *key, const QString &s) {
                                for (qsizetype i = 0; i < s.size(); i += 40)
                                    sse += "data: " + QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"delta", QJsonObject{{key, s.mid(i, 40)}}}}}}})
                                                          .toJson(QJsonDocument::Compact) + "\n\n";
                            };
                            piece("reasoning_content", thinking);
                            piece("content", text);
                            sse += "data: [DONE]\n\n";
                            s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " + QByteArray::number(sse.size())
                                     + "\r\nConnection: close\r\n\r\n" + sse);
                            s->disconnectFromHost();
                            return;
                        }
                        out = QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", QJsonObject{{"content", text}}}}}}}).toJson();
                    } else
                        code = 404;
                    if (garbage)
                        out = "<html>not a model</html>";
                    if (code != 200)
                        out = R"({"error":{"message":"bad key"}})";
                    s->write("HTTP/1.1 " + QByteArray::number(code) + " X\r\nContent-Type: application/json\r\nContent-Length: "
                             + QByteArray::number(out.size()) + "\r\nConnection: close\r\n\r\n" + out);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    QString url() const { return QStringLiteral("127.0.0.1:%1").arg(server.serverPort()); }
};

class TestCore : public QObject {
    Q_OBJECT
    static void touchFile(const QString &path) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    }
    static QDateTime at(int y, int mo, int d, int h, int mi) { return QDateTime(QDate(y, mo, d), QTime(h, mi)); }

private:
    // ---- Скачивание моделей ----
    static Download::File dlFile(const QString &rel, const QByteArray &data) {
        return {rel, QStringLiteral("o/r"), QStringLiteral("abc"), QFileInfo(rel).fileName(), data.size(),
                QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()};
    }
    static QByteArray dlData(int n, int seed) {
        QByteArray b(n, Qt::Uninitialized);
        quint32 x = 2463534242u + seed;
        for (int i = 0; i < n; ++i) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; b[i] = char(x); }
        return b;
    }
    struct DlResult { bool ok = false, stopped = false; QString error; };
    static DlResult dlRun(Download::Job &job, int stopAfterBytes = -1, int waitMs = 20000) {
        DlResult r;
        bool done = false;
        QObject::connect(&job, &Download::Job::finished, [&](bool ok, bool stopped, const QString &e) { r = {ok, stopped, e}; done = true; });
        if (stopAfterBytes >= 0)
            QObject::connect(&job, &Download::Job::progress, [&](qint64 d, qint64) { if (d >= stopAfterBytes) job.stop(); });
        job.start();
        QElapsedTimer t;
        t.start();
        while (!done && t.elapsed() < waitMs) // ждать конца, не дольше waitMs
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        if (!done)
            r.error = QStringLiteral("не закончилось за %1 с").arg(waitMs / 1000);
        return r;
    }


private slots:
    // Связь с ComfyUI — как в старом Transbik (эталон tools/old_comfy_gen.py): граф «Чистка папки Qwen», свой workflow,
    // ошибки ComfyUI, шаг Qwen из журнала
    void comfyLikeOld() {
        QFile f(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/comfy.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject g = QJsonDocument::fromJson(f.readAll()).object();
        const QJsonObject d = g["defaults"].toObject();
        Comfy::Settings s;
        QCOMPARE(s.prompt, d["prompt"].toString());
        QCOMPARE(s.negative, d["negative"].toString());
        QCOMPARE(s.unet, d["unet"].toString());
        QCOMPARE(s.resolution, d["resolution"].toInt());
        QCOMPARE(QJsonDocument(Comfy::buildPrompt(QStringLiteral("C:/work/job1"), QStringLiteral("clean"), s, 123456789012LL)).toJson(QJsonDocument::Compact),
                 QJsonDocument(g["prompt"].toObject()).toJson(QJsonDocument::Compact));
        Comfy::Settings gg;
        gg.unet = QStringLiteral("qwen_image_2.1_Q4_K_M.gguf");
        gg.steps = 14;
        gg.resolution = 1280;
        QCOMPARE(QJsonDocument(Comfy::buildPrompt(QStringLiteral("D:/x"), QStringLiteral("clean"), gg, 7)).toJson(QJsonDocument::Compact),
                 QJsonDocument(g["prompt_gguf"].toObject()).toJson(QJsonDocument::Compact));
        QString err;
        const QJsonObject ex = g["exported"].toObject();
        QCOMPARE(QJsonDocument(Comfy::patchExported(ex, QStringLiteral("E:/w"), QStringLiteral("clean"), 42, 1536, &err)).toJson(QJsonDocument::Compact),
                 QJsonDocument(g["patched"].toObject()).toJson(QJsonDocument::Compact));
        QCOMPARE(QJsonDocument(Comfy::patchExported(ex, QStringLiteral("E:/w"), QStringLiteral("clean"), 42, 0, &err)).toJson(QJsonDocument::Compact),
                 QJsonDocument(g["patched_nores"].toObject()).toJson(QJsonDocument::Compact));
        QVERIFY(Comfy::patchExported(QJsonObject{{"1", QJsonObject{{"class_type", "KSampler"}, {"inputs", QJsonObject{}}}}}, "a", "b", 1, 0, &err).isEmpty());
        QCOMPARE(err, g["patch_error"].toString());
        for (const QJsonValue &v : g["errors"].toArray())
            QCOMPARE(Comfy::formatError(v[0].toString().toUtf8()), v[1].toString());
        for (const QJsonValue &v : g["steps"].toArray()) {
            const Comfy::Step st = Comfy::parseStep(v[0].toString());
            const QJsonObject w = v[1].toObject();
            QCOMPARE(st.ok(), !w.isEmpty());
            if (st.ok()) {
                QCOMPARE(st.step, w["step"].toInt());
                QCOMPARE(st.total, w["total"].toInt());
                QCOMPARE(st.eta, w["eta"].isNull() ? -1 : w["eta"].toInt());
            }
        }
    }
    // Установка ComfyUI и моделей Qwen: совет по памяти, сборка под драйвер, модели, распаковка 7-Zip, модели у другого
    // ComfyUI (жёсткой ссылкой), удаление
    void comfySetup() {
        // совет: < 12 ГБ — «Лёгкий», от 23 ГБ и памяти от 31 ГБ — «Максимум», иначе «Стандарт»
        QCOMPARE(ComfySetup::recommend(8192, 32), QStringLiteral("light"));
        QCOMPARE(ComfySetup::recommend(16384, 32), QStringLiteral("std"));
        QCOMPARE(ComfySetup::recommend(24576, 64), QStringLiteral("max"));
        QCOMPARE(ComfySetup::recommend(24576, 16), QStringLiteral("std"));
        QCOMPARE(ComfySetup::recommend(0, 0), QStringLiteral("std"));
        // сборка под драйвер: 580+ и не старая видеокарта — CUDA 13, иначе CUDA 12.6
        Cuda::Gpu g{QStringLiteral("NVIDIA GeForce RTX 4080"), QStringLiteral("581.29"), true, 16384};
        QVERIFY(ComfySetup::portable(g).file.url.endsWith(QLatin1String("/v0.49.0/ComfyUI_windows_portable_nvidia.7z")));
        g.driver = QStringLiteral("566.36");
        QVERIFY(ComfySetup::portable(g).file.url.endsWith(QLatin1String("_cu126.7z")));
        g = Cuda::Gpu{QStringLiteral("NVIDIA GeForce GTX 1080 Ti"), QStringLiteral("581.29"), true, 11264};
        QVERIFY(ComfySetup::portable(g).file.url.endsWith(QLatin1String("_cu126.7z")));
        // три модели: вес как в макете (~11, ~17, ~32 ГБ), имена для графа, выбранная — по именам
        const QList<ComfySetup::Tier> ts = ComfySetup::tiers();
        QCOMPARE(ts.size(), 3);
        QCOMPARE(qRound64(ts[0].bytes() / 1e9), 11);
        QCOMPARE(qRound64(ts[1].bytes() / 1e9), 17);
        QCOMPARE(qRound64(ts[2].bytes() / 1e9), 32);
        const Comfy::Settings def;
        QCOMPARE(ComfySetup::tierOf(def.unet, def.clip, def.vae), QStringLiteral("std"));    // граф по умолчанию — «Стандарт»
        QCOMPARE(ComfySetup::tierOf(ts[0].unet, ts[0].clip, ts[0].vae), QStringLiteral("light"));
        QVERIFY(ComfySetup::tierOf(QStringLiteral("своя.safetensors"), def.clip, def.vae).isEmpty());

        QTemporaryDir home;
        Paths::init(home.path());
        QVERIFY(!ComfySetup::installed() && ComfySetup::version().isEmpty());
        QVERIFY(!ComfySetup::modelsReady(def.unet, def.clip, def.vae));
        // модели у другого ComfyUI: Desktop держит их в unet и clip; берём только те, что по размеру совпадают с закреплёнными
        QTemporaryDir other;
        const QString om = other.filePath(QStringLiteral("models"));
        auto sparse = [](const QString &path, qint64 size) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.resize(size);
        };
        const ComfySetup::Tier &st = ts[1];
        QVERIFY(sparse(om + "/unet/" + st.unet, st.files[0].size));
        QVERIFY(sparse(om + "/clip/" + st.clip, st.files[1].size));
        QVERIFY(sparse(om + "/vae/" + st.vae, st.files[2].size - 1));          // не та — не берём
        QCOMPARE(ComfySetup::findLegacy({om}, QStringLiteral("diffusion_models"), st.unet), om + "/unet/" + st.unet);
        QString err;
        qint64 lastDone = -1;
        const int n = ComfySetup::adopt(st.files, {om}, [&](qint64 d, qint64, QString) { lastDone = d; }, {}, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(n, 2);
        QCOMPARE(lastDone, st.files[0].size + st.files[1].size);
        const QString mine = QDir(Paths::modelsDir()).filePath(st.files[0].rel);
        QVERIFY(QFileInfo(mine).isFile() && QFileInfo(mine).size() == st.files[0].size);
        // жёсткая ссылка: тот же файл, места не занимает (тот же номер файла на диске)
        QCOMPARE(QFileInfo(mine).fileTime(QFileDevice::FileModificationTime), QFileInfo(om + "/unet/" + st.unet).fileTime(QFileDevice::FileModificationTime));
        QVERIFY(!ComfySetup::modelsReady(st.unet, st.clip, st.vae));            // VAE не взят
        QVERIFY(sparse(QDir(Paths::modelsDir()).filePath(st.files[2].rel), st.files[2].size));
        QVERIFY(ComfySetup::modelsReady(st.unet, st.clip, st.vae));
        // удалить «Стандарт», когда выбран «Лёгкий» (VAE у них общий — остаётся)
        const qint64 freed = ComfySetup::removeTier(st, {ts[0].unet, ts[0].clip, ts[0].vae});
        QCOMPARE(freed, st.files[0].size + st.files[1].size);
        QVERIFY(!QFileInfo::exists(mine) && QFileInfo::exists(QDir(Paths::modelsDir()).filePath(st.files[2].rel)));
        QVERIFY(QFileInfo::exists(om + "/unet/" + st.unet));                    // у другого ComfyUI файл остался
        // папка, которую указали сами: ComfyUI (models внутри), portable (ComfyUI\models), Desktop (ComfyUI-Shared), сама models
        QTemporaryDir pick;
        const QString pk = pick.path();
        QVERIFY(ComfySetup::modelsDirsOf(pk).isEmpty());                         // пустая — моделей нет
        QVERIFY(QDir().mkpath(pk + "/port/ComfyUI/models/vae") && QDir().mkpath(pk + "/plain/models") && QDir().mkpath(pk + "/m/text_encoders"));
        QVERIFY(sparse(pk + "/desk/Installs/a/ComfyUI/main.py", 1) && QDir().mkpath(pk + "/desk/ComfyUI-Shared/models"));
        QCOMPARE(ComfySetup::modelsDirsOf(pk + "/port"), QStringList{QDir::cleanPath(pk + "/port/ComfyUI/models")});
        QCOMPARE(ComfySetup::modelsDirsOf(pk + "/plain"), QStringList{QDir::cleanPath(pk + "/plain/models")});
        QCOMPARE(ComfySetup::modelsDirsOf(pk + "/m"), QStringList{QDir::cleanPath(pk + "/m")});
        QCOMPARE(ComfySetup::modelsDirsOf(pk + "/desk/Installs/a/ComfyUI"), QStringList{QDir::cleanPath(pk + "/desk/ComfyUI-Shared/models")});
        QVERIFY(ComfySetup::legacyModelDirs({pk + "/plain"}).startsWith(QDir::cleanPath(pk + "/plain/models")));
        // свой файл модели: жёсткая ссылка; тот же файл уже там — не трогать; файла нет — ошибка
        QVERIFY(sparse(pk + "/own.gguf", 123456));
        const QString ownDst = QDir(Paths::modelsDir()).filePath(QStringLiteral("qwen/diffusion_models/own.gguf"));
        QCOMPARE(ComfySetup::linkOrCopy({{pk + "/own.gguf", ownDst, 123456}}, {}, {}, &err), 1);
        QVERIFY(QFileInfo(ownDst).size() == 123456 && QFileInfo::exists(pk + "/own.gguf"));
        QFile::remove(ownDst);
        QCOMPARE(ComfySetup::linkOrCopy({{pk + "/none.gguf", ownDst, 5}}, {}, {}, &err), 0);
        QVERIFY(!err.isEmpty());
        err.clear();
        // свой workflow: годный (Export API с «Страницы из папки» и «Сохранить в папку»), обычный, чужой, битый
        QJsonObject api;
        QCOMPARE(Comfy::checkExported(R"({"1":{"class_type":"LoadImageFromFolderByIndex","inputs":{}},"9":{"class_type":"SaveImageToFolder","inputs":{}}})", &api), QString());
        QCOMPARE(api.size(), 2);
        QVERIFY(Comfy::checkExported(R"({"nodes":[],"links":[]})", nullptr).contains(QStringLiteral("Export (API)")));
        QVERIFY(Comfy::checkExported(R"({"3":{"class_type":"KSampler","inputs":{}}})", nullptr).contains(QStringLiteral("нет узлов")));
        QVERIFY(Comfy::checkExported("{\"1\":", nullptr).contains(QStringLiteral("не читается")));

        // распаковка 7-Zip'ом: ComfyUI_windows_portable → comfy; нужные файлы на месте
        const QString seven = QStandardPaths::findExecutable(QStringLiteral("7z"));
        if (seven.isEmpty())
            QSKIP("нет 7-Zip (7z) — распаковка не проверена");
        QTemporaryDir src;
        const QString port = src.filePath(QStringLiteral("ComfyUI_windows_portable"));
        QVERIFY(sparse(port + "/ComfyUI/main.py", 10) && sparse(port + "/python_embeded/python.exe", 10));
        QFile ver(port + "/ComfyUI/comfyui_version.py");
        QVERIFY(ver.open(QIODevice::WriteOnly));
        ver.write("# пример\n__version__ = \"0.49.0\"\n");
        ver.close();
        const QString arc = src.filePath(QStringLiteral("a.7z"));
        QProcess z;
        z.setWorkingDirectory(src.path());
        z.start(seven, {QStringLiteral("a"), arc, QStringLiteral("ComfyUI_windows_portable")});
        QVERIFY(z.waitForFinished(60000) && z.exitCode() == 0);
        QList<int> pct;
        QCOMPARE(ComfySetup::extract(seven, arc, [&](int p) { pct << p; }, {}), QString());
        QVERIFY(ComfySetup::installed());
        QCOMPARE(ComfySetup::version(), QStringLiteral("0.49.0"));
        QVERIFY(!pct.isEmpty() && pct.last() == 100);
        QVERIFY(!QFileInfo::exists(QDir(home.path()).filePath(QStringLiteral("comfy.part"))));
        // битый архив — понятная ошибка, архив удаляется
        QFile bad(src.filePath(QStringLiteral("b.7z")));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("not 7z");
        bad.close();
        QVERIFY(ComfySetup::extract(seven, bad.fileName(), {}, {}).startsWith(QStringLiteral("Архив ComfyUI не распаковался")));
        QVERIFY(!bad.exists());
        QVERIFY(ComfySetup::installed());                                     // прежняя установка цела
        QVERIFY(ComfySetup::removeComfy() && !ComfySetup::installed());
    }
    // Zip главы: файлы как есть, русские имена, проверка сторонней читалкой (Python zipfile — CRC каждого файла),
    // «Стоп» не оставляет файл; больше 65 535 файлов — ZIP64
    void zipWrite() {
        QTemporaryDir dir;
        QList<Zip::Entry> entries;
        QByteArray big(3 << 20, 0);
        for (int i = 0; i < big.size(); ++i)
            big[i] = char((i * 7919) >> 3);
        const QList<QPair<QString, QByteArray>> files{{"1.png", big}, {"2.jpg", "jpg"}, {"Обложка · 3.webp", QByteArray(10, 'x')}, {"пусто.psd", {}}};
        for (const auto &f : files) {
            QFile o(dir.filePath(f.first));
            QVERIFY(o.open(QIODevice::WriteOnly));
            o.write(f.second);
            o.close();
            entries << Zip::Entry{o.fileName(), f.first};
        }
        const QString zip = dir.filePath("Глава 12 · Дождь.zip");
        qint64 last = -1, all = 0;
        QCOMPARE(Zip::write(zip, entries, [&](qint64 d, qint64 t) { last = d; all = t; }), QString());
        QCOMPARE(last, all);
        QCOMPARE(all, qint64(big.size() + 3 + 10));
#ifdef Q_OS_WIN
        const QString py = QStandardPaths::findExecutable(QStringLiteral("python"));      // python3.exe в Windows — заглушка Microsoft Store
#else
        const QString py = QStandardPaths::findExecutable(QStringLiteral("python3"));
#endif
        if (py.isEmpty())
            QSKIP("нет python3 — архив не проверен сторонней читалкой");
        auto check = [&](const QString &path, const QString &expect) {
            QProcess p;
            p.start(py, {QStringLiteral("-X"), QStringLiteral("utf8"), QStringLiteral("-c"), QStringLiteral("import sys,zipfile\nz=zipfile.ZipFile(sys.argv[1])\nassert z.testzip() is None\n"
                                                             "n=z.namelist()\nprint(len(n), n[0], n[-1], sum(i.file_size for i in z.infolist()))"), path});
            QVERIFY(p.waitForFinished(120000));
            QCOMPARE(QString::fromUtf8(p.readAllStandardOutput()).trimmed(), expect);
        };
        check(zip, QStringLiteral("4 1.png пусто.psd %1").arg(big.size() + 13));
        // «Стоп» — zip не появляется, прежний не портится
        auto stop = std::make_shared<std::atomic_bool>(true);
        QCOMPARE(Zip::write(zip, entries, {}, stop), QStringLiteral("Остановлено"));
        check(zip, QStringLiteral("4 1.png пусто.psd %1").arg(big.size() + 13));
        // 70 000 файлов (по одному маленькому, один и тот же на диске) — ZIP64
        QList<Zip::Entry> many;
        for (int i = 0; i < 70000; ++i)
            many << Zip::Entry{dir.filePath("2.jpg"), QStringLiteral("%1.jpg").arg(i + 1)};
        const QString zip64 = dir.filePath("many.zip");
        QCOMPARE(Zip::write(zip64, many), QString());
        check(zip64, QStringLiteral("70000 1.jpg 70000.jpg %1").arg(70000 * 3));
    }

    // Задание для ComfyUI (поддельного): итог, шаги из журнала, не принял, ошибка при счёте, не сохранил, «Стоп»
    void comfyRun() {
        FakeComfy fake;
        QTemporaryDir tmp;
        const QString img = tmp.filePath(QStringLiteral("кусок 1.png")), log = tmp.filePath(QStringLiteral("comfyui.log"));
        QImage pic(40, 30, QImage::Format_RGB888);
        pic.fill(Qt::red);
        QVERIFY(pic.save(img));
        QVERIFY(Comfy::alive(fake.url()));
        QVERIFY(!Comfy::alive(QStringLiteral("http://127.0.0.1:9")));
        auto go = [&](QString *error, std::shared_ptr<std::atomic_bool> cancel = {}, QList<Comfy::Step> *steps = nullptr) {
            Comfy::Job job;
            job.server = fake.url();
            job.image = img;
            job.work = tmp.filePath(QStringLiteral("work"));
            job.log = log;
            job.cancel = cancel;
            job.tick = [steps, log](double, Comfy::Step st) {
                if (steps)
                    *steps << st;
                QFile lf(log);                  // «Qwen» пишет полоску шагов в журнал
                if (lf.open(QIODevice::Append))
                    lf.write(" 13/25 [06:20<08:25, 26.46s/it]\n");
            };
            QFuture<QString> fut = QtConcurrent::run([job, error] { return Comfy::run(job, error); });
            while (!fut.isFinished())
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            return fut.result();
        };
        QFile(log).open(QIODevice::WriteOnly);
        QString err;
        QList<Comfy::Step> steps;
        const QString out = go(&err, {}, &steps);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(out, tmp.filePath(QStringLiteral("work/кусок 1/clean/кусок 1.png")));
        QCOMPARE(QImage(out).size(), QSize(40, 30));
        QVERIFY(steps.size() >= 2 && !steps[0].ok() && steps.last().ok() && steps.last().step == 13 && steps.last().eta == 505);
        // граф: страница из папки задания, итог — в её «clean»
        QCOMPARE(fake.prompt["1"].toObject()["inputs"].toObject()["folder"].toString(), tmp.filePath(QStringLiteral("work/кусок 1")));
        QCOMPARE(fake.prompt["50"].toObject()["inputs"].toObject()["subfolder"].toString(), QStringLiteral("clean"));
        fake.mode = QStringLiteral("reject");
        QVERIFY(go(&err).isEmpty());
        QCOMPARE(err, QStringLiteral("ComfyUI не принял задание: Prompt outputs failed validation; узел 451 (UNETLoader): Value not in list unet_name"));
        fake.mode = QStringLiteral("fail");
        QVERIFY(go(&err).isEmpty());
        QCOMPARE(err, QStringLiteral("Ошибка в ComfyUI: KSampler: нехватка памяти"));
        fake.mode = QStringLiteral("nosave");
        fake.polls = 0;
        QVERIFY(go(&err).isEmpty());
        QCOMPARE(err, QStringLiteral("ComfyUI закончил, но не сохранил картинку"));
        fake.mode = QStringLiteral("ok");
        fake.polls = 1000;
        auto cancel = std::make_shared<std::atomic_bool>(false);
        QTimer::singleShot(2500, [cancel] { cancel->store(true); });
        QVERIFY(go(&err, cancel).isEmpty());
        QCOMPARE(err, QStringLiteral("Остановлено"));
        QCOMPARE(fake.interrupts, 1);
        Comfy::Job none;
        none.server = QStringLiteral("http://127.0.0.1:9");
        none.image = img;
        none.work = tmp.filePath(QStringLiteral("work"));
        QVERIFY(Comfy::run(none, &err).isEmpty() && err.startsWith(QStringLiteral("Нет связи с ComfyUI")));
    }

    // ---- Скачивание моделей ----
    // Настоящее скачивание по HTTPS с Hugging Face (маленький файл): защищённое соединение и пересылки работают.
    // Только когда задано TRANSBIK_NET_TEST=1 (автосборка на Windows)
    void downloadReal() {
        if (qEnvironmentVariable("TRANSBIK_NET_TEST") != QLatin1String("1"))
            QSKIP("без сети (TRANSBIK_NET_TEST=1)");
        QTemporaryDir dir;
        QList<Download::File> yml;
        for (const Download::File &f : Download::findModels())
            if (f.rel.endsWith(QLatin1String(".yml")))
                yml << f;
        QCOMPARE(yml.size(), 1);
        Download::Job job(dir.path(), yml);
        const DlResult r = dlRun(job);
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(Download::ready(dir.path(), yml));
    }

    // ---- Шаг «Перевод» ----
    // Сверка со старым Transbik (tests/golden/translate.json, tools/old_translate_gen.py): 300 случайных глав —
    // части, текст для ChatGPT (обычный и «Только без перевода»), разбор ответа и итог вставки совпадают
    void translateLikeOldTransbik() {
        QFile f(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/translate.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        const QString head = root["prompt"].toString();
        QCOMPARE(head, Translation::defaultPrompt());
        const QJsonArray cases = root["cases"].toArray();
        QCOMPARE(cases.size(), 300);
        int texts = 0, answers = 0;
        for (int ci = 0; ci < cases.size(); ++ci) {
            const QJsonObject c = cases[ci].toObject();
            const QJsonObject data = c["data"].toObject();
            QList<Translation::Page> pages;
            QList<Project::Phrase> all;
            const QJsonArray jp = data["pages"].toArray();
            for (int i = 0; i < jp.size(); ++i) {
                Translation::Page pg;
                pg.number = i + 1;
                pg.image = QFileInfo(jp[i].toObject()["file"].toString()).completeBaseName() + ".jpg";
                for (const QJsonValue &v : jp[i].toObject()["items"].toArray()) {
                    const QJsonObject it = v.toObject();
                    Project::Phrase p;
                    p.n = it["n"].toInt(); p.kind = it["kind"].toString(); p.en = it["en"].toString(); p.ru = it["ru"].toString();
                    p.pid = QString::number(i);
                    pg.phrases << p;
                    all << p;
                }
                pages << pg;
            }
            const QString where = QStringLiteral("случай %1").arg(ci);
            const QList<QList<int>> parts = Translation::parts(pages, data["opts"].toObject()["per_part"].toInt(), true);
            const QJsonArray ex = c["export"].toArray();
            QVERIFY2(parts.size() == ex.size(), qPrintable(where));
            for (int k = 0; k < parts.size(); ++k) {
                const Translation::Copy cp = Translation::copyText(pages, parts[k], false, true);
                const QJsonObject e = ex[k].toObject();
                QVERIFY2(cp.text == head + e["text"].toString(), qPrintable(where + " часть " + QString::number(k)));
                QVERIFY2(cp.count == e["count"].toInt(), qPrintable(where));
                QList<int> pn;
                for (const QJsonValue &v : e["pages"].toArray()) pn << v.toInt();
                QVERIFY2(cp.pages == pn, qPrintable(where));
                ++texts;
            }
            // «Только без перевода»: одна часть из всех страниц, где есть фразы без перевода
            QList<int> every;
            for (int i = 0; i < pages.size(); ++i) every << i;
            const Translation::Copy miss = Translation::copyText(pages, every, true, true);
            const QJsonObject m = c["missing"].toObject();
            QVERIFY2(miss.text == (m["text"].toString().isEmpty() ? QString() : head + m["text"].toString()), qPrintable(where + " без перевода"));
            QVERIFY2(miss.count == m["count"].toInt(), qPrintable(where));
            ++texts;
            // разбор ответа
            QList<int> expected;
            for (const Project::Phrase &p : all) if (p.kind != "skip") expected << p.n;
            const QMap<int, QString> parsed = Translation::parseAnswer(c["answer"].toString(), expected);
            const QJsonObject jparsed = c["parsed"].toObject();
            QVERIFY2(parsed.size() == jparsed.size(), qPrintable(where));
            for (auto it = jparsed.begin(); it != jparsed.end(); ++it)
                QVERIFY2(parsed.value(it.key().toInt(), "<нет>") == it.value().toString(), qPrintable(where + " №" + it.key() + ": " + parsed.value(it.key().toInt())));
            // итог вставки
            QList<Project::Phrase> after = all;
            const Translation::Pasted r = Translation::paste(after, c["answer"].toString(), true);
            const QJsonObject res = c["result"].toObject();
            auto ints = [](const QJsonValue &v) { QList<int> o; for (const QJsonValue &x : v.toArray()) o << x.toInt(); return o; };
            QVERIFY2(r.matched == res["matched"].toInt(), qPrintable(where));
            QVERIFY2(r.got == res["got"].toInt(), qPrintable(where));
            QVERIFY2(r.missing == ints(res["missing"]), qPrintable(where));
            QVERIFY2(r.replaced == ints(res["replaced"]), qPrintable(where));
            QVERIFY2(r.suspicious == res["suspicious"].toBool(), qPrintable(where));
            QVERIFY2(r.unknown == ints(res["unknown"]), qPrintable(where));
            int k = 0;
            const QJsonArray ja = c["after"].toArray();
            for (int i = 0; i < ja.size(); ++i)
                for (const QJsonValue &v : ja[i].toArray()) {
                    QVERIFY2(after[k].ru == v.toString(), qPrintable(where + " №" + QString::number(after[k].n) + ": " + after[k].ru + " ≠ " + v.toString()));
                    ++k;
                }
            const QJsonObject undo = c["undo"].toObject();
            QVERIFY2(r.before.size() == undo.size(), qPrintable(where));
            for (auto it = undo.begin(); it != undo.end(); ++it)
                QVERIFY2(r.before.value(it.key().toInt(), "<нет>") == it.value().toString(), qPrintable(where));
            ++answers;
        }
        qInfo("перевод: %d текстов и %d ответов совпали со старым Transbik", texts, answers);
    }

    // Новое по сравнению со старым Transbik: звуки, которые не переводятся; «перевод съехал»; прямые кавычки;
    // текст оригинала одной строкой; номера и слова по числу
    void translateNew() {
        using namespace Translation;
        QCOMPARE(ranges({52, 37, 38, 39, 480, 40, 38}), QString("37–40, 52, 480"));
        QCOMPARE(ranges({}), QString());
        QCOMPARE(plural(1, "фраза", "фразы", "фраз"), QString("фраза"));
        QCOMPARE(plural(3, "фраза", "фразы", "фраз"), QString("фразы"));
        QCOMPARE(plural(11, "фраза", "фразы", "фраз"), QString("фраз"));
        QCOMPARE(plural(22, "фраза", "фразы", "фраз"), QString("фразы"));
        QCOMPARE(plural(112, "фраза", "фразы", "фраз"), QString("фраз"));
        QCOMPARE(clean("\"ТАК\""), QString("ТАК"));
        QCOMPARE(clean("\"А\" И \"Б\""), QString("\"А\" И \"Б\""));
        QCOMPARE(clean("«ДВА» И «ДВА»"), QString("«ДВА» И «ДВА»"));
        QCOMPARE(clean("[ЗВУК] БУМ"), QString("БУМ"));
        QCOMPARE(clean("  пропуск "), QString("-"));
        QCOMPARE(clean("(надпись)"), QString("-"));

        auto ph = [](int n, const char *kind, const char *en, const char *ru = "") {
            Project::Phrase p; p.n = n; p.kind = kind; p.en = en; p.ru = ru; return p;
        };
        QList<Page> pages{{1, "01.jpg", {ph(1, "dialog", "HELLO\n  THERE"), ph(2, "sfx", "BOOM")}},
                          {2, "02.jpg", {ph(3, "sfx", "BAM")}},
                          {3, "03.jpg", {ph(4, "skip", "©"), ph(5, "dialog", "BYE", "ПОКА")}}};
        // звуки не переводятся: страница 2 (только звук) не входит в части, звуков нет в тексте
        QCOMPARE(parts(pages, 10, false), (QList<QList<int>>{{0, 2}}));
        QCOMPARE(parts(pages, 1, true), (QList<QList<int>>{{0}, {1}, {2}}));
        Copy c = copyText(pages, {0, 2}, false, false);
        QCOMPARE(c.numbers, (QList<int>{1, 5}));
        QVERIFY(c.text.contains("\n1. HELLO THERE\n"));      // оригинал одной строкой
        QVERIFY(!c.text.contains("[ЗВУК] BOOM"));   // звука нет (слово BOOM есть в самой инструкции)
        QVERIFY(c.text.contains("В этом сообщении 2 фраз с номерами: 1, 5."));
        c = copyText(pages, {0, 1, 2}, true, true);
        QCOMPARE(c.numbers, (QList<int>{1, 2, 3}));
        QVERIFY(c.text.contains("2. [ЗВУК] BOOM"));
        QCOMPARE(c.pages, (QList<int>{1, 2}));
        QCOMPARE(copyText(pages, {2}, true, false).text, QString());   // на стр. 3 переводить нечего
        // своя инструкция вместо стандартной
        QVERIFY(copyText(pages, {0}, false, true, "  Своя инструкция  ").text.startsWith("Своя инструкция\n\nВ этом сообщении 2 фраз"));

        // вставка: звук при «не переводить» не трогается и не считается «без перевода»
        QList<Project::Phrase> all;
        for (const Page &p : pages) all << p.phrases;
        Pasted r = paste(all, "1. ПРИВЕТ\n2. БАХ\n5. ДО ВСТРЕЧИ", false, {1, 5});
        QCOMPARE(r.matched, 2);
        QVERIFY(all[1].ru.isEmpty() && all[2].ru.isEmpty());
        QVERIFY(r.missing.isEmpty());
        QCOMPARE(r.replaced, QList<int>{5});
        QCOMPARE(r.before.value(1), QString());
        QCOMPARE(r.before.value(5), QString("ПОКА"));
        QVERIFY(r.foreign.isEmpty());
        // ChatGPT начал нумерацию с 1: строки достались фразам не из скопированной части
        all[0].ru.clear();
        r = paste(all, "1. А\n3. Б", true, {3, 5});
        QCOMPARE(r.foreign, QList<int>{1});
        QCOMPARE(r.missing, QList<int>{2});
        // одинаковый перевод — не изменение
        r = paste(all, "3. Б", true);
        QCOMPARE(r.matched, 1);
        QVERIFY(r.before.isEmpty());
        QVERIFY(r.foreign.isEmpty());   // скопированное неизвестно — «съехал» не считается
    }

    // ---- Дополнение CUDA ----
    // Распаковка архивов по частям: без сжатия, deflate (больше одного куска на входе и выходе), zip64,
    // порча данных (CRC), не архив, нет нужной записи, ненужные записи пропускаются
    // «Найти и заменить»: регистр, целое слово (русские буквы), в оригинале, «-» и пустое не трогаются, замена с конца
    void translateFind() {
        auto ph = [](int n, const QString &en, const QString &ru) { Project::Phrase p; p.n = n; p.en = en; p.ru = ru; return p; };
        QList<Project::Phrase> list = {ph(1, "RAIN", "ДОЖДЬ ВОТ-ВОТ НАЧНЁТСЯ..."), ph(2, "rain, rain", "Дождь, дождь, дождик!"), ph(3, "-", "-"),
                                       ph(4, "", ""), ph(5, "DOZHD", "ПОДОЖДЬ дождь_x 2дождь")};
        using M = Translation::Match;
        QCOMPARE(Translation::find(list, "дождь", false, false, false),
                 (QList<M>{{1, 0, 5}, {2, 0, 5}, {2, 7, 5}, {5, 2, 5}, {5, 8, 5}, {5, 17, 5}}));
        QCOMPARE(Translation::find(list, "дождь", false, false, true), (QList<M>{{1, 0, 5}, {2, 0, 5}, {2, 7, 5}}));   // не внутри «ПОДОЖДЬ», «дождь_x», «2дождь»
        QCOMPARE(Translation::find(list, "Дождь", false, true, true), (QList<M>{{2, 0, 5}}));
        QCOMPARE(Translation::find(list, "rain", true, false, true), (QList<M>{{1, 0, 4}, {2, 0, 4}, {2, 6, 4}}));
        QCOMPARE(Translation::find(list, "-", false, false, false), (QList<M>{{1, 9, 1}}));                          // «-» (как в оригинале) не ищется
        QVERIFY(Translation::find(list, "", false, false, false).isEmpty());
        QCOMPARE(Translation::find(list, "вот.вот", false, false, false).size(), 0);                                 // точки и скобки — просто знаки
        QList<Project::Phrase> next = list;
        QCOMPARE(Translation::replace(next, Translation::find(next, "дождь", false, false, true), "ЛИВЕНЬ"), 3);
        QCOMPARE(next[0].ru, QStringLiteral("ЛИВЕНЬ ВОТ-ВОТ НАЧНЁТСЯ..."));
        QCOMPARE(next[1].ru, QStringLiteral("ЛИВЕНЬ, ЛИВЕНЬ, дождик!"));
        QCOMPARE(next[4].ru, list[4].ru);
        QCOMPARE(Translation::replace(next, {{2, 8, 6}}, "ливень"), 1);
        QCOMPARE(next[1].ru, QStringLiteral("ЛИВЕНЬ, ливень, дождик!"));
        QCOMPARE(Translation::replace(next, {{2, 30, 6}}, "x"), 0);                                                 // устаревшее место — мимо
    }

    // ---- Перевод моделью ----
    // Сверка со старым Transbik (tests/golden/model.json, tools/old_model_gen.py): адрес, инструкция, пачки,
    // текст для модели, разбор ответа и чистка перевода на 200 случайных главах
    void modelLikeOldTransbik() {
        QFile f(QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/golden/model.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject g = QJsonDocument::fromJson(f.readAll()).object();
        QCOMPARE(ModelApi::systemPrompt(), g.value("system").toString());
        const QJsonObject bases = g.value("base").toObject();
        for (auto it = bases.begin(); it != bases.end(); ++it)
            QVERIFY2(ModelApi::base(it.key()) == it.value().toString(), qPrintable(it.key() + " → " + ModelApi::base(it.key())));
        int n = 0;
        for (const QJsonValue &cv : g.value("cases").toArray()) {
            const QJsonObject c = cv.toObject();
            QList<ModelApi::Page> pages;
            int pn = 0;
            for (const QJsonValue &pv : c.value("pages").toArray()) {
                ModelApi::Page p{++pn, {}};
                for (const QJsonValue &iv : pv.toArray()) {
                    Project::Phrase ph;
                    ph.n = iv["n"].toInt();
                    ph.kind = iv["kind"].toString();
                    ph.en = iv["en"].toString();
                    p.phrases << ph;
                }
                pages << p;
            }
            const QList<QList<ModelApi::Page>> b = ModelApi::batches(pages);
            const QJsonArray wantB = c.value("batches").toArray(), wantT = c.value("texts").toArray();
            QCOMPARE(b.size(), wantB.size());
            for (int i = 0; i < b.size(); ++i) {
                QJsonArray idx;
                for (const ModelApi::Page &p : b[i])
                    idx << p.number - 1;
                QCOMPARE(idx, wantB[i].toArray());
                QCOMPARE(ModelApi::userText(b[i]), wantT[i].toString());
            }
            QSet<int> want;
            for (const QJsonValue &w : c.value("want").toArray())
                want << w.toInt();
            const QHash<int, QString> got = ModelApi::numbered(ModelApi::stripThink(c.value("answer").toString()), want);
            const QJsonObject wantGot = c.value("got").toObject(), wantClean = c.value("clean").toObject();
            QCOMPARE(got.size(), wantGot.size());
            for (auto it = got.cbegin(); it != got.cend(); ++it) {
                QCOMPARE(it.value(), wantGot.value(QString::number(it.key())).toString());
                QCOMPARE(ModelApi::clean(it.value()), wantClean.value(QString::number(it.key())).toString());
            }
            ++n;
        }
        qInfo().noquote() << QStringLiteral("перевод моделью: %1 глав совпали со старым Transbik").arg(n);
        QCOMPARE(ModelApi::serviceName(""), QStringLiteral("LM Studio"));
        QCOMPARE(ModelApi::serviceName("http://localhost:11434"), QStringLiteral("Ollama"));
        QCOMPARE(ModelApi::serviceName("https://openrouter.ai/api/v1"), QStringLiteral("OpenRouter"));
        QCOMPARE(ModelApi::maxTokens(30), 6100);
        QCOMPARE(ModelApi::maxTokens(200), 12000);
    }
    static bool modelWait(bool &done, int ms = 10000) {
        QElapsedTimer t;
        t.start();
        while (!done && t.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return done;
    }
    void modelClient() {
        FakeModel fake;
        fake.reply = [](const QString &user) {
            QString out = "<think>думаю…\n1. не это</think>\n";
            for (const QString &l : user.split('\n'))
                if (!l.startsWith("===") && !l.isEmpty())
                    out += l.section('.', 0, 0) + ". ПЕРЕВОД\n";
            return out;
        };
        ModelClient c;
        ModelApi::Config cfg{fake.url(), "", "", ""};
        bool done = false, ok = false;
        QStringList models, loaded;
        QString error, text;
        bool lm = false;
        connect(&c, &ModelClient::checked, this, [&](bool o, const QStringList &m, const QStringList &l, bool isLm, const QString &e) { done = true; ok = o; models = m; loaded = l; lm = isLm; error = e; });
        connect(&c, &ModelClient::answered, this, [&](bool o, const QString &t, const QString &e) { done = true; ok = o; text = t; error = e; });
        c.check(cfg);
        QVERIFY(modelWait(done));
        QVERIFY2(ok, qPrintable(error));
        QCOMPARE(models, (QStringList{"qwen3-14b", "gemma-3-12b"}));
        QCOMPARE(loaded, QStringList{"qwen3-14b"});                        // загружена; не модель текста — не считается
        QVERIFY(lm);                                                       // ответил на запрос LM Studio
        // перевод: инструкция, температура, предел ответа, без «думающей» части
        done = false;
        c.ask({fake.url(), "qwen3-14b", "", ""}, "=== Страница 1 ===\n5. HEY\n6. [ЗВУК] BOOM", 2);
        QVERIFY(modelWait(done));
        QVERIFY2(ok, qPrintable(error));
        QCOMPARE(text, QStringLiteral("5. ПЕРЕВОД\n6. ПЕРЕВОД"));
        const QJsonObject body = fake.asked.last();
        QCOMPARE(body.value("model").toString(), QStringLiteral("qwen3-14b"));
        QCOMPARE(body.value("temperature").toDouble(), 0.3);
        QCOMPARE(body.value("max_tokens").toInt(), 2740);
        QVERIFY(body.value("stream").toBool());                           // ответ по частям
        // сервис без stream — ответ целиком тоже понимается
        fake.whole = true;
        done = false;
        c.ask({fake.url(), "qwen3-14b", "", ""}, "5. HEY", 1);
        QVERIFY(modelWait(done));
        QVERIFY2(ok && text == QStringLiteral("5. ПЕРЕВОД"), qPrintable(error + text));
        fake.whole = false;
        // рассуждения (LM Studio кладёт их отдельно) в перевод не попадают; модель пошла по кругу — оборвать с понятной ошибкой
        fake.thinking = QStringLiteral("Сначала разберу фразы по порядку и подумаю о тоне. ");
        done = false;
        c.ask({fake.url(), "qwen3-14b", "", ""}, "5. HEY", 1);
        QVERIFY(modelWait(done));
        QVERIFY2(ok && text == QStringLiteral("5. ПЕРЕВОД"), qPrintable(error + text));
        QString para;
        for (int i = 0; i < 4; ++i)
            para += QStringLiteral("Фраза %1: надо подобрать слово покороче, чтобы влезло в пузырь. ").arg(i + 1);
        fake.thinking = para.repeated(20);
        done = false;
        c.ask({fake.url(), "qwen3-14b", "", ""}, "5. HEY", 1);
        QVERIFY(modelWait(done));
        QVERIFY2(!ok && error.startsWith(QStringLiteral("Модель зациклилась")), qPrintable(QString("ok=%1 error=%2 text=%3").arg(ok).arg(error, text.left(200))));
        fake.thinking.clear();
        QVERIFY(!ModelApi::looping(para) && !ModelApi::looping(para.repeated(2)) && ModelApi::looping(para.repeated(6)));   // короче 1500 знаков — не судим
        QCOMPARE(body.value("messages").toArray().at(0).toObject().value("content").toString(), ModelApi::systemPrompt());
        QVERIFY(fake.auth.last().isEmpty());                               // без ключа — без заголовка
        // ключ и своя инструкция
        done = false;
        c.ask({fake.url(), "", "sk-123", "Своя инструкция"}, "1. A", 1);
        QVERIFY(modelWait(done));
        QCOMPARE(fake.auth.last(), QStringLiteral("Bearer sk-123"));
        QCOMPARE(fake.asked.last().value("messages").toArray().at(0).toObject().value("content").toString(), QStringLiteral("Своя инструкция"));
        QVERIFY(!fake.asked.last().contains("model"));                     // пусто — та, что загружена
        // сервис не принял ключ
        fake.status = 401;
        done = false;
        c.ask(cfg, "1. A", 1);
        QVERIFY(modelWait(done));
        QVERIFY(!ok);
        QVERIFY2(error.startsWith(QStringLiteral("Сервис не принял ключ (ошибка 401)")) && error.contains("bad key"), qPrintable(error));
        // по адресу отвечает не модель
        fake.status = 200;
        fake.garbage = true;
        done = false;
        c.check(cfg);
        QVERIFY(modelWait(done));
        QVERIFY(!ok && error.startsWith(QStringLiteral("По этому адресу отвечает не модель")));
        fake.garbage = false;
        // «Стоп» — без ответа и без ошибки
        fake.slow = true;
        done = false;
        c.ask(cfg, "1. A", 1);
        QTest::qWait(200);
        QVERIFY(c.busy());
        c.stop();
        QTest::qWait(300);
        QVERIFY(!done && !c.busy());
        // нет связи (порт закрыт) — подсказка про LM Studio для своего компьютера
        QTcpServer dead;
        dead.listen(QHostAddress::LocalHost);
        const quint16 port = dead.serverPort();
        dead.close();
        done = false;
        c.check({QStringLiteral("http://127.0.0.1:%1/v1").arg(port), "", "", ""});
        QVERIFY(modelWait(done));
        QVERIFY2(!ok && error.contains(QStringLiteral("Developer → Start server")), qPrintable(error));
        // ключ: хранится не открытым текстом, читается обратно
        const QString stored = Secret::protect("sk-секрет");
        QVERIFY(!stored.contains("sk-") && !stored.isEmpty());
        QCOMPARE(Secret::unprotect(stored), QStringLiteral("sk-секрет"));
        QVERIFY(Secret::protect("").isEmpty() && Secret::unprotect("").isEmpty());
    }

    // ---- Проверка ошибок ----
    static bool spellWait(SpellChecker &sc, int ms = 20000) {
        QElapsedTimer t;
        t.start();
        while (sc.busy() && t.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return !sc.busy();
    }
    // Чистые функции — как в старом Transbik (ответы взяты из его spell.py)
    void spellLikeOldTransbik() {
        const QList<QPair<QString, bool>> st = {{"ОГО-О-О", true}, {"УРА-А-А", true}, {"СИ-И-ИНЕЕ", true}, {"П-привет", true}, {"НЕЕЕТ", true},
            {"ПРИВЕТ", false}, {"ВОТ-ВОТ", false}, {"КАП-КАП", false}, {"ОГО-ОО", true}, {"АА", false}, {"ААА", true}, {"кто-то", false},
            {"Ну-у", true}, {"ДА-А", true}, {"А-А", true}, {"ЭЙ", false}, {"ммм", true}, {"Шшш-ш", true}};
        for (const auto &[w, want] : st)
            QVERIFY2(Spell::stretched(w) == want, qPrintable(w));
        QCOMPARE(Spell::token("ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...", 14, 8), QStringLiteral("НАЧЕНТСЯ"));
        QCOMPARE(Spell::token("ОГО-О-О! ЗДОРОВО", 0, 3), QStringLiteral("ОГО-О-О"));
        QCOMPARE(Spell::token("А-А-А", 2, 1), QStringLiteral("А-А-А"));
        QCOMPARE(Spell::token("**ЖИРНЫЙ** текст", 2, 3), QStringLiteral("ЖИРНЫЙ"));
        QCOMPARE(Spell::token("слово-", 0, 5), QStringLiteral("слово"));
        QCOMPARE(Spell::token("-x", 1, 1), QStringLiteral("x"));
        QList<int> pos;
        QCOMPARE(Spell::cleanMarks("**ПРИВЕТ** {#ff0000}мир{/} //курсив// {=пометка}x{/=}", &pos), QStringLiteral("ПРИВЕТ мир курсив x"));
        QCOMPARE(pos, (QList<int>{2, 3, 4, 5, 6, 7, 10, 20, 21, 22, 26, 29, 30, 31, 32, 33, 34, 37, 48, 53}));
        QCOMPARE(Spell::cleanMarks("без пометок", &pos), QStringLiteral("без пометок"));
        QCOMPARE(pos.size(), 12);
        QVERIFY(Spell::isUpper("ПРИВЕТ!") && Spell::isUpper("ЁЖ") && !Spell::isUpper("Привет") && !Spell::isUpper("123"));
        // склейка в один запрос и разбор обратно
        const QStringList cleans = {"ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...", "Привет, мир", QString(14990, QLatin1Char('a'))};
        const QList<Spell::Batch> b = Spell::batches(cleans);
        QCOMPARE(b.size(), 2);
        QCOMPARE(b[0].joined, QStringLiteral("дождь вот-вот начентся...\n\nПривет, мир\n\n"));
        QCOMPARE(b[0].starts, (QList<int>{0, 27}));
        // ответ настоящего LanguageTool на «дождь вот-вот начентся...»
        const QByteArray lt = R"({"matches":[
            {"message":"Это предложение не начинается с заглавной буквы.","offset":0,"length":5,"replacements":[{"value":"Дождь"}],"rule":{"issueType":"typographical","category":{"id":"CASING"}}},
            {"message":"Возможно найдена орфографическая ошибка.","offset":14,"length":8,"replacements":[{"value":"начнётся"},{"value":"начнется"}],"rule":{"issueType":"misspelling","category":{"id":"TYPOS"}}},
            {"message":"Пропущена запятая","offset":27,"length":11,"replacements":[{"value":"Привет, мир"}],"rule":{"issueType":"typographical","category":{"id":"PUNCTUATION"}}}]})";
        bool ok = false;
        const QList<Spell::Error> errs = Spell::parseLanguageTool(lt, false, &ok);
        QVERIFY(ok);
        QCOMPARE(errs.size(), 3);
        QCOMPARE(errs[0].what, QStringLiteral("пунктуация"));
        QCOMPARE(errs[1].kind, QStringLiteral("spell"));
        QCOMPARE(errs[1].what, QStringLiteral("орфография"));
        QVERIFY(!Spell::parseLanguageTool("<html>", false, &ok).size() && !ok);
        QCOMPARE(Spell::parseLanguageTool(lt, true).size(), 2);   // CASING у заглавного текста отброшен
        const QList<QList<Spell::Error>> back = Spell::splitBack(b[0], cleans, errs);
        QCOMPARE(back[0].size(), 1);                                // «с большой буквы» у заглавного — не ошибка
        QCOMPARE(back[0][0].o, 14);
        QCOMPARE(back[0][0].fix, (QStringList{"НАЧНЁТСЯ", "НАЧНЕТСЯ"}));
        QCOMPARE(back[1].size(), 1);
        QCOMPARE(back[1][0].o, 0);
        QCOMPARE(back[1][0].what, QStringLiteral("пунктуация"));      // запятая уже есть в «исправлении» и в тексте — не «запятая»
        Spell::Batch one{QStringLiteral("зонт дурак\n\n"), {0}, {0}};
        Spell::Error comma{0, 10, "grammar", "пунктуация", "", {"зонт, дурак"}};
        QCOMPARE(Spell::splitBack(one, {"зонт дурак"}, {comma})[0][0].what, QStringLiteral("запятая"));
    }
    // Без интернета: Hunspell и русский словарь LibreOffice
    void spellOffline() {
        QTemporaryDir dir;
        SpellChecker sc;
        sc.init(dir.filePath("cache.json"), dir.filePath("dict"));
        QElapsedTimer t;
        t.start();
        QList<Spell::Error> e = sc.offline("ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...");
        qInfo().noquote() << QStringLiteral("словарь: загрузка и первая проверка %1 мс").arg(t.elapsed());
        QCOMPARE(e.size(), 1);
        QCOMPARE(e[0].o, 14);
        QCOMPARE(e[0].l, 8);
        QCOMPARE(e[0].kind, QStringLiteral("spell"));
        QVERIFY2(e[0].fix.contains(QStringLiteral("НАЧНЁТСЯ")) || e[0].fix.contains(QStringLiteral("НАЧНЕТСЯ")), qPrintable(e[0].fix.join(',')));
        for (const QString &f : e[0].fix)
            QVERIFY2(Spell::isUpper(f), qPrintable(f));             // у текста заглавными и варианты заглавные
        // правильные слова: заглавные, строчные, с «ё» и без, через дефис, английские и короткие не проверяются
        for (const char *ok : {"ЭЙ! ТЫ КУДА СОБРАЛСЯ?!", "Ёжик идёт домой", "ежик идет домой", "кто-то пришёл", "OK, BOSS", "НУ ДА", "СЕЙЧАС ХЛЫНЕТ."})
            QVERIFY2(sc.offline(QString::fromUtf8(ok)).isEmpty(), ok);
        e = sc.offline("Превет, как дила?");
        QCOMPARE(e.size(), 2);
        QVERIFY(e[0].fix.contains(QStringLiteral("Привет")));
        t.restart();
        for (int i = 0; i < 100; ++i)
            sc.offline("МЫ ОПЯТЬ ОПОЗДАЕМ. ПОСМОТРИ НА НЕБО.");
        qInfo().noquote() << QStringLiteral("словарь: 100 фраз без ошибок за %1 мс").arg(t.elapsed());
        QVERIFY(QFileInfo::exists(dir.filePath("dict/ru_RU.dic")));
    }
    // С пробным «LanguageTool»: один запрос на все тексты, запоминание, свой словарь, без интернета — словарь
    void spellOnline() {
        QTemporaryDir dir;
        FakeLanguageTool lt;
        lt.reply = [](const QString &text) {
            QJsonArray m;
            for (const char *w : {"начентся", "дила"}) {
                const qsizetype at = text.indexOf(QString::fromUtf8(w));
                if (at >= 0)
                    m << QJsonObject{{"message", "ошибка"}, {"offset", int(at)}, {"length", int(QString::fromUtf8(w).size())},
                                     {"replacements", QJsonArray{QJsonObject{{"value", "начнётся"}}}},
                                     {"rule", QJsonObject{{"issueType", "misspelling"}, {"category", QJsonObject{{"id", "TYPOS"}}}}}};
            }
            return QJsonDocument(QJsonObject{{"matches", m}}).toJson();
        };
        const QString a = "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...", b = "**БУМ!** и всё", c = "Как дила?";
        {
            SpellChecker sc;
            sc.init(dir.filePath("cache.json"), dir.filePath("dict"));
            sc.setUrl(lt.url());
            int changed = 0;
            connect(&sc, &SpellChecker::changed, this, [&] { ++changed; });
            sc.check({a, b, c, "-", "", a});
            QVERIFY(spellWait(sc));
            QCOMPARE(lt.texts.size(), 1);                                       // всё одним запросом
            QCOMPARE(lt.texts[0], QStringLiteral("дождь вот-вот начентся...\n\nБУМ! и всё\n\nКак дила?\n\n"));
            QVERIFY(changed >= 1 && sc.lastOnline());
            QCOMPARE(sc.errors(a).size(), 1);
            QCOMPARE(sc.errors(a)[0].fix, QStringList{"НАЧНЁТСЯ"});
            QCOMPARE(sc.errors(b).size(), 0);
            QCOMPARE(sc.errors(c).size(), 1);
            QCOMPARE(sc.errors(c)[0].o, 4);
            QCOMPARE(sc.errors(c)[0].fix, QStringList{"начнётся"});             // текст не заглавными — варианты как есть
            // уже проверенное второй раз не отправляется
            sc.check({a, c});
            QVERIFY(spellWait(sc));
            QCOMPARE(lt.texts.size(), 1);
            // свой словарь: слово больше не ошибка
            sc.setWords({"Дила"});
            QCOMPARE(sc.errors(c).size(), 0);
            QCOMPARE(sc.words(), QStringList{"дила"});
            sc.setWords({});
            sc.flush();
        }
        {   // между запусками — из файла, без запросов
            SpellChecker sc;
            sc.init(dir.filePath("cache.json"), dir.filePath("dict"));
            sc.setUrl(lt.url());
            QVERIFY(sc.known(a) && sc.known(c) && !sc.known("новое"));
            QCOMPARE(sc.errors(a).size(), 1);
            // сервис не отвечает — словарь на компьютере, и пять минут интернет не пробуется
            lt.status = 500;
            sc.check({"Превет"});
            QVERIFY(spellWait(sc));
            QCOMPARE(lt.texts.size(), 2);
            QVERIFY(!sc.lastOnline());
            QCOMPARE(sc.errors("Превет").size(), 1);
            sc.check({"Ещё одно слово"});
            QVERIFY(spellWait(sc));
            QCOMPARE(lt.texts.size(), 2);
        }
    }
    // Настоящий LanguageTool (если есть интернет)
    void spellReal() {
        QTemporaryDir dir;
        SpellChecker sc;
        sc.init(dir.filePath("cache.json"), dir.filePath("dict"));
        const QString a = "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ...";
        sc.check({a, "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!"});
        QVERIFY(spellWait(sc));
        if (!sc.lastOnline())
            QSKIP("LanguageTool не отвечает — нет интернета");
        QCOMPARE(sc.errors(a).size(), 1);
        QCOMPARE(sc.errors(a)[0].o, 14);
        QCOMPARE(sc.errors(a)[0].kind, QStringLiteral("spell"));
        QCOMPARE(sc.errors("ЭЙ! ТЫ КУДА СОБРАЛСЯ?!").size(), 0);
    }
    void unzipArchives() {
        const QString data = QStringLiteral(QT_TESTCASE_SOURCEDIR "/tests/data/zip/");
        QTemporaryDir dir;
        const QDir d(dir.path());
        auto sha = [&](const QString &name) {
            QFile f(d.filePath(name));
            return f.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256).toHex() : QByteArray();
        };
        qint64 steps = 0;
        QString why = Cuda::unzip(data + QStringLiteral("normal.zip"),
                                  {{QStringLiteral("a/stored.bin"), d.filePath(QStringLiteral("stored.bin"))},
                                   {QStringLiteral("a/random.bin"), d.filePath(QStringLiteral("random.bin"))},
                                   {QStringLiteral("b/pattern.dll"), d.filePath(QStringLiteral("pattern.dll"))}},
                                  [&](qint64 n) { steps += n; });
        QVERIFY2(why.isEmpty(), qPrintable(why));
        QFile st(d.filePath(QStringLiteral("stored.bin")));
        QVERIFY(st.open(QIODevice::ReadOnly));
        QCOMPARE(st.readAll(), QByteArray("hello stored"));
        QCOMPARE(sha(QStringLiteral("random.bin")), QByteArray("64ecf36ddde13a43debc044480824e9ba2bc517348d869ab87dba11564efcaa9"));
        QCOMPARE(sha(QStringLiteral("pattern.dll")), QByteArray("369dd302776ec4c84fc52398b4cad3ee4b507cee9daffa7a0fcee64e9630e236"));
        QCOMPARE(steps, qint64(12 + 1300000 + 11200000));
        QVERIFY(!QFileInfo::exists(d.filePath(QStringLiteral("skip.txt"))));

        // zip64: размеры и место записи — в дополнительном поле, оглавление — через запись zip64
        why = Cuda::unzip(data + QStringLiteral("zip64.zip"), {{QStringLiteral("big/one.dll"), d.filePath(QStringLiteral("one.dll"))},
                                                               {QStringLiteral("big/two.dll"), d.filePath(QStringLiteral("two.dll"))}});
        QVERIFY2(why.isEmpty(), qPrintable(why));
        QCOMPARE(QFileInfo(d.filePath(QStringLiteral("one.dll"))).size(), qint64(3000000));
        QFile two(d.filePath(QStringLiteral("two.dll")));
        QVERIFY(two.open(QIODevice::ReadOnly));
        QCOMPARE(two.readAll(), QByteArray("second"));

        why = Cuda::unzip(data + QStringLiteral("badcrc.zip"), {{QStringLiteral("a/random.bin"), d.filePath(QStringLiteral("bad.bin"))}});
        QVERIFY2(why.contains(QStringLiteral("повреждён")), qPrintable(why));
        why = Cuda::unzip(data + QStringLiteral("notzip.zip"), {{QStringLiteral("x"), d.filePath(QStringLiteral("x"))}});
        QVERIFY2(why.contains(QStringLiteral("нет оглавления")), qPrintable(why));
        why = Cuda::unzip(data + QStringLiteral("normal.zip"), {{QStringLiteral("nope.dll"), d.filePath(QStringLiteral("nope.dll"))}});
        QCOMPARE(why, QStringLiteral("в архиве нет nope.dll"));
        why = Cuda::unzip(data + QStringLiteral("missing.zip"), {});
        QVERIFY2(why.startsWith(QStringLiteral("не открылся архив")), qPrintable(why));
    }

    // Список дополнения: адреса PyPI, размеры, ~1,29 ГБ; файл с полным адресом скачивается по нему, без зеркал
    void cudaWheelsList() {
        const QList<Download::File> w = Cuda::wheels();
        QCOMPARE(w.size(), 8);
        for (const Download::File &f : w) {
            QVERIFY(f.url.startsWith(QLatin1String("https://files.pythonhosted.org/")));
            QVERIFY(f.url.endsWith(f.rel));
            QCOMPARE(f.sha256.size(), 64);
        }
        QCOMPARE(Cuda::downloadSize(), qint64(1287005817));

        QTemporaryDir dir;
        const QByteArray a = dlData(5000, 9);
        TinyHttp srv;
        srv.files[QStringLiteral("/packages/x/a.whl")] = a;
        Download::File f = dlFile(QStringLiteral("a.whl"), a);
        f.url = srv.url() + QStringLiteral("/packages/x/a.whl");
        Download::Job job(dir.path(), {f}, {QStringLiteral("http://127.0.0.1:1")}); // хосты моделей не при чём
        DlResult r = dlRun(job);
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(Download::ready(dir.path(), {f}));
        // адрес не отвечает — ошибка сразу, зеркал у PyPI нет
        f.rel = QStringLiteral("b.whl");
        f.url = srv.url() + QStringLiteral("/packages/x/missing.whl");
        Download::Job bad(dir.path(), {f}, {srv.url(), srv.url()});
        const int before = srv.requests;
        r = dlRun(bad);
        QVERIFY(!r.ok);
        QCOMPARE(srv.requests - before, 1);
    }

    // Настоящее дополнение: TRANSBIK_CUDA_WHEELS — папка со скачанными архивами (или TRANSBIK_NET_TEST=1 и
    // TRANSBIK_CUDA_DOWNLOAD=1 — скачать с PyPI, ~1,3 ГБ). Распаковать и проверить все DLL.
    void cudaInstallReal() {
        QString wheelsDir = qEnvironmentVariable("TRANSBIK_CUDA_WHEELS");
        if (wheelsDir.isEmpty())
            QSKIP("нет архивов дополнения (TRANSBIK_CUDA_WHEELS)");
        if (!Download::ready(wheelsDir, Cuda::wheels())) {
            if (qEnvironmentVariable("TRANSBIK_CUDA_DOWNLOAD") != QLatin1String("1"))
                QSKIP("архивы не скачаны (TRANSBIK_CUDA_DOWNLOAD=1 — скачать)");
            Download::Job job(wheelsDir, Cuda::wheels());
            const DlResult r = dlRun(job, -1, 1800000);
            QVERIFY2(r.ok, qPrintable(r.error));
        }
        // TRANSBIK_CUDA_INSTALL_TO — поставить туда (CI: дальше проверка загрузки в программе), иначе во временную папку
        QTemporaryDir dir;
        const QString out = qEnvironmentVariable("TRANSBIK_CUDA_INSTALL_TO");
        const QString to = out.isEmpty() ? QDir(dir.path()).filePath(QStringLiteral("cuda")) : out;
        qint64 last = 0, total = 0;
        QElapsedTimer t;
        t.start();
        const QString why = Cuda::install(wheelsDir, to, [&](qint64 d, qint64 all) { last = d; total = all; });
        QVERIFY2(why.isEmpty(), qPrintable(why));
        qInfo().noquote() << QStringLiteral("дополнение CUDA распаковано: %1 МБ за %2 с").arg(total / 1000000).arg(t.elapsed() / 1000.0, 0, 'f', 1);
        QCOMPARE(last, total);
        QVERIFY(QFileInfo::exists(QDir(to).filePath(QStringLiteral("onnxruntime.dll"))));
        QVERIFY(QFileInfo::exists(QDir(to).filePath(QStringLiteral("cudnn_graph64_9.dll"))));
        QVERIFY(QFileInfo::exists(QDir(to).filePath(QStringLiteral("installed.json"))));
        QVERIFY(!QFileInfo::exists(to + QStringLiteral(".new")));
        QVERIFY(!QFileInfo::exists(QDir(to).filePath(QStringLiteral("onnxruntime_providers_tensorrt.dll"))));
    }

    void downloadModels() {
        QTemporaryDir dir;
        const QByteArray a = dlData(300000, 1), b = dlData(1234, 2);
        const QList<Download::File> files{dlFile(QStringLiteral("detector.onnx"), a), dlFile(QStringLiteral("sub/b.yml"), b)};
        TinyHttp good;
        good.files[QStringLiteral("/o/r/resolve/abc/detector.onnx")] = a;
        good.files[QStringLiteral("/o/r/resolve/abc/b.yml")] = b;
        // 1) первый адрес не отвечает (никто не слушает) — берётся зеркало; оба файла на месте и проверены
        QTcpServer dead;
        dead.listen(QHostAddress::LocalHost);
        const QString deadUrl = QStringLiteral("http://127.0.0.1:%1").arg(dead.serverPort());
        dead.close();
        {
            Download::Job job(dir.path(), files, {deadUrl, good.url()});
            QCOMPARE(Download::missing(dir.path(), files).size(), 2);
            const DlResult r = dlRun(job);
            QVERIFY2(r.ok, qPrintable(r.error));
            QVERIFY(Download::ready(dir.path(), files));
            QFile f(dir.filePath(QStringLiteral("sub/b.yml")));
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), b);
            QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("detector.onnx.part"))));
            QCOMPARE(job.done(), job.total());
        }
        // 2) всё уже есть — сеть не нужна
        {
            good.requests = 0;
            Download::Job job(dir.path(), files, {good.url()});
            QVERIFY(dlRun(job).ok);
            QCOMPARE(good.requests, 0);
        }
        // 3) недокачанный кусок продолжается с того же места (Range)
        QFile::remove(dir.filePath(QStringLiteral("detector.onnx")));
        {
            QFile part(dir.filePath(QStringLiteral("detector.onnx.part")));
            QVERIFY(part.open(QIODevice::WriteOnly));
            part.write(a.left(100000));
        }
        {
            good.ranges.clear();
            Download::Job job(dir.path(), files, {good.url()});
            QSignalSpy prog(&job, &Download::Job::progress);
            QVERIFY(dlRun(job).ok);
            QCOMPARE(good.ranges, QStringList({QStringLiteral("100000")}));
            QVERIFY(prog.size() > 0 && prog.first().at(0).toLongLong() >= 100000); // полоса — с того же места
            QVERIFY(Download::ready(dir.path(), files));
        }
        // 4) сайт не умеет продолжать (отвечает 200 на Range) — файл качается заново, без мусора в начале
        QFile::remove(dir.filePath(QStringLiteral("detector.onnx")));
        {
            QFile part(dir.filePath(QStringLiteral("detector.onnx.part")));
            QVERIFY(part.open(QIODevice::WriteOnly));
            part.write(a.left(5000));
        }
        {
            TinyHttp noRange;
            noRange.files = good.files;
            noRange.mode = TinyHttp::NoRange;
            Download::Job job(dir.path(), files, {noRange.url()});
            const DlResult r = dlRun(job);
            QVERIFY2(r.ok, qPrintable(r.error));
        }
        // 5) обрыв на половине у первого сайта — зеркало докачивает с места обрыва
        QFile::remove(dir.filePath(QStringLiteral("detector.onnx")));
        {
            TinyHttp drop;
            drop.files = good.files;
            drop.mode = TinyHttp::DropHalf;
            good.ranges.clear();
            Download::Job job(dir.path(), files, {drop.url(), good.url()});
            const DlResult r = dlRun(job);
            QVERIFY2(r.ok, qPrintable(r.error));
            QCOMPARE(good.ranges.size(), 1);
            QVERIFY(good.ranges.first().toLongLong() > 0);
        }
        // 6) файл испорчен — скачивается заново один раз; снова испорчен — понятная ошибка, мусор не остаётся
        QFile::remove(dir.filePath(QStringLiteral("detector.onnx")));
        {
            TinyHttp bad;
            bad.files = good.files;
            bad.mode = TinyHttp::Corrupt;
            Download::Job job(dir.path(), files, {bad.url()});
            const DlResult r = dlRun(job);
            QVERIFY(!r.ok && !r.stopped);
            QVERIFY2(r.error.contains(QStringLiteral("контрольная сумма")), qPrintable(r.error));
            QCOMPARE(bad.requests, 2);
            QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("detector.onnx"))));
            QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("detector.onnx.part"))));
        }
        // 7) файла нет на сайте — зеркало не спрашивается
        {
            TinyHttp none;
            none.mode = TinyHttp::NotFound;
            good.requests = 0;
            Download::Job job(dir.path(), files, {none.url(), good.url()});
            const DlResult r = dlRun(job);
            QVERIFY(!r.ok && r.error.contains(QStringLiteral("не найден")));
            QCOMPARE(good.requests, 0);
        }
        // 8) «Стоп» — недокачанное остаётся, следующая загрузка продолжает с него
        {
            TinyHttp slow;
            slow.files = good.files;
            slow.mode = TinyHttp::Slow;
            Download::Job job(dir.path(), files, {slow.url()});
            const DlResult r = dlRun(job, 40000);
            QVERIFY(!r.ok && r.stopped && r.error.isEmpty());
            const qint64 have = QFileInfo(dir.filePath(QStringLiteral("detector.onnx.part"))).size();
            QVERIFY(have >= 40000 && have < a.size());
            good.ranges.clear();
            Download::Job again(dir.path(), files, {good.url()});
            QVERIFY(dlRun(again).ok);
            QCOMPARE(good.ranges, QStringList({QString::number(have)}));
            QVERIFY(Download::ready(dir.path(), files));
        }
        // таблица моделей программы: размеры как на Hugging Face, вместе ~245 МБ
        QCOMPARE(Download::totalSize(Download::findModels()) / 1000000, 245);
        QCOMPARE(Download::readModels().size(), 2);
    }

    void naturalOrder() {
        QVERIFY(naturalLess("2.png", "10.png"));
        QVERIFY(!naturalLess("10.png", "2.png"));
        QVERIFY(naturalLess("page9", "page10"));
        QVERIFY(naturalLess("01.png", "1.png"));
        QVERIFY(naturalLess("a.png", "B.png"));
        QVERIFY(naturalLess("стр2", "стр10"));
        QVERIFY(!naturalLess("x", "x"));
        QVERIFY(naturalLess("1", "1a"));
        QVERIFY(naturalLess("99999999999999999999998", "99999999999999999999999")); // длинные числа не переполняются
    }

    void chapterPages() {
        QTemporaryDir dir;
        for (const char *n : {"10.png", "2.jpg", "1.PNG", "cover.webp", "notes.txt", "3.gif", "clip.mp4", "x.avif", "y.bmp", "z.apng", "w.jpeg", "skip.psd"})
            touchFile(dir.filePath(n));
        QDir(dir.path()).mkdir("sub.png"); // папка с «картинным» именем — не страница
        const QStringList names = ChapterFolder::pageNames(dir.path());
        QCOMPARE(names, QStringList({"1.PNG", "2.jpg", "3.gif", "10.png", "clip.mp4", "cover.webp", "w.jpeg", "x.avif", "y.bmp", "z.apng"}));
        QCOMPARE(ChapterFolder::pageCount(dir.path()), 10);
        QCOMPARE(ChapterFolder::pages(dir.path()).first(), dir.filePath("1.PNG"));
        QTemporaryDir empty;
        QVERIFY(ChapterFolder::pages(empty.path()).isEmpty());
    }

    void openedText() {
        const QDateTime now = at(2026, 12, 16, 15, 0);
        QCOMPARE(RecentStore::openedText(at(2026, 12, 16, 14, 32), now), QString("сегодня, 14:32"));
        QCOMPARE(RecentStore::openedText(at(2026, 12, 15, 9, 10), now), QString("вчера, 09:10"));
        QCOMPARE(RecentStore::openedText(at(2026, 12, 3, 9, 10), now), QString("3 дек"));
        QCOMPARE(RecentStore::openedText(at(2025, 12, 3, 9, 10), now), QString("3 дек 2025"));
        QCOMPARE(RecentStore::openedText(at(2025, 12, 31, 23, 0), at(2026, 1, 1, 1, 0)), QString("вчера, 23:00"));
        QCOMPARE(RecentStore::openedText(at(2026, 5, 9, 1, 0), now), QString("9 мая"));
    }

    void statusAndBar() {
        RecentEntry e;
        QCOMPARE(e.statusText(), QString("Ещё не начата"));
        QCOMPARE(e.foundPart(), 0.0);
        e.found = true; e.phrases = 64;
        QCOMPARE(e.statusText(), QString("Найдено 64 фразы"));
        QCOMPARE(e.foundPart(), 1.0);
        e.phrases = 21; QCOMPARE(e.statusText(), QString("Найдено 21 фраза"));
        e.phrases = 11; QCOMPARE(e.statusText(), QString("Найдено 11 фраз"));
        e.phrases = 40; e.translated = 12;
        QCOMPARE(e.statusText(), QString("Перевод: 12 из 40"));
        QCOMPARE(e.translatedPart(), 0.5);
        e.translated = 40; e.textPages = 10; e.insertedPages = 3;
        QCOMPARE(e.statusText(), QString("Вставка: 3 из 10 стр."));
        QCOMPARE(e.translatedPart(), 1.0);
        QCOMPARE(e.insertedPart(), 0.5);
        e.insertedPages = 10;
        QCOMPARE(e.statusText(), QString("Все шаги пройдены · Готово"));
        QCOMPARE(e.insertedPart(), 1.0);
    }

    void recentList() {
        QTemporaryDir dir;
        const QString file = dir.filePath("recent.json");
        RecentStore s(file);
        QVERIFY(s.load());
        const QDateTime t0 = at(2026, 12, 1, 10, 0);
        QStringList ids;
        for (int i = 0; i < 10; ++i)
            ids << s.touch(dir.filePath(QString("ch%1").arg(i)), 5 + i, dir.filePath(QString("ch%1/1.png").arg(i)), t0.addSecs(i * 60));
        QCOMPARE(s.entries().size(), 8);                    // до 8 штук
        QCOMPARE(s.entries().first().name, QString("ch9")); // последняя открытая наверху
        QCOMPARE(s.entries().last().name, QString("ch2"));
        // Повторное открытие: та же запись (тот же id) встаёт наверх, новая не создаётся
        const QString id5 = s.entries()[s.indexOfPath(dir.filePath("ch5"))].id;
        QCOMPARE(s.touch(dir.filePath("ch5/"), 77, "", t0.addDays(1)), id5);
        QCOMPARE(s.entries().size(), 8);
        QCOMPARE(s.entries().first().name, QString("ch5"));
        QCOMPARE(s.entries().first().pages, 77);
        // Убрать и вернуть — на прежнее место
        const QString third = s.entries()[3].name;
        s.remove(3);
        QCOMPARE(s.entries().size(), 7);
        QVERIFY(s.canUndo());
        QCOMPARE(s.removedName(), third);
        QCOMPARE(s.undoRemove(), 3);
        QCOMPARE(s.entries()[3].name, third);
        QVERIFY(!s.canUndo());
        QCOMPARE(s.undoRemove(), -1);
        s.remove(0); s.forgetUndo();
        QVERIFY(!s.canUndo());
        // Запись и чтение
        QVERIFY(s.save());
        RecentStore s2(file);
        QVERIFY(s2.load());
        QCOMPARE(s2.entries().size(), 7);
        QCOMPARE(s2.entries().first().id, s.entries().first().id);
        QCOMPARE(s2.entries().first().opened, s.entries().first().opened);
        // Испорченный файл не роняет программу
        QFile f(file); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("{oops"); f.close();
        RecentStore s3(file);
        QVERIFY(!s3.load());
        QVERIFY(s3.entries().isEmpty());
    }

    void settingsRoundTrip() {
        QTemporaryDir dir;
        const QString file = dir.filePath("settings.json");
        {
            Settings s(file);
            QVERIFY(s.load());
            QCOMPARE(s.value("a", 7).toInt(), 7);
            QSignalSpy spy(&s, &Settings::changed);
            s.setValue("a", 1);
            s.setValue("a", 1); // то же значение — не изменение
            s.setValue("имя", QString("Дождь"));
            QCOMPARE(spy.count(), 2);
            s.setValue("окно", QVariantList{10, 20, 1200, 760}); // прямоугольник окна — списком
            // Значение, которое в файл не ложится, не теряется молча и не затирает прежнее
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Настройка не сохранена"));
            s.setValue("окно", QRect(1, 2, 3, 4));
            QCOMPARE(spy.count(), 3);
        } // закрытие дописывает несохранённое
        Settings s(file);
        QVERIFY(s.load());
        QCOMPARE(s.value("a").toInt(), 1);
        QCOMPARE(s.value("имя").toString(), QString("Дождь"));
        const QVariantList r = s.value("окно").toList();
        QCOMPARE(r.size(), 4);
        QCOMPARE(r[2].toInt(), 1200);
        QVERIFY(!QFile::exists(file + ".bad"));
        QFile f(file); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("не json"); f.close();
        Settings bad(file);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("повреждён"));
        QVERIFY(!bad.load());
        QVERIFY(QFile::exists(file + ".bad")); // испорченный файл не теряется
        QCOMPARE(bad.value("a", 5).toInt(), 5);
    }

    void folderScan() {
        QTemporaryDir dir;
        QDir d(dir.path());
        d.mkpath("Глава 10"); d.mkpath("Глава 2"); d.mkpath("Том/Глава 1"); d.mkpath("Видео");
        for (int i = 1; i <= 5; ++i) touchFile(d.filePath(QString("Глава 2/%1.png").arg(i)));
        touchFile(d.filePath("Глава 10/1.jpg"));
        touchFile(d.filePath("Видео/a.txt"));
        QList<FolderInfo> l = FolderScan::subfolders(dir.path());
        QCOMPARE(l.size(), 4);
        QCOMPARE(l[0].name, QString("Видео"));
        QCOMPARE(l[1].name, QString("Глава 2"));   // 2 раньше 10
        QCOMPARE(l[2].name, QString("Глава 10"));
        QCOMPARE(l[1].pictures, 5);
        QCOMPARE(l[1].firstPictures.size(), 3);
        QCOMPARE(QFileInfo(l[1].firstPictures[0]).fileName(), QString("1.png"));
        QCOMPARE(FolderScan::subtitle(l[0]), QString("нет картинок"));
        QCOMPARE(FolderScan::subtitle(l[1]), QString("5 картинок"));
        QCOMPARE(FolderScan::subtitle(l[3]), QString("папки внутри"));
        QCOMPARE(FolderScan::picturesText(18), QString("18 картинок"));
        QCOMPARE(FolderScan::picturesText(21), QString("21 картинка"));
        QCOMPARE(FolderScan::picturesText(24), QString("24 картинки"));
        QCOMPARE(FolderScan::picturesText(11), QString("11 картинок"));
        QCOMPARE(FolderScan::filtered(l, "глава").size(), 2);
        QCOMPARE(FolderScan::filtered(l, "  ").size(), 4);
        l[0].modifiedMs = 5; l[1].modifiedMs = 9; l[2].modifiedMs = 1; l[3].modifiedMs = 7;
        FolderScan::sort(l, FolderScan::ByDate);   // новые первыми
        QCOMPARE(l[0].name, QString("Глава 2"));
        QCOMPARE(l[3].name, QString("Глава 10"));
        QCOMPARE(FolderScan::info(d.filePath("Глава 2")).pictures, 5);
    }

    void viewMath() {
        using namespace ViewMath;
        const QSizeF page(1280, 1820), view(1000, 826);
        // «Целиком»: страница влезает между полосами сверху и снизу и стоит по центру
        const View f = fit(page, view, 1.0);
        QCOMPARE(f.zoom, (826.0 - 2 * kPadY) / 1820.0);
        const QSizeF s = shownSize(page, f.zoom, 1.0);
        QCOMPARE(s.height(), 680.0);
        QVERIFY(qAbs(f.offset.x() - (1000 - s.width()) / 2) < 1e-9);
        QVERIFY(qAbs(f.offset.y() - 73.0) < 1e-9);
        // На экране 150%: 100% — это по-прежнему точка страницы в точку экрана
        QCOMPARE(shownSize(page, 1.0, 1.5).width(), 1280 / 1.5);
        // Приближение к месту под мышью: это место страницы остаётся под мышью
        const QPointF mouse(600, 300);
        const QPointF before = (mouse - f.offset) / f.zoom;
        const View z = zoomAbout(page, view, 1.0, f, 2.0, mouse);
        const QPointF after = (mouse - z.offset) / z.zoom;
        QVERIFY(qAbs(before.x() - after.x()) < 1e-6 && qAbs(before.y() - after.y()) < 1e-6);
        // Пределы масштаба: до 3200%
        QCOMPARE(zoomAbout(page, view, 1.0, f, 1000, mouse).zoom, kMaxZoom);
        QCOMPARE(zoomAbout(page, view, 1.0, f, 0.000001, mouse).zoom, kMinZoom);
        // Шаг колеса ×1,2 туда и обратно возвращает тот же вид
        const View a = zoomAbout(page, view, 1.0, z, z.zoom * kWheelStep, mouse);
        const View b = zoomAbout(page, view, 1.0, a, a.zoom / kWheelStep, mouse);
        QVERIFY(qAbs(b.zoom - z.zoom) < 1e-9 && qAbs(b.offset.x() - z.offset.x()) < 1e-6);
        // Страницу нельзя утащить за край дальше поля
        const View far = pan(page, view, 1.0, z, QPointF(100000, 100000));
        QCOMPARE(far.offset, QPointF(kPadX, kPadX));
        const View far2 = pan(page, view, 1.0, z, QPointF(-100000, -100000));
        QCOMPARE(far2.offset.x(), 1000 - 2560 - kPadX);
        // Маленькая страница всегда по центру
        const View small = pan(QSizeF(100, 100), view, 1.0, {1.0, QPointF(5, 5)}, QPointF(300, 300));
        QCOMPARE(small.offset, QPointF(450, 363));
    }

    void project() {
        QTemporaryDir dir;
        const QString pdir = dir.filePath("Проекты/abc");
        {
            Project p;
            QString err;
            QVERIFY2(p.open(pdir, &err), qPrintable(err));
            QCOMPARE(p.meta("schema").toInt(), Project::kSchema);
            QCOMPARE(p.meta("page", 3).toInt(), 3);
            QVERIFY(p.setMetaMany({{"page", 7}, {"step", 2}, {"имя", QString("Дождь")}}));
            QVERIFY(p.setPages({{"1.png", 10, 111}, {"2.png", 20, 222}}));
            QVERIFY(p.setPages({{"1.png", 10, 111}, {"2.png", 20, 222}, {"10.png", 30, 333}})); // перезапись целиком
        }
        Project p;
        QVERIFY(p.open(pdir));   // открывается с того же места
        QCOMPARE(p.meta("page").toInt(), 7);
        QCOMPARE(p.meta("step").toInt(), 2);
        QCOMPARE(p.meta("имя").toString(), QString("Дождь"));
        QCOMPARE(p.pages().size(), 3);
        QCOMPARE(p.pages()[2].file, QString("10.png"));
        QCOMPARE(p.pages()[2].mtimeMs, 333);
        // Проект из более новой версии не портим и не открываем
        QVERIFY(p.setMeta("schema", Project::kSchema + 1));
        p.close();
        Project newer;
        QString err;
        QVERIFY(!newer.open(pdir, &err));
        QVERIFY(err.contains("более новой"));
    }

    // Фразы главы: запись и чтение без потерь; проект прошлой версии (схема 3) дополняется таблицами фраз
    void projectPhrases() {
        QTemporaryDir dir;
        const QString pdir = dir.filePath("Проекты/ph");
        QList<Project::Phrase> list;
        Project::Phrase a;
        a.n = 1; a.pid = "p1"; a.ord = 0; a.x = 10; a.y = 20; a.w = 300; a.h = 80; a.cls = "text_bubble"; a.kind = "dialog";
        a.en = "HEY! WHERE ARE YOU GOING?!"; a.orient = "h"; a.simple = true; a.score = 0.98; a.det = 0.91;
        a.ru = "ЭЙ! ТЫ КУДА\nСОБРАЛСЯ?!";
        Project::Phrase b = a;
        b.n = 7; b.ord = 1; b.kind = "sfx"; b.en = "BOOM!"; b.orient = "stack"; b.simple = false; b.manual = true; b.cls = "text_free";
        b.ru = "-";
        Project::Phrase c = a;
        c.n = 9; c.ord = 2; c.ru.clear();
        list << a << b << c;
        const QList<Project::Searched> seen{{"p1", 1234, 5678}, {"p2", 0, 0}};
        {
            Project p;
            QVERIFY(p.open(pdir));
            QVERIFY(p.phrases().isEmpty());
            QVERIFY(p.setFound(list, seen));
        }
        {
            Project p;
            QVERIFY(p.open(pdir));
            QCOMPARE(p.phrases(), list);
            QCOMPARE(p.searched(), seen);
            QVERIFY(p.setFound({b}, {}));   // заменяет всё
            QCOMPARE(p.phrases().size(), 1);
            QCOMPARE(p.phrases()[0].n, 7);
            QVERIFY(p.searched().isEmpty());
        }
        // проект схемы 3 без таблиц фраз открывается и дополняется
        const QString old = dir.filePath("Проекты/old");
        {
            Project p;
            QVERIFY(p.open(old));
            QVERIFY(p.setMeta("schema", 3));
        }
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "drop");
            db.setDatabaseName(old + "/project.sqlite");
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("DROP TABLE phrases"));
            QVERIFY(q.exec("DROP TABLE searched"));
            db.close();
        }
        QSqlDatabase::removeDatabase("drop");
        Project p;
        QVERIFY(p.open(old));
        QCOMPARE(p.meta("schema").toInt(), Project::kSchema);
        QVERIFY(p.setFound(list, seen));
        QCOMPARE(p.phrases(), list);
        p.close();

        // проект схемы 4 (фразы без перевода) открывается, фразы на месте, перевод пустой
        const QString v4 = dir.filePath("Проекты/v4");
        {
            Project q4;
            QVERIFY(q4.open(v4));
            QVERIFY(q4.setMeta("schema", 4));
        }
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "v4");
            db.setDatabaseName(v4 + "/project.sqlite");
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("DROP TABLE phrases"));
            QVERIFY(q.exec("CREATE TABLE phrases (n INTEGER PRIMARY KEY, pid TEXT NOT NULL, ord INTEGER, x INTEGER, y INTEGER, "
                           "w INTEGER, h INTEGER, cls TEXT, kind TEXT, en TEXT, orient TEXT, simple INTEGER, manual INTEGER, score REAL, det REAL)"));
            QVERIFY(q.exec("INSERT INTO phrases VALUES(5, 'p1', 0, 1, 2, 3, 4, 'text_bubble', 'dialog', 'HI', 'h', 1, 0, 0.5, 0.6)"));
            db.close();
        }
        QSqlDatabase::removeDatabase("v4");
        Project q4;
        QVERIFY(q4.open(v4));
        QCOMPARE(q4.meta("schema").toInt(), Project::kSchema);
        QCOMPARE(q4.phrases().size(), 1);
        QCOMPARE(q4.phrases()[0].n, 5);
        QCOMPARE(q4.phrases()[0].en, QString("HI"));
        QVERIFY(q4.phrases()[0].ru.isEmpty());
        QVERIFY(q4.setFound(list, seen));
        QCOMPARE(q4.phrases(), list);
    }

    void movedChapter() {
        using namespace Fingerprint;
        QTemporaryDir dir;
        auto put = [&](const QString &rel, const QByteArray &data) {
            const QString p = dir.filePath(rel);
            QDir().mkpath(QFileInfo(p).absolutePath());
            QFile f(p);
            f.open(QIODevice::WriteOnly);
            f.write(data);
            return p;
        };
        // Старая глава: 4 страницы. Её отпечатки — как их запомнил проект.
        QList<Print> old;
        QStringList moved;
        for (int i = 0; i < 4; ++i) {
            const QByteArray data = QByteArray(1000 + i, char('a' + i));
            old << Print{data.size(), QCryptographicHash::hash(data, QCryptographicHash::Sha1)};
            moved << put(QString("Архив/Крыша/стр %1.png").arg(i), data); // имена другие — узнаём по содержимому
        }
        QCOMPARE(fileHash(moved[0]), old[0].hash);
        int reads = 0;
        auto counting = [&](const QString &p) { ++reads; return fileHash(p); };

        // Все страницы на месте
        Match m = findMoved(moved, {{"глава-9", old}}, counting);
        QCOMPARE(m.id, QString("глава-9"));
        QCOMPARE(m.matched, 4);
        QCOMPARE(m.total, 4);
        QCOMPARE(reads, 4); // каждый файл прочитан один раз

        // Совсем другая папка: размеры не те — содержимое не читается вовсе
        reads = 0;
        const QStringList other{put("Новая/1.png", QByteArray(50, 'x')), put("Новая/2.png", QByteArray(60, 'y'))};
        QVERIFY(!findMoved(other, {{"глава-9", old}}, counting).found());
        QCOMPARE(reads, 0);

        // Размер тот же, содержимое другое — не она
        const QStringList fake{put("Подделка/1.png", QByteArray(1000, 'z')), put("Подделка/2.png", QByteArray(1001, 'z')),
                               put("Подделка/3.png", QByteArray(1002, 'z'))};
        QVERIFY(!findMoved(fake, {{"глава-9", old}}).found());

        // Только полное совпадение: не хватает хотя бы одной страницы — не спрашиваем; лишний файл не мешает
        QVERIFY(!findMoved({moved[0], moved[1], moved[3], other[0]}, {{"глава-9", old}}).found());
        m = findMoved(moved + other, {{"глава-9", old}});
        QCOMPARE(m.matched, 4);
        QCOMPARE(m.total, 4);
        QVERIFY(enough(11, 11) && !enough(10, 11) && !enough(1, 2) && !enough(0, 0));

        // Одинаковые страницы не считаются дважды
        QList<Print> twins{old[0], old[0]};
        QVERIFY(!findMoved({moved[0]}, {{"близнецы", twins}}).found());

        // Из двух пропавших глав подходит только та, что совпала целиком
        QList<Print> partial{old[0], old[1], Print{7, "нет"}, Print{8, "нет"}};
        m = findMoved(moved, {{"частично", partial}, {"глава-9", old}});
        QCOMPARE(m.id, QString("глава-9"));
        // Глава без посчитанных отпечатков не подходит никому
        QVERIFY(!findMoved(moved, {{"пустая", {Print{1000, {}}, Print{1001, {}}}}}).found());

        // Отпечатки переживают закрытие проекта
        const QString pdir = dir.filePath("Проекты/g9");
        {
            Project p;
            QVERIFY(p.open(pdir));
            QVERIFY(p.setPages({{"1.png", old[0].size, 1, old[0].hash}, {"2.png", old[1].size, 2, {}}}));
        }
        {
            Project p;
            QVERIFY(p.open(pdir));
            QVERIFY(p.setMeta("folder", "D:/Комиксы/Глава 9"));
        }
        QCOMPARE(ofProject(pdir).folder, QString("D:/Комиксы/Глава 9"));
        QVERIFY(samePath("D:/Комиксы/Глава 9/", "D:/Комиксы//Глава 9"));
        const QList<Print> back = ofProject(pdir).pages;
        QCOMPARE(back.size(), 2);
        QCOMPARE(back[0], old[0]);
        QVERIFY(back[1].hash.isEmpty());
        // «Начать заново»: от проекта отказались
        QVERIFY(!ofProject(pdir).detached);
        QVERIFY(detach(pdir));
        QVERIFY(ofProject(pdir).detached);
        QVERIFY(!detach(dir.filePath("Проекты/нет такого")));
        QVERIFY(ofProject(dir.filePath("Проекты/нет такого")).pages.isEmpty());
        QVERIFY(!QFileInfo::exists(dir.filePath("Проекты/нет такого"))); // чтение ничего не создаёт
    }

    void thumbs() {
        QTemporaryDir dir;
        Paths::init(dir.path());
        QImage img(800, 1200, QImage::Format_RGB32);
        img.fill(Qt::red);
        const QString page = dir.filePath("p.png");
        QVERIFY(img.save(page));
        const qint64 mt = QFileInfo(page).lastModified().toMSecsSinceEpoch();
        const QImage t = Thumbs::load(page, mt, 300);
        QCOMPARE(t.size(), QSize(200, 300));
        QVERIFY(QFile::exists(Thumbs::cacheFile(page, mt, 300)));
        QFile::remove(page); // папка пропала — миниатюра берётся из запомненного
        QCOMPARE(Thumbs::load(page, mt, 300).size(), QSize(200, 300));
        QVERIFY(Thumbs::load(dir.filePath("none.png"), 1, 300).isNull());
    }
    // Масштаб Windows 125/150/175%: страница и её рамка ложатся на целые точки экрана
    void pixelSnap() {
        // сдвиг — целое число точек, половинки округляются одинаково и без дрожания от погрешности
        QCOMPARE(ViewMath::snapOffset(-357.2, 1.25), -446.0);
        QCOMPARE(ViewMath::snapOffset(-357.2 - 1e-12, 1.25), -446.0);
        QCOMPARE(ViewMath::snapOffset(-357.2 + 1e-12, 1.25), -446.0);
        // окно делится нацело — растяжение ровно как масштаб экрана; не делится — чуть другое
        QCOMPARE(ViewMath::axisScale(1920, 1.25), 1.25);
        QCOMPARE(ViewMath::axisScale(1921, 1.25), 1921.0 / 1537.0);
        QCOMPARE(ViewMath::axisScale(2560, 1.5), 2560.0 / 1707.0);
        QCOMPARE(ViewMath::axisScale(0, 1.5), 1.5);
        for (double k : {1.0, 1.25, 1.5, 1.75, 2.0, 1921.0 / 1537.0, 2560.0 / 1707.0, 3840.0 / 2194.0}) {
            const double o = ViewMath::snapOffset(123.456, k);
            QCOMPARE(o, std::round(o));
            for (const QRectF &r : {QRectF(136.8, 44, 1291.3, 741.6), QRectF(0, 44, 1536, 741.6), QRectF(0.4, 0.4, 10.1, 10.1), QRectF(137, 44.5, 900.25, 600)}) {
                const ViewMath::Snapped in = ViewMath::snapToPixels(r.topLeft(), r.size(), k, k);
                const double x0 = (r.x() + in.x) * k, y0 = (r.y() + in.y) * k;
                // начало — на целой точке экрана
                QVERIFY(qAbs(x0 - std::round(x0)) < 1e-6 && qAbs(y0 - std::round(y0)) < 1e-6);
                // рамка не выходит за исходную и теряет меньше точки экрана с каждой стороны
                QVERIFY(in.x >= -1e-9 && in.y >= -1e-9);
                QVERIFY(in.x + in.widthPx / k <= r.width() + 1e-6 && in.y + in.heightPx / k <= r.height() + 1e-6);
                QVERIFY(r.width() * k - in.widthPx < 2.0 && r.height() * k - in.heightPx < 2.0);
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
