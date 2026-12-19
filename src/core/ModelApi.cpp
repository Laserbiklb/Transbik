#include "ModelApi.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QEventLoop>
#include <QTimer>
#include <QUrl>
#ifdef _WIN32
#include <windows.h>
#include <dpapi.h>
#endif

QString ModelApi::systemPrompt() {
    return QStringLiteral(
        "Ты профессиональный переводчик комиксов с английского на русский.\n"
        "Тебе дают пронумерованные фразы со страниц комикса. Переведи каждую.\n"
        "\n"
        "Правила:\n"
        "1. Пиши живым разговорным русским, как в хорошем переводе комиксов, а не дословно. Тон, грубость, сленг и мат передавай как в оригинале, ничего не смягчай и не пропускай.\n"
        "2. Перевод должен быть примерно той же длины, что и оригинал: он должен поместиться на то же место.\n"
        "3. Строки с пометкой [ЗВУК] — звуковые эффекты. Дай короткий русский звук (например BOOM → БУМ, AHH → АХХ).\n"
        "4. Имена и прозвища пиши одинаково во всех фразах. Фразы на одной странице идут подряд — это один разговор, учитывай соседние реплики.\n"
        "5. Текст распознан автоматически и может содержать ошибки — восстанавливай смысл по контексту.\n"
        "6. Если под номером мусор распознавания, а не текст, — напиши вместо перевода один дефис: -\n"
        "\n"
        "Формат ответа — строго список «номер. перевод», по одной строке на каждый номер из запроса, с теми же номерами.\n"
        "Без пояснений, без оригинала, без заголовков страниц, без пометки [ЗВУК], без кавычек вокруг перевода.");
}

QString ModelApi::base(const QString &url) {
    QString u = url.trimmed();
    if (u.isEmpty())
        u = QString::fromLatin1(kDefaultUrl);
    while (u.endsWith(QLatin1Char('/')))
        u.chop(1);
    static const QRegularExpression scheme(QStringLiteral("^https?://"));
    if (!scheme.match(u).hasMatch())
        u.prepend(QStringLiteral("http://"));
    for (const QString &tail : {QStringLiteral("/chat/completions"), QStringLiteral("/models")})
        if (u.endsWith(tail))
            u.chop(tail.size());
    static const QRegularExpression ver(QStringLiteral("/v\\d+$"));
    if (!ver.match(u).hasMatch() && !u.endsWith(QLatin1String("/api")))
        u += QStringLiteral("/v1");
    return u;
}

QString ModelApi::serviceName(const QString &url) {
    const QUrl u(base(url));
    const QString host = u.host().toLower();
    const bool local = host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1");
    if (local && u.port() == 1234)
        return QStringLiteral("LM Studio");
    if (local && u.port() == 11434)
        return QStringLiteral("Ollama");
    if (host.endsWith(QLatin1String("openrouter.ai")))
        return QStringLiteral("OpenRouter");
    return host.isEmpty() ? QStringLiteral("Модель") : host;
}

QString ModelApi::stripThink(const QString &text) {
    QString t = text;
    static const QRegularExpression full(QStringLiteral("<think>.*?</think>"), QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression head(QStringLiteral("^.*?</think>"), QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    t.remove(full);
    t.remove(head);
    return t.trimmed();
}

QHash<int, QString> ModelApi::numbered(const QString &text, const QSet<int> &want) {
    QHash<int, QString> out;
    static const QRegularExpression line(QStringLiteral(R"(^\s*(?:[-*•]\s*)?\**(\d{1,5})\**\s*[.):\-—]\s*(.*)$)"));
    for (const QString &raw : text.split(QLatin1Char('\n'))) {
        // как в старом: line.strip().strip("`")
        QString l = raw.trimmed();
        while (l.startsWith(QLatin1Char('`')))
            l.remove(0, 1);
        while (l.endsWith(QLatin1Char('`')))
            l.chop(1);
        const auto m = line.match(l);
        if (!m.hasMatch())
            continue;
        const int n = m.captured(1).toInt();
        const QString t = m.captured(2).trimmed();
        if (want.contains(n) && !out.contains(n) && !t.isEmpty())
            out.insert(n, t);
    }
    return out;
}

QString ModelApi::clean(const QString &in) {
    static const QRegularExpression tag(QStringLiteral(R"(^\[(ЗВУК|SFX|звук)\]\s*)"));
    QString t = in;
    t.remove(tag);
    t = t.trimmed();
    while (t.startsWith(QLatin1Char('*')))
        t.remove(0, 1);
    while (t.endsWith(QLatin1Char('*')))
        t.chop(1);
    t = t.trimmed();
    static const QString open = QStringLiteral("«\"“"), close = QStringLiteral("»\"”");
    if (t.size() >= 2 && open.contains(t.front()) && close.contains(t.back()) && t.count(t.front()) == 1)
        t = t.mid(1, t.size() - 2).trimmed();
    if (t.isEmpty() || t == QStringLiteral("-") || t == QStringLiteral("—") || t == QStringLiteral("–"))
        t = QStringLiteral("-");
    return t;
}

QList<QList<ModelApi::Page>> ModelApi::batches(const QList<Page> &pages, int size) {
    QList<QList<Page>> out;
    QList<Page> cur;
    int n = 0;
    for (const Page &p : pages) {
        if (p.phrases.isEmpty())
            continue;
        if (!cur.isEmpty() && n + p.phrases.size() > size) {
            out << cur;
            cur.clear();
            n = 0;
        }
        cur << p;
        n += int(p.phrases.size());
    }
    if (!cur.isEmpty())
        out << cur;
    return out;
}

QString ModelApi::userText(const QList<Page> &batch) {
    QStringList lines;
    for (const Page &p : batch) {
        lines << QStringLiteral("=== Страница %1 ===").arg(p.number);
        for (const Project::Phrase &f : p.phrases)
            lines << QStringLiteral("%1. %2%3").arg(f.n).arg(f.kind == QLatin1String("sfx") ? QStringLiteral("[ЗВУК] ") : QString(), f.en);
        lines << QString();
    }
    return lines.join(QLatin1Char('\n')).trimmed();
}

int ModelApi::maxTokens(int lines) { return qMin(12000, 2500 + 120 * lines); }

bool ModelApi::looping(const QString &text) {
    if (text.size() < 1500)
        return false;
    QString s = text.simplified();         // переносы и лишние пробелы между повторами не мешают
    const QString tail = s.right(200);
    return s.count(tail) >= 3;
}

// ---------------------------------------------------------------- запросы

ModelClient::ModelClient(QObject *parent) : QObject(parent) {}

QNetworkReply *ModelClient::send(const ModelApi::Config &cfg, const QString &path, const QByteArray *body, int timeoutMs) {
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QNetworkRequest req{QUrl(path.startsWith(QLatin1String("http")) ? path : ModelApi::base(cfg.url) + path)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Transbik"));
    if (!cfg.key.trimmed().isEmpty())
        req.setRawHeader("Authorization", "Bearer " + cfg.key.trimmed().toUtf8());
    req.setTransferTimeout(timeoutMs);
    return body ? m_net->post(req, *body) : m_net->get(req);
}

QString ModelClient::errorText(QNetworkReply *r, const ModelApi::Config &cfg, const QByteArray &data) const {
    const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (code > 0 && code != 200) {
        QString txt = QString::fromUtf8(data.left(400));
        const QJsonObject j = QJsonDocument::fromJson(data).object();
        const QJsonValue e = j.value(QLatin1String("error"));
        if (e.isObject())
            txt = e.toObject().value(QLatin1String("message")).toString(txt);
        else if (e.isString())
            txt = e.toString();
        if (code == 401 || code == 403)
            return QStringLiteral("Сервис не принял ключ (ошибка %1). Проверь ключ в настройках. %2").arg(code).arg(txt).trimmed();
        return QStringLiteral("Модель ответила ошибкой %1: %2").arg(code).arg(txt).trimmed();
    }
    const QString host = QUrl(ModelApi::base(cfg.url)).host();
    const bool local = host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost");
    const QString hint = local ? QStringLiteral("Открой LM Studio, загрузи модель и включи сервер: вкладка Developer → Start server.")
                               : QStringLiteral("Проверь адрес и интернет.");
    return QStringLiteral("Нет связи с моделью по адресу %1. %2 (%3)").arg(ModelApi::base(cfg.url), hint, r->errorString());
}

void ModelClient::check(const ModelApi::Config &cfg) {
    stop();
    QNetworkReply *r = send(cfg, QStringLiteral("/models"), nullptr, 15000);
    m_reply = r;
    connect(r, &QNetworkReply::finished, this, [this, r, cfg] {
        r->deleteLater();
        if (m_reply == r)
            m_reply = nullptr;
        if (r->property("stopped").toBool())
            return;   // остановили — молча
        const QByteArray data = r->readAll();
        if (r->error() != QNetworkReply::NoError || r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            emit checked(false, {}, {}, false, errorText(r, cfg, data));
            return;
        }
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(data, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
            emit checked(false, {}, {}, false, QStringLiteral("По этому адресу отвечает не модель (ответ не разобрать). Проверь адрес в настройках."));
            return;
        }
        QStringList models;
        for (const QJsonValue &m : doc.object().value(QLatin1String("data")).toArray())
            if (const QString id = m.toObject().value(QLatin1String("id")).toString(); !id.isEmpty())
                models << id;
        // LM Studio знает, какие модели загружены в память: /api/v0/models (state: loaded)
        QString root = ModelApi::base(cfg.url);
        static const QRegularExpression ver(QStringLiteral("/v\\d+$"));
        root.remove(ver);
        QNetworkReply *r2 = send(cfg, root + QStringLiteral("/api/v0/models"), nullptr, 5000);
        m_reply = r2;
        connect(r2, &QNetworkReply::finished, this, [this, r2, models] {
            r2->deleteLater();
            if (m_reply == r2)
                m_reply = nullptr;
            QStringList loaded;
            bool lm = false;
            if (r2->error() == QNetworkReply::NoError && r2->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
                lm = true;
                for (const QJsonValue &m : QJsonDocument::fromJson(r2->readAll()).object().value(QLatin1String("data")).toArray()) {
                    const QJsonObject o = m.toObject();
                    if (o.value(QLatin1String("state")).toString() == QLatin1String("loaded") && o.value(QLatin1String("type")).toString() != QLatin1String("embeddings"))
                        loaded << o.value(QLatin1String("id")).toString();
                }
            }
            emit checked(true, models, loaded, lm, {});
        });
    });
}

void ModelClient::ask(const ModelApi::Config &cfg, const QString &user, int lines) {
    stop();
    // ответ — по частям (stream): видно, если модель пошла по кругу, и её можно оборвать сразу, а не через час
    QJsonObject body{{"messages", QJsonArray{QJsonObject{{"role", "system"}, {"content", cfg.system.isEmpty() ? ModelApi::systemPrompt() : cfg.system}},
                                             QJsonObject{{"role", "user"}, {"content", user}}}},
                     {"temperature", 0.3},
                     {"max_tokens", ModelApi::maxTokens(lines)},   // с запасом: «думающие» модели тратят часть ответа на рассуждения
                     {"stream", true}};
    if (!cfg.model.trimmed().isEmpty())
        body.insert(QStringLiteral("model"), cfg.model.trimmed());
    const QByteArray data = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QNetworkReply *r = send(cfg, QStringLiteral("/chat/completions"), &data, m_timeoutMs);
    m_reply = r;
    struct Stream {
        QByteArray raw, line;      // всё пришедшее (ответ целиком — у сервисов без stream) и недочитанная строка
        QString content, thinking; // текст ответа и рассуждения
        bool sse = false;
        qsizetype checked = 0;     // на какой длине последний раз искали повторы
    };
    auto st = std::make_shared<Stream>();
    connect(r, &QNetworkReply::readyRead, this, [this, r, st] {
        if (r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
            return;                // ошибку разберём в конце целиком
        const QByteArray chunk = r->readAll();
        st->raw += chunk;
        if (!st->sse && st->raw.trimmed().startsWith("data:"))
            st->sse = true;
        if (!st->sse)
            return;
        st->line += chunk;
        qsizetype nl;
        while ((nl = st->line.indexOf('\n')) >= 0) {
            const QByteArray l = st->line.left(nl).trimmed();
            st->line.remove(0, nl + 1);
            if (!l.startsWith("data:"))
                continue;
            const QByteArray payload = l.mid(5).trimmed();
            if (payload == "[DONE]")
                continue;
            const QJsonObject delta = QJsonDocument::fromJson(payload).object().value(QLatin1String("choices")).toArray()
                                          .at(0).toObject().value(QLatin1String("delta")).toObject();
            st->content += delta.value(QLatin1String("content")).toString();
            // рассуждения: LM Studio — reasoning_content, другие сервисы — reasoning
            st->thinking += delta.value(QLatin1String("reasoning_content")).toString() + delta.value(QLatin1String("reasoning")).toString();
        }
        // рассуждения и ответ — по отдельности: хвост одного не должен заслонять повторы в другом
        const qsizetype size = st->thinking.size() + st->content.size();
        if (size - st->checked >= 1500) {
            st->checked = size;
            if (ModelApi::looping(st->thinking) || ModelApi::looping(st->content)) {
                r->setProperty("looped", true);
                r->abort();
            }
        }
    });
    connect(r, &QNetworkReply::finished, this, [this, r, cfg, st] {
        r->deleteLater();
        if (m_reply == r)
            m_reply = nullptr;
        if (r->property("stopped").toBool())
            return;   // «Стоп»
        if (r->property("looped").toBool()) {
            emit answered(false, {}, QStringLiteral("Модель зациклилась: повторяет в рассуждениях одно и то же. Возьми другую модель "
                                                    "или выключи рассуждения (thinking) у этой модели в LM Studio."));
            return;
        }
        const QByteArray data = st->raw + r->readAll();
        if (r->error() != QNetworkReply::NoError || r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            emit answered(false, {}, errorText(r, cfg, data));
            return;
        }
        if (st->sse) {
            if (st->content.trimmed().isEmpty()) {
                emit answered(false, {}, QStringLiteral("Модель вернула пустой ответ."));
                return;
            }
            emit answered(true, ModelApi::stripThink(st->content), {});
            return;
        }
        // сервис ответил целиком (stream не понял)
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(data, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
            emit answered(false, {}, QStringLiteral("По этому адресу отвечает не модель (ответ не разобрать). Проверь адрес в настройках."));
            return;
        }
        const QJsonArray choices = doc.object().value(QLatin1String("choices")).toArray();
        if (choices.isEmpty()) {
            emit answered(false, {}, QStringLiteral("Модель вернула пустой ответ."));
            return;
        }
        const QJsonValue content = choices.first().toObject().value(QLatin1String("message")).toObject().value(QLatin1String("content"));
        QString text;
        if (content.isArray()) {   // некоторые сервисы отдают ответ кусками
            for (const QJsonValue &p : content.toArray())
                text += p.isObject() ? p.toObject().value(QLatin1String("text")).toString() : p.toString();
        } else {
            text = content.toString();
        }
        emit answered(true, ModelApi::stripThink(text), {});
    });
}

void ModelClient::stop() {
    if (m_reply) {
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        r->setProperty("stopped", true);
        r->abort();
    }
}

// ---------------------------------------------------------------- ключ

QString Secret::protect(const QString &plain) {
    if (plain.isEmpty())
        return {};
#ifdef _WIN32
    const QByteArray in = plain.toUtf8();
    DATA_BLOB src{DWORD(in.size()), reinterpret_cast<BYTE *>(const_cast<char *>(in.constData()))}, dst{};
    if (CryptProtectData(&src, L"Transbik", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst)) {
        const QByteArray out(reinterpret_cast<const char *>(dst.pbData), int(dst.cbData));
        LocalFree(dst.pbData);
        return QStringLiteral("dpapi:") + QString::fromLatin1(out.toBase64());
    }
    return {};
#else
    // вне Windows (сборка для проверок) шифровать нечем — только чтобы ключ не лежал совсем открыто
    return QStringLiteral("b64:") + QString::fromLatin1(plain.toUtf8().toBase64());
#endif
}

QString Secret::unprotect(const QString &stored) {
    if (stored.startsWith(QLatin1String("b64:")))
        return QString::fromUtf8(QByteArray::fromBase64(stored.mid(4).toLatin1()));
#ifdef _WIN32
    if (stored.startsWith(QLatin1String("dpapi:"))) {
        const QByteArray in = QByteArray::fromBase64(stored.mid(6).toLatin1());
        DATA_BLOB src{DWORD(in.size()), reinterpret_cast<BYTE *>(const_cast<char *>(in.constData()))}, dst{};
        if (CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst)) {
            const QString out = QString::fromUtf8(reinterpret_cast<const char *>(dst.pbData), int(dst.cbData));
            LocalFree(dst.pbData);
            return out;
        }
    }
#endif
    return {};
}

// ---------------------------------------------------------------- выгрузка модели из LM Studio перед Qwen

QStringList ModelApi::unloadLmStudio(const Config &cfg) {
    QString root = base(cfg.url);
    static const QRegularExpression ver(QStringLiteral("/v\\d+$"));
    root.remove(ver);
    QNetworkAccessManager nam;
    auto call = [&](const QString &path, const QByteArray *body, QByteArray *out) {
        QNetworkRequest rq{QUrl(root + path)};
        rq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        if (!cfg.key.isEmpty())
            rq.setRawHeader("Authorization", "Bearer " + cfg.key.toUtf8());
        rq.setTransferTimeout(body ? 30000 : 3000);
        QNetworkReply *r = body ? nam.post(rq, *body) : nam.get(rq);
        QEventLoop loop;
        QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        const bool ok = r->error() == QNetworkReply::NoError && r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() / 100 == 2;
        if (out)
            *out = r->readAll();
        r->deleteLater();
        return ok;
    };
    QByteArray data;
    if (!call(QStringLiteral("/api/v1/models"), nullptr, &data))
        return {};
    QStringList out;
    for (const QJsonValue &m : QJsonDocument::fromJson(data).object().value(QLatin1String("models")).toArray()) {
        const QJsonObject o = m.toObject();
        if (o.value(QLatin1String("type")).toString() == QLatin1String("embedding"))
            continue;      // маленькие, Qwen не мешают
        for (const QJsonValue &in : o.value(QLatin1String("loaded_instances")).toArray()) {
            const QString id = in.toObject().value(QLatin1String("id")).toString();
            const QByteArray body = QJsonDocument(QJsonObject{{"instance_id", id}}).toJson(QJsonDocument::Compact);
            if (!id.isEmpty() && call(QStringLiteral("/api/v1/models/unload"), &body, nullptr))
                out << id;
        }
    }
    return out;
}
