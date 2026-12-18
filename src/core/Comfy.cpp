#include "Comfy.h"
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <memory>

namespace Comfy {

Settings::Settings()
    : prompt(QStringLiteral(
          "Remove all lettering from <image1>: dialogue, captions and sound effects written in letters "
          "(for example HOOMPH, BOOM, BANG, WHAM) — including large, stylized, outlined, colored, rotated or "
          "vertical letters drawn over the artwork. Restore the artwork underneath those letters naturally. "
          "Every speech bubble, thought bubble and caption box must stay: keep its shape, outline and fill color "
          "exactly, even if its color is close to the background — only the letters inside disappear, leaving "
          "the bubble empty. Keep drawn marks that are not letters: emotion marks, shock lines, squiggles, sweat "
          "drops, motion lines. Keep everything else exactly the same: characters, faces, line art, colors, "
          "shading, panel borders and composition. Do not add anything new.")),
      negative(QStringLiteral(
          "text, letters, words, numbers, captions, sound effects, sound effect lettering, leftover letters, "
          "watermark, signature, logo, missing speech bubbles, removed bubble outlines, removed emotion marks")) {}

namespace {
QJsonArray link(const char *id, int out) { return QJsonArray{QString::fromLatin1(id), out}; }
}

QJsonObject buildPrompt(const QString &folder, const QString &subfolder, const Settings &s, qint64 seed) {
    QJsonObject p;
    auto node = [&p](int id, const char *cls, const QJsonObject &inputs) {
        p[QString::number(id)] = QJsonObject{{"class_type", QString::fromLatin1(cls)}, {"inputs", inputs}};
    };
    node(1, "LoadImageFromFolderByIndex", {{"folder", folder}, {"index", 0}});
    if (s.unet.toLower().endsWith(QLatin1String(".gguf")))   // «Лёгкая» модель: сжатая GGUF, грузит узел ComfyUI-GGUF
        node(451, "UnetLoaderGGUF", {{"unet_name", s.unet}});
    else
        node(451, "UNETLoader", {{"unet_name", s.unet}, {"weight_dtype", "default"}});
    node(453, "CLIPLoader", {{"clip_name", s.clip}, {"type", "qwen_image"}, {"device", "default"}});
    node(454, "VAELoader", {{"vae_name", s.vae}});
    node(469, "QwenImage21Cache", {{"model", link("451", 0)}, {"device", "auto"}, {"dtype", "default"}});
    node(474, "TextEncodeQwenImage21", {{"clip", link("453", 0)}, {"vae", link("454", 0)}, {"images.image_1", link("1", 0)},
                                        {"prompt", s.prompt}, {"negative_prompt", s.negative}, {"resolution", s.resolution}});
    node(458, "KSampler", {{"model", link("469", 0)}, {"positive", link("474", 0)}, {"negative", link("474", 1)},
                           {"latent_image", link("474", 2)}, {"seed", seed}, {"steps", s.steps}, {"cfg", s.cfg},
                           {"sampler_name", s.sampler}, {"scheduler", s.scheduler}, {"denoise", 1.0}});
    node(457, "VAEDecode", {{"samples", link("458", 0)}, {"vae", link("454", 0)}});
    node(3, "GetImageSize", {{"image", link("1", 0)}});
    node(4, "ImageScale", {{"image", link("457", 0)}, {"upscale_method", "lanczos"}, {"width", link("3", 0)}, {"height", link("3", 1)},
                           {"crop", "disabled"}});
    node(52, "MatchSoftness", {{"original", link("1", 0)}, {"qwen_small", link("457", 0)}});
    node(51, "ColorMatchToOriginal", {{"original", link("52", 0)}, {"edited", link("4", 0)}, {"cell", s.cell}, {"max_shift", s.maxShift}});
    node(5, "ImageBlend", {{"image1", link("52", 0)}, {"image2", link("51", 0)}, {"blend_factor", 1.0}, {"blend_mode", "difference"}});
    node(6, "ImageBlend", {{"image1", link("51", 0)}, {"image2", link("52", 0)}, {"blend_factor", 1.0}, {"blend_mode", "difference"}});
    node(7, "ImageBlend", {{"image1", link("5", 0)}, {"image2", link("6", 0)}, {"blend_factor", 1.0}, {"blend_mode", "screen"}});
    node(8, "ImageToMask", {{"image", link("7", 0)}, {"channel", "red"}});
    node(9, "ImageToMask", {{"image", link("7", 0)}, {"channel", "green"}});
    node(10, "ImageToMask", {{"image", link("7", 0)}, {"channel", "blue"}});
    node(11, "MaskComposite", {{"destination", link("8", 0)}, {"source", link("9", 0)}, {"x", 0}, {"y", 0}, {"operation", "add"}});
    node(12, "MaskComposite", {{"destination", link("11", 0)}, {"source", link("10", 0)}, {"x", 0}, {"y", 0}, {"operation", "add"}});
    node(13, "ThresholdMask", {{"mask", link("12", 0)}, {"value", s.threshold}});
    node(14, "GrowMask", {{"mask", link("13", 0)}, {"expand", s.grow}, {"tapered_corners", true}});
    node(15, "MaskToImage", {{"mask", link("14", 0)}});
    node(16, "ImageBlur", {{"image", link("15", 0)}, {"blur_radius", s.blurRadius}, {"sigma", s.blurSigma}});
    node(17, "ImageToMask", {{"image", link("16", 0)}, {"channel", "red"}});
    node(19, "ImageCompositeMasked", {{"destination", link("1", 0)}, {"source", link("51", 0)}, {"x", 0}, {"y", 0}, {"resize_source", false},
                                      {"mask", link("17", 0)}});
    node(50, "SaveImageToFolder", {{"images", link("19", 0)}, {"folder", folder}, {"subfolder", subfolder}, {"filename", link("1", 1)}});
    return p;
}

QJsonObject patchExported(const QJsonObject &api, const QString &folder, const QString &subfolder, qint64 seed, int resolution,
                          QString *error) {
    QJsonObject out = api;
    bool load = false, save = false;
    for (auto it = out.begin(); it != out.end(); ++it) {
        if (!it.value().isObject())
            continue;
        QJsonObject n = it.value().toObject();
        const QString ct = n["class_type"].toString();
        QJsonObject ins = n["inputs"].toObject();
        if (ct == QLatin1String("LoadImageFromFolderByIndex")) {
            ins["folder"] = folder;
            ins["index"] = 0;
            load = true;
        } else if (ct == QLatin1String("SaveImageToFolder")) {
            ins["folder"] = folder;
            ins["subfolder"] = subfolder;
            save = true;
        } else if (ct == QLatin1String("KSampler") && !ins["seed"].isArray()) {
            ins["seed"] = seed;
        } else if (resolution > 0 && ct == QLatin1String("TextEncodeQwenImage21") && !ins["resolution"].isArray()) {
            ins["resolution"] = resolution;
        }
        n["inputs"] = ins;
        *it = n;
    }
    if (!(load && save)) {
        if (error)
            *error = QStringLiteral("В файле qwen_api.json нет узлов «Страницы из папки» и «Сохранить в папку». "
                                    "Экспортируй именно workflow «Чистка папки Qwen».");
        return {};
    }
    return out;
}

QString checkExported(const QByteArray &json, QJsonObject *api) {
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject())
        return QStringLiteral("Это не workflow ComfyUI: файл не читается.");
    const QJsonObject o = doc.object();
    // обычное сохранение ComfyUI (узлы и связи для холста), а нужен формат API
    if (o.contains(QStringLiteral("nodes")) && o.value(QStringLiteral("nodes")).isArray())
        return QStringLiteral("Это обычный workflow, а нужен формат API: в ComfyUI — меню Workflow → Export (API).");
    QString e;
    if (patchExported(o, QStringLiteral("x"), QStringLiteral("clean"), 1, 0, &e).isEmpty())
        return QStringLiteral("В этом workflow нет узлов «Страницы из папки» и «Сохранить в папку». Экспортируй именно workflow «Чистка папки Qwen».");
    if (api)
        *api = o;
    return {};
}

QString formatError(const QByteArray &body) {
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    const QString raw = QString::fromUtf8(body);
    if (pe.error != QJsonParseError::NoError || !doc.isObject())
        return raw.left(600);
    const QJsonObject d = doc.object();
    QStringList parts;
    const QJsonValue err = d["error"];
    if (err.isObject())
        parts << err.toObject()["message"].toVariant().toString();
    else if (!err.isNull() && !err.isUndefined() && !(err.isString() && err.toString().isEmpty()))
        parts << err.toVariant().toString();
    const QJsonObject ne = d["node_errors"].toObject();
    for (auto it = ne.begin(); it != ne.end(); ++it) {
        const QJsonObject o = it.value().toObject();
        const QString cls = o.contains("class_type") ? o["class_type"].toString() : QStringLiteral("?");
        for (const QJsonValue &e : o["errors"].toArray())
            parts << QStringLiteral("узел %1 (%2): %3 %4").arg(it.key(), cls, e.toObject()["message"].toVariant().toString(),
                                                              e.toObject()["details"].toVariant().toString());
    }
    QStringList kept;
    for (const QString &p : parts)
        if (!p.isEmpty())
            kept << p;
    const QString joined = kept.join(QStringLiteral("; ")).left(900);
    return joined.isEmpty() ? raw.left(600) : joined;
}

Step parseStep(const QString &text) {
    static const QRegularExpression re(QStringLiteral(R"((\d+)/(\d+) \[(?:(\d+):)?(\d+):(\d+)<(?:(?:(\d+):)?(\d+):(\d+)|\?))"));
    Step s;
    QRegularExpressionMatch last;
    for (auto it = re.globalMatch(text); it.hasNext();)
        last = it.next();
    if (!last.hasMatch())
        return s;
    const int step = last.captured(1).toInt(), total = last.captured(2).toInt();
    if (total <= 0 || step > total)
        return s;
    s.step = step;
    s.total = total;
    if (!last.captured(7).isEmpty())
        s.eta = last.captured(6).toInt() * 3600 + last.captured(7).toInt() * 60 + last.captured(8).toInt();
    return s;
}

// ---------------------------------------------------------------- запросы (в фоне, с ожиданием)

namespace {
struct Http {
    QNetworkAccessManager nam;
    QByteArray body;
    int status = 0;
    QString error;
    bool get(const QString &url, int timeoutMs) { return send(url, nullptr, timeoutMs); }
    bool post(const QString &url, const QByteArray &data, int timeoutMs) { return send(url, &data, timeoutMs); }
    bool send(const QString &url, const QByteArray *data, int timeoutMs) {
        QNetworkRequest rq{QUrl(url)};
        rq.setTransferTimeout(timeoutMs);
        rq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        QNetworkReply *r = data ? nam.post(rq, *data) : nam.get(rq);
        QEventLoop loop;
        QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        body = r->readAll();
        status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        error = r->error() == QNetworkReply::NoError ? QString() : r->errorString();
        const bool ok = r->error() == QNetworkReply::NoError;
        r->deleteLater();
        return ok;
    }
};

bool copyFresh(const QString &from, const QString &to) {
    QFile::remove(to);
    return QFile::copy(from, to);
}
}

bool alive(const QString &server) {
    Http h;
    return h.get(server + QStringLiteral("/system_stats"), 2000);
}

void interrupt(const QString &server) {
    Http h;
    h.post(server + QStringLiteral("/interrupt"), "{}", 5000);
}

void freeMemory(const QString &server) {
    Http h;
    h.post(server + QStringLiteral("/free"), R"({"unload_models":true,"free_memory":true})", 5000);
}

QString run(const Job &job, QString *error) {
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return QString();
    };
    const QFileInfo fi(job.image);
    const QString dir = QDir(job.work).filePath(fi.completeBaseName());
    QDir(dir).removeRecursively();
    if (!QDir().mkpath(dir) || !copyFresh(job.image, QDir(dir).filePath(fi.fileName())))
        return fail(QStringLiteral("Не создаётся папка задания для ComfyUI: %1").arg(QDir::toNativeSeparators(dir)));
    const QString out = QDir(dir).filePath(QStringLiteral("clean/") + fi.completeBaseName() + QStringLiteral(".png"));
    const qint64 seed = qint64(QRandomGenerator::global()->bounded(quint64(1) << 48)) + 1;
    QJsonObject prompt;
    if (!job.exported.isEmpty()) {
        QString e;
        prompt = patchExported(job.exported, dir, QStringLiteral("clean"), seed, job.settings.resolution, &e);
        if (prompt.isEmpty())
            return fail(e);
    } else {
        prompt = buildPrompt(dir, QStringLiteral("clean"), job.settings, seed);
    }
    Http h;
    const QByteArray data = QJsonDocument(QJsonObject{{"prompt", prompt}, {"client_id", "transbik"}}).toJson(QJsonDocument::Compact);
    // журнал ComfyUI: шаги этого задания — только то, что написано после отправки
    qint64 mark = QFileInfo(job.log).size();
    if (!h.post(job.server + QStringLiteral("/prompt"), data, 30000)) {
        if (h.status >= 400)
            return fail(QStringLiteral("ComfyUI не принял задание: ") + formatError(h.body));
        return fail(QStringLiteral("Нет связи с ComfyUI: %1").arg(h.error));
    }
    const QString pid = QJsonDocument::fromJson(h.body).object()["prompt_id"].toString();
    if (pid.isEmpty())
        return fail(QStringLiteral("ComfyUI не принял задание: ") + formatError(h.body));
    QElapsedTimer t;
    t.start();
    int fails = 0;
    for (;;) {
        // ждём 2 с, но «Стоп» — сразу
        for (int i = 0; i < 20; ++i) {
            if (job.cancel && job.cancel->load()) {
                interrupt(job.server);
                return fail(QStringLiteral("Остановлено"));
            }
            QThread::msleep(100);
        }
        Step st;
        if (!job.log.isEmpty()) {
            QFile lf(job.log);
            if (lf.open(QIODevice::ReadOnly) && lf.size() > mark) {
                lf.seek(std::max(mark, lf.size() - 6000));
                st = parseStep(QString::fromUtf8(lf.readAll()));
            }
        }
        if (job.tick)
            job.tick(t.elapsed() / 1000.0, st);
        if (!h.get(job.server + QStringLiteral("/history/") + pid, 10000)) {
            if (++fails > 30)
                return fail(QStringLiteral("ComfyUI перестал отвечать"));
            continue;
        }
        fails = 0;
        const QJsonObject all = QJsonDocument::fromJson(h.body).object();
        if (!all.contains(pid))
            continue;
        const QJsonObject rec = all[pid].toObject();
        const QJsonObject status = rec["status"].toObject();
        if (status["status_str"].toString() == QLatin1String("error")) {
            QString msg;
            for (const QJsonValue &m : status["messages"].toArray()) {
                const QJsonArray a = m.toArray();
                if (!a.isEmpty() && a[0].toString() == QLatin1String("execution_error")) {
                    const QJsonObject d = a[1].toObject();
                    msg = QStringLiteral("%1: %2").arg(d["node_type"].toString(), d["exception_message"].toString());
                }
            }
            return fail(QStringLiteral("Ошибка в ComfyUI: ") + (msg.isEmpty() ? QStringLiteral("смотри окно ComfyUI") : msg));
        }
        if (status["completed"].toBool() || (rec.contains("outputs") && !rec["outputs"].isNull())) {
            for (int i = 0; i < 10; ++i) {
                if (QFileInfo::exists(out))
                    return out;
                QThread::msleep(500);
            }
            return fail(QStringLiteral("ComfyUI закончил, но не сохранил картинку"));
        }
    }
}

}
