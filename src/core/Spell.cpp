#include "Spell.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrlQuery>
#include <QtConcurrent>
#include <hunspell.hxx>

namespace {
constexpr qint64 kRetryOnlineMs = 5 * 60 * 1000;    // без интернета — раз в 5 минут пробуем снова
constexpr int kKeep = 5000;                          // сколько проверенных текстов хранить
constexpr int kBatch = 15000;                        // знаков в одном запросе (бесплатный LanguageTool — до 20 КБ)

bool letter(QChar c) {
    const char16_t u = c.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= 0x0410 && u <= 0x044F) || u == 0x0401 || u == 0x0451;
}
bool cyrillic(QChar c) {
    const char16_t u = c.unicode();
    return (u >= 0x0410 && u <= 0x044F) || u == 0x0401 || u == 0x0451;
}

// Как LanguageTool называет вид ошибки → подпись по-русски
QString whatOf(const QString &issue, const QString &category) {
    if (category == QLatin1String("PUNCTUATION") || category == QLatin1String("TYPOGRAPHY"))
        return QStringLiteral("пунктуация");
    if (category == QLatin1String("GRAMMAR"))
        return QStringLiteral("грамматика");
    static const QHash<QString, QString> kinds = {
        {"misspelling", "орфография"}, {"typographical", "пунктуация"}, {"grammar", "грамматика"}, {"style", "стиль"},
        {"duplication", "повтор"},     {"whitespace", "пробелы"},       {"inconsistency", "согласованность"}};
    return kinds.value(issue, QStringLiteral("другое"));
}

QJsonObject toJson(const Spell::Error &e) {
    return {{"o", e.o}, {"l", e.l}, {"kind", e.kind}, {"what", e.what}, {"msg", e.msg}, {"fix", QJsonArray::fromStringList(e.fix)}};
}
Spell::Error fromJson(const QJsonObject &j) {
    Spell::Error e;
    e.o = j.value("o").toInt();
    e.l = j.value("l").toInt();
    e.kind = j.value("kind").toString();
    e.what = j.value("what").toString();
    e.msg = j.value("msg").toString();
    for (const QJsonValue &v : j.value("fix").toArray())
        e.fix << v.toString();
    return e;
}
} // namespace

// ---------------------------------------------------------------- чистые функции

QString Spell::cleanMarks(const QString &text, QList<int> *pos) {
    // пометки оформления в тексте перевода — их проверять не нужно (как в старом Transbik)
    static const QRegularExpression mark(QStringLiteral(R"(\*\*|//|__|\{s\}|\{/s\}|\{#[0-9a-fA-F]{6}\}|\{/\}|\{=[^{}]{1,40}\}|\{/=\})"));
    QString out;
    out.reserve(text.size());
    if (pos)
        pos->clear();
    int i = 0;
    auto copy = [&](int to) {
        for (int k = i; k < to; ++k) {
            out += text[k];
            if (pos)
                *pos << k;
        }
    };
    for (auto it = mark.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        copy(int(m.capturedStart()));
        i = int(m.capturedEnd());
    }
    copy(int(text.size()));
    if (pos)
        *pos << int(text.size());
    return out;
}

bool Spell::stretched(const QString &word) {
    const QString w = word.toLower();
    // одна буква три раза подряд
    for (int i = 2; i < w.size(); ++i)
        if (letter(w[i]) && w[i] == w[i - 1] && w[i] == w[i - 2])
            return true;
    QStringList parts = w.split(QLatin1Char('-'), Qt::SkipEmptyParts);
    if (parts.size() < 2)
        return false;
    for (int i = 0; i < parts.size(); ++i) {
        const QString &p = parts[i];
        if (p.size() == 1)                         // кусок из одной буквы: «О-О-О», «П-привет»
            return true;
        if (i > 0) {                               // «ОГО-ОО»: тянется последняя буква
            bool same = true;
            for (QChar c : p)
                same = same && c == p[0];
            if (same && p[0] == parts[i - 1].back())
                return true;
        }
    }
    return false;
}

QString Spell::token(const QString &text, int o, int l) {
    int a = qBound(0, o, int(text.size())), b = qBound(a, o + qMax(1, l), int(text.size()));
    while (a > 0 && (letter(text[a - 1]) || (text[a - 1] == QLatin1Char('-') && a > 1 && letter(text[a - 2]))))
        --a;
    while (b < text.size() && (letter(text[b]) || (text[b] == QLatin1Char('-') && b + 1 < text.size() && letter(text[b + 1]))))
        ++b;
    return text.mid(a, b - a);
}

bool Spell::isUpper(const QString &text) {
    // как str.isupper() в Python: есть буквы, и все буквы с регистром — заглавные
    bool any = false;
    for (QChar c : text) {
        if (c.isLower())
            return false;
        any = any || c.isUpper();
    }
    return any;
}

QList<Spell::Error> Spell::parseLanguageTool(const QByteArray &json, bool upperSource, bool *ok) {
    QList<Error> out;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (ok)
        *ok = pe.error == QJsonParseError::NoError && doc.isObject() && doc.object().contains(QLatin1String("matches"));
    if (ok && !*ok)
        return out;
    for (const QJsonValue &v : doc.object().value(QLatin1String("matches")).toArray()) {
        const QJsonObject m = v.toObject();
        const QJsonObject rule = m.value(QLatin1String("rule")).toObject();
        QString issue = rule.value(QLatin1String("issueType")).toString();
        if (issue.isEmpty())
            issue = QStringLiteral("uncategorized");
        const QString category = rule.value(QLatin1String("category")).toObject().value(QLatin1String("id")).toString();
        if (category == QLatin1String("CASING") && upperSource)
            continue;                              // в комиксах всё заглавными — это не ошибка
        Error e;
        e.o = m.value(QLatin1String("offset")).toInt();
        e.l = m.value(QLatin1String("length")).toInt();
        e.kind = issue == QLatin1String("misspelling") ? QStringLiteral("spell") : QStringLiteral("grammar");
        e.what = whatOf(issue, category);
        e.msg = m.value(QLatin1String("message")).toString();
        for (const QJsonValue &r : m.value(QLatin1String("replacements")).toArray()) {
            if (e.fix.size() >= 6)
                break;
            e.fix << r.toObject().value(QLatin1String("value")).toString();
        }
        out << e;
    }
    return out;
}

QList<Spell::Batch> Spell::batches(const QStringList &cleans) {
    QList<Batch> out;
    int i = 0;
    while (i < cleans.size()) {
        Batch b;
        int size = 0;
        while (i < cleans.size() && (b.items.isEmpty() || size + cleans[i].size() + 2 < kBatch)) {
            b.items << i;
            b.starts << int(b.joined.size());
            // всё заглавными сервис почти не проверяет — даём ему строчными
            b.joined += (isUpper(cleans[i]) ? cleans[i].toLower() : cleans[i]) + QStringLiteral("\n\n");
            size += int(cleans[i].size()) + 2;
            ++i;
        }
        out << b;
    }
    return out;
}

QList<QList<Spell::Error>> Spell::splitBack(const Batch &b, const QStringList &cleans, const QList<Error> &errors) {
    QList<QList<Error>> out(b.items.size());
    for (Error e : errors) {
        for (int j = 0; j < b.items.size(); ++j) {
            const QString &c = cleans[b.items[j]];
            const int a = b.starts[j], z = a + int(c.size());
            if (e.o < a || e.o >= z)
                continue;
            e.l = qMin(e.l, z - e.o);
            e.o -= a;
            bool skip = false;
            if (isUpper(c)) {
                for (QString &f : e.fix)
                    f = f.toUpper();
                // «с большой буквы» у текста заглавными — не ошибка
                const QString seg = c.mid(e.o, e.l);
                skip = !e.fix.isEmpty() && std::all_of(e.fix.cbegin(), e.fix.cend(), [&](const QString &f) { return f == seg; });
            }
            // «запятая»: исправление только ставит или убирает запятые
            if (e.what == QStringLiteral("пунктуация") && !e.fix.isEmpty()) {
                QString seg = c.mid(e.o, e.l), f = e.fix.first();
                if (seg.count(QLatin1Char(',')) != f.count(QLatin1Char(',')) && seg.remove(QLatin1Char(',')).simplified() == f.remove(QLatin1Char(',')).simplified())
                    e.what = QStringLiteral("запятая");
            }
            if (!skip)
                out[j] << e;
            break;
        }
    }
    return out;
}

// ---------------------------------------------------------------- проверка

SpellChecker *SpellChecker::instance() {
    static SpellChecker *s = new SpellChecker;
    return s;
}

SpellChecker::SpellChecker(QObject *parent) : QObject(parent) {
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(2000);
    connect(&m_saveTimer, &QTimer::timeout, this, &SpellChecker::save);
}

SpellChecker::~SpellChecker() = default;

void SpellChecker::init(const QString &cacheFile, const QString &dictDir) {
    m_cacheFile = cacheFile;
    m_dictDir = dictDir;
    load();
}

void SpellChecker::setWords(const QStringList &words) {
    QSet<QString> next;
    for (const QString &w : words)
        if (!w.trimmed().isEmpty())
            next << w.trimmed().toLower();
    if (next == m_words)
        return;
    m_words = next;
    emit wordsChanged();
    emit changed();
}

QStringList SpellChecker::words() const {
    QStringList out(m_words.cbegin(), m_words.cend());
    out.sort();
    return out;
}

bool SpellChecker::known(const QString &text) const { return m_cache.contains(text); }

QList<Spell::Error> SpellChecker::errors(const QString &text) const {
    QList<Spell::Error> out;
    const auto it = m_cache.constFind(text);
    if (it == m_cache.cend())
        return out;
    for (const Spell::Error &e : it->errors) {
        if (m_words.contains(text.mid(e.o, e.l).toLower()))
            continue;
        if (Spell::stretched(Spell::token(text, e.o, e.l)))
            continue;
        out << e;
    }
    return out;
}

void SpellChecker::check(const QStringList &texts) {
    const bool online = m_onlineAllowed && QDateTime::currentMSecsSinceEpoch() - m_offlineAt > kRetryOnlineMs;
    for (const QString &t : texts) {
        if (t.isEmpty() || t == QLatin1String("-") || m_queued.contains(t))
            continue;
        const auto it = m_cache.constFind(t);
        if (it != m_cache.cend() && (it->online || !online))
            continue;
        m_queue << t;
        m_queued << t;
    }
    run();
}

void SpellChecker::run() {
    if (m_busy || m_queue.isEmpty())
        return;
    m_busy = true;
    m_job = m_queue;
    m_queue.clear();
    const bool online = m_onlineAllowed && QDateTime::currentMSecsSinceEpoch() - m_offlineAt > kRetryOnlineMs;
    m_jobClean.clear();
    m_jobPos.clear();
    for (const QString &t : std::as_const(m_job)) {
        QList<int> pos;
        m_jobClean << Spell::cleanMarks(t, &pos);
        m_jobPos << pos;
    }
    if (!online) {
        runOffline(m_job);
        return;
    }
    m_batches = Spell::batches(m_jobClean);
    m_batch = 0;
    m_jobErrs = QList<QList<Spell::Error>>(m_job.size());
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("text"), m_batches[0].joined);
    q.addQueryItem(QStringLiteral("language"), QStringLiteral("ru-RU"));
    q.addQueryItem(QStringLiteral("level"), QStringLiteral("default"));
    QNetworkRequest req{QUrl(m_url)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Transbik"));
    req.setRawHeader("Accept", "application/json");
    req.setTransferTimeout(15000);
    QNetworkReply *reply = m_net->post(req, q.query(QUrl::FullyEncoded).replace(QLatin1Char('+'), QStringLiteral("%2B")).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finishOnline(reply); });
}

void SpellChecker::finishOnline(QNetworkReply *reply) {
    reply->deleteLater();
    bool ok = reply->error() == QNetworkReply::NoError && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
    QList<Spell::Error> errs;
    if (ok) {
        const Spell::Batch &b = m_batches[m_batch];
        // заглавные тексты ушли строчными: «с большой буквы» отсеивается в splitBack
        errs = Spell::parseLanguageTool(reply->readAll(), false, &ok);
        if (ok) {
            const QList<QList<Spell::Error>> parts = Spell::splitBack(b, m_jobClean, errs);
            for (int j = 0; j < b.items.size(); ++j)
                m_jobErrs[b.items[j]] = parts[j];
        }
    }
    if (!ok) {
        qInfo().noquote() << QStringLiteral("Проверка ошибок: LanguageTool не ответил (%1) — дальше словарь на компьютере, интернет — снова через 5 минут")
                                    .arg(reply->error() == QNetworkReply::NoError ? QStringLiteral("код %1").arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()) : reply->errorString());
        m_offlineAt = QDateTime::currentMSecsSinceEpoch();
        runOffline(m_job);
        return;
    }
    if (++m_batch < m_batches.size()) {
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("text"), m_batches[m_batch].joined);
        q.addQueryItem(QStringLiteral("language"), QStringLiteral("ru-RU"));
        q.addQueryItem(QStringLiteral("level"), QStringLiteral("default"));
        QNetworkRequest req{QUrl(m_url)};
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Transbik"));
        req.setRawHeader("Accept", "application/json");
        req.setTransferTimeout(15000);
        QNetworkReply *next = m_net->post(req, q.query(QUrl::FullyEncoded).replace(QLatin1Char('+'), QStringLiteral("%2B")).toUtf8());
        connect(next, &QNetworkReply::finished, this, [this, next] { finishOnline(next); });
        return;
    }
    store(m_job, m_jobErrs, true);
}

void SpellChecker::runOffline(const QStringList &texts) {
    const QStringList cleans = m_jobClean;
    auto *w = new QFutureWatcher<QList<QList<Spell::Error>>>(this);
    connect(w, &QFutureWatcherBase::finished, this, [this, w, texts] {
        w->deleteLater();
        store(texts, w->result(), false);
    });
    w->setFuture(QtConcurrent::run([this, cleans] {
        QList<QList<Spell::Error>> out;
        for (const QString &c : cleans)
            out << offline(c);
        return out;
    }));
}

void SpellChecker::store(const QStringList &texts, const QList<QList<Spell::Error>> &errs, bool online) {
    for (int i = 0; i < texts.size(); ++i) {
        QList<Spell::Error> list = errs.value(i);
        const QList<int> &pos = m_jobPos[i];
        // позиции — обратно в текст с пометками оформления
        for (Spell::Error &e : list) {
            const int a = e.o, b = e.o + e.l;
            e.o = pos[qMin(a, int(pos.size()) - 1)];
            e.l = b > a ? pos[qMin(b - 1, int(pos.size()) - 1)] + 1 - e.o : 0;
        }
        if (!m_cache.contains(texts[i]))
            m_order << texts[i];
        m_cache.insert(texts[i], {online, list});
        m_queued.remove(texts[i]);
    }
    while (m_order.size() > kKeep)
        m_cache.remove(m_order.takeFirst());
    m_lastOnline = online;
    m_busy = false;
    m_saveTimer.start();
    emit changed();
    run();
}

bool SpellChecker::loadDict() {
    if (m_dictTried)
        return bool(m_hun);
    m_dictTried = true;
    // словарь зашит в программу; Hunspell читает только файлы — выкладываем рядом с кэшем (один раз)
    QDir().mkpath(m_dictDir);
    for (const char *name : {"ru_RU.aff", "ru_RU.dic"}) {
        const QString src = QStringLiteral(":/dict/") + QLatin1String(name), dst = m_dictDir + QLatin1Char('/') + QLatin1String(name);
        QFile in(src);
        if (QFileInfo(dst).size() == in.size())
            continue;
        QSaveFile out(dst);
        if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly) || out.write(in.readAll()) != in.size() || !out.commit()) {
            qWarning().noquote() << QStringLiteral("Проверка ошибок: не удалось выложить словарь %1").arg(dst);
            return false;
        }
    }
    auto path = [this](const char *name) {
        QString p = QDir::toNativeSeparators(QFileInfo(m_dictDir + QLatin1Char('/') + QLatin1String(name)).absoluteFilePath());
#ifdef _WIN32
        p.prepend(QStringLiteral("\\\\?\\"));   // так Hunspell читает путь в UTF-8 (русские буквы в имени папки)
#endif
        return p.toUtf8();
    };
    QElapsedTimer t;
    t.start();
    m_hun = std::make_unique<Hunspell>(path("ru_RU.aff").constData(), path("ru_RU.dic").constData());
    if (!m_hun->spell(std::string("дождь"))) {
        qWarning().noquote() << QStringLiteral("Проверка ошибок: словарь не прочитался");
        m_hun.reset();
        return false;
    }
    qInfo().noquote() << QStringLiteral("Проверка ошибок: словарь загружен за %1 мс").arg(t.elapsed());
    return true;
}

QList<Spell::Error> SpellChecker::offline(const QString &clean) {
    QList<Spell::Error> out;
    if (!loadDict())
        return out;
    static const QRegularExpression word(QStringLiteral("[A-Za-zА-Яа-яЁё]+(?:['’-][A-Za-zА-Яа-яЁё]+)*"));
    for (auto it = word.globalMatch(clean); it.hasNext();) {
        const auto m = it.next();
        const QString w = m.captured();
        if (w.size() < 3 || std::none_of(w.cbegin(), w.cend(), cyrillic))
            continue;
        const std::string u = w.toUtf8().toStdString();
        if (m_hun->spell(u))
            continue;
        QString yo = w;
        yo.replace(QChar(0x0451), QChar(0x0435)).replace(QChar(0x0401), QChar(0x0415));
        if (yo != w && m_hun->spell(yo.toUtf8().toStdString()))
            continue;
        Spell::Error e;
        e.o = int(m.capturedStart());
        e.l = int(m.capturedLength());
        e.kind = QStringLiteral("spell");
        e.what = QStringLiteral("орфография");
        e.msg = QStringLiteral("Возможно, ошибка в слове");
        for (const std::string &s : m_hun->suggest(u)) {
            if (e.fix.size() >= 5)
                break;
            const QString f = QString::fromUtf8(s.data(), qsizetype(s.size()));
            e.fix << (Spell::isUpper(w) ? f.toUpper() : f);
        }
        out << e;
    }
    return out;
}

void SpellChecker::load() {
    m_cache.clear();
    m_order.clear();
    QFile f(m_cacheFile);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    for (const QJsonValue &v : root.value(QLatin1String("texts")).toArray()) {
        const QJsonObject o = v.toObject();
        Entry e;
        e.online = o.value("online").toBool();
        for (const QJsonValue &x : o.value("errors").toArray())
            e.errors << fromJson(x.toObject());
        const QString t = o.value("text").toString();
        if (!m_cache.contains(t))
            m_order << t;
        m_cache.insert(t, e);
    }
}

void SpellChecker::save() {
    if (m_cacheFile.isEmpty())
        return;
    QJsonArray texts;
    for (const QString &t : std::as_const(m_order)) {
        const Entry &e = m_cache[t];
        QJsonArray errs;
        for (const Spell::Error &x : e.errors)
            errs << toJson(x);
        texts << QJsonObject{{"text", t}, {"online", e.online}, {"errors", errs}};
    }
    QDir().mkpath(QFileInfo(m_cacheFile).absolutePath());
    QSaveFile f(m_cacheFile);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject{{"version", 1}, {"texts", texts}}).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

void SpellChecker::flush() {
    if (m_saveTimer.isActive()) {
        m_saveTimer.stop();
        save();
    }
}
