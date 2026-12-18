// Шаг 3 «Результат»: «Старт», «Перерисовать», «Стереть заново», показ готовой страницы
#include "Chapter.h"
#include "Models.h"
#include "PageView.h"
#include "core/Comfy.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include "core/Translation.h"
#include "engine/Clean.h"
#include "engine/Insert.h"
#include "engine/Lama.h"
#include "engine/QwenPlan.h"
#include "engine/PageDoc.h"
#include "engine/Typeset.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <QtConcurrent>

namespace {
// Меняется, когда меняется сама вставка (разбор, раскладка): готовые страницы становятся устаревшими
constexpr int kRenderVersion = 1;


QByteArray md5(const QJsonArray &a) {
    return QCryptographicHash::hash(QJsonDocument(a).toJson(QJsonDocument::Compact), QCryptographicHash::Md5).toHex();
}
QString secondsText(double s) {
    if (s < 60)
        return QStringLiteral("%1 с").arg(qMax(1, qRound(s)));
    const int m = int(s / 60);
    return QStringLiteral("%1 мин %2 с").arg(m).arg(qRound(s - m * 60.0));
}
// Имя слоя фразы — номер и начало перевода, как в старом Transbik
QString layerName(int n, const QString &ru) {
    QString s = Typeset::plain(ru).simplified();
    if (s.size() > 28)
        s = s.left(27) + QStringLiteral("…");
    return QStringLiteral("%1 %2").arg(n).arg(s);
}
QJsonArray rectJson(const QRect &r) { return QJsonArray{r.x(), r.y(), r.width(), r.height()}; }
QRect rectOf(const QJsonValue &v) {
    const QJsonArray a = v.toArray();
    return a.size() == 4 ? QRect(a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt()) : QRect();
}
}

// Что «Старт» делает с фразой: стереть оригинал и (или) вставить перевод.
// «Не трогать», без перевода и с переводом «-» не стираются; звуки — по настройке главы «Звуки»:
// «Переводить» — как реплики, «Только стирать» — стереть и ничего не ставить, «Не трогать» — оставить как есть.
static bool erases(const Project::Phrase &p, const QString &sfx) {
    if (p.kind == QLatin1String("skip"))
        return false;
    if (p.kind == QLatin1String("sfx")) {
        if (sfx == QLatin1String("skip"))
            return false;
        if (sfx == QLatin1String("erase"))
            return true;
    }
    return !p.ru.isEmpty() && p.ru != QLatin1String("-");
}
static bool inserts(const Project::Phrase &p, const QString &sfx) {
    if (p.kind == QLatin1String("skip") || (p.kind == QLatin1String("sfx") && sfx != QLatin1String("translate")))
        return false;
    return !p.ru.isEmpty() && p.ru != QLatin1String("-");
}

QString Chapter::fontFor(const QString &kind) const {
    const bool sfx = kind == QLatin1String("sfx");
    const QString own = m_project.isOpen() ? m_project.meta(sfx ? QStringLiteral("font/sfx") : QStringLiteral("font/dialog")).toString() : QString();
    if (!own.isEmpty() && QFileInfo::exists(own))
        return own;
    static const Insert::Fonts def = Insert::defaultFonts();
    return sfx ? def.sfx : def.dialog;
}

QByteArray Chapter::cleanSig(int page) const {
    const QFileInfo fi(m_pages.value(page));
    QJsonArray a{kRenderVersion, double(fi.size()), double(fi.lastModified().toMSecsSinceEpoch()),
                 !m_settings || m_settings->value(QStringLiteral("clean/fast"), true).toBool(), hardCleanerSig()};
    for (const Project::Phrase &p : pagePhraseList(page))
        if (erases(p, m_sfx))
            a << QJsonArray{p.n, p.x, p.y, p.w, p.h, p.cls, p.kind, p.simple, p.manual};
    return md5(a);
}

QByteArray Chapter::renderSig(int page) const {
    QJsonArray a{QString::fromLatin1(cleanSig(page)), m_sfx};
    for (const QString &kind : {QStringLiteral("dialog"), QStringLiteral("sfx")}) {
        const QFileInfo f(fontFor(kind));
        a << QJsonArray{f.absoluteFilePath(), double(f.size()), double(f.lastModified().toMSecsSinceEpoch())};
    }
    // все фразы страницы: чужие рамки тоже влияют на место перевода
    for (const Project::Phrase &p : pagePhraseList(page))
        a << QJsonArray{p.n, p.x, p.y, p.w, p.h, p.cls, p.kind, p.orient, p.en, inserts(p, m_sfx) ? p.ru : QString()};
    return md5(a);
}

void Chapter::loadInfo() {
    m_info.clear();
    for (const QString &pid : std::as_const(m_pids)) {
        const QJsonObject info = QJsonDocument::fromJson(m_project.doc(pid)).object()["info"].toObject();
        if (!info.isEmpty())
            m_info.insert(pid, info);
    }
}

QString Chapter::doneOf(int page) const {
    const QJsonObject info = m_info.value(m_pids.value(page));
    if (info.isEmpty())
        return {};
    if (!info["error"].toString().isEmpty())
        return QStringLiteral("error");
    if (info["render"].toString().toLatin1() != renderSig(page))
        return QStringLiteral("stale");    // устарела — «Старт» сделает заново (значок «перерисовать»)
    if (!info["waiting"].toArray().isEmpty())
        return {};                         // часть фраз ждёт чистки нейросетью — страница не готова
    return info["warns"].toInt() > 0 ? QStringLiteral("warn") : QStringLiteral("ok");
}

int Chapter::toStart() const {
    int n = 0;
    for (int i = 0; i < m_pages.size(); ++i)
        n += pageStale(i) || pageWaits(i);     // и страницы, где фразы ждут умную заливку
    return n;
}

QVariantMap Chapter::pageResult() const {
    const QJsonObject info = m_info.value(m_pids.value(m_page));
    QVariantMap m;
    m[QStringLiteral("started")] = !info.isEmpty();
    m[QStringLiteral("stale")] = !info.isEmpty() && info["render"].toString().toLatin1() != renderSig(m_page);
    m[QStringLiteral("waiting")] = int(info["waiting"].toArray().size());
    m[QStringLiteral("warns")] = info["warns"].toInt();
    m[QStringLiteral("error")] = info["error"].toString();
    m[QStringLiteral("placed")] = info["placed"].toInt();
    // кисти: сколько мазков и посчитан ли по ним слой «Кисти»
    const QJsonArray brush = info["brush"].toArray();
    m[QStringLiteral("strokes")] = int(brush.size());
    m[QStringLiteral("brushed")] = brush.isEmpty() || info["brushSig"].toString().toLatin1() == brushSig(brush);
    return m;
}

QVariantMap Chapter::phraseResult(const Project::Phrase &p) const {
    QVariantMap m;
    const QJsonObject ph = m_info.value(p.pid)["phrases"].toObject()[QString::number(p.n)].toObject();
    m[QStringLiteral("how")] = ph["how"].toString();      // fast — стёрто сразу, lama — умной заливкой, wait — ждёт нейросети, "" — не стиралась
    m[QStringLiteral("placed")] = ph.contains("box");
    if (ph.contains("box")) {
        const QRect b = rectOf(ph["box"]);
        m[QStringLiteral("box")] = QVariantList{b.x(), b.y(), b.width(), b.height()};
    }
    m[QStringLiteral("lines")] = ph["lines"].toVariant();
    m[QStringLiteral("fill")] = ph["fill"].toString();
    m[QStringLiteral("stroke")] = ph["stroke"].toString();
    m[QStringLiteral("strokeW")] = ph["strokeW"].toDouble();
    m[QStringLiteral("warn")] = ph["warn"].toString();
    m[QStringLiteral("run")] = m_phraseRun.value(p.n);     // во время «Старт»: working | done
    return m;
}

void Chapter::resultRefresh() {
    if (!m_pages.isEmpty())
        emit dataChanged(index(0), index(int(m_pages.size()) - 1), {DoneRole});
    m_pagePhrases.refreshResult();
    emit resultChanged();
    if (m_shownView)
        showLayers(m_shownView);
}

void Chapter::addMessage(const QString &text, const QString &kind, const QString &hint) {
    m_messages.prepend(QVariantMap{{QStringLiteral("time"), QTime::currentTime().toString(QStringLiteral("HH:mm"))},
                                   {QStringLiteral("text"), text}, {QStringLiteral("kind"), kind}, {QStringLiteral("hint"), hint}});
    if (m_messages.size() > 300)
        m_messages.removeLast();
    emit messagesChanged();
}

void Chapter::clearMessages() {
    m_messages.clear();
    emit messagesChanged();
}

void Chapter::logRun(const QString &text, const QString &kind) {
    m_runLog << QVariantMap{{QStringLiteral("time"), QTime::currentTime().toString(QStringLiteral("HH:mm:ss"))},
                            {QStringLiteral("text"), text}, {QStringLiteral("kind"), kind}};
    if (m_runLog.size() > 500)
        m_runLog.removeFirst();
    qInfo().noquote() << text;
    emit logChanged();
    if (kind == QLatin1String("error")) {     // ошибка — в «Сообщения» и красным внизу окна
        m_message = text;
        m_messageOk = false;
        m_messageError = true;
        emit messageChanged();
        addMessage(text, kind);
    }
}

void Chapter::setView(const QString &v) {
    if (v == m_view || (v != QLatin1String("original") && v != QLatin1String("clean") && v != QLatin1String("ready") && v != QLatin1String("compare")))
        return;
    m_view = v;
    if (isOpen() && v != QLatin1String("compare"))   // «Сравнить» — пока держишь кнопку
        m_project.setMeta(QStringLiteral("view"), v);
    emit viewChanged();
    if (m_shownView)
        showLayers(m_shownView);
}

void Chapter::showLayers(QQuickItem *item) {
    auto *view = qobject_cast<PageView *>(item);
    if (!view)
        return;
    m_shownView = item;
    const QString pid = m_pids.value(m_page);
    // чужая страница (картинка ещё грузится) — слои положим, когда загрузится
    if (view->source() != m_pages.value(m_page) || view->pageSize().isEmpty()) {
        if (!m_shownKey.isEmpty()) {
            m_shownKey.clear();
            view->setExtraLayers({});
        }
        return;
    }
    // «Оригинал», «Сравнить» (пока держишь) и всё время «Старт» — страница как в папке главы
    const bool want = m_step == 3 && !running() && m_view != QLatin1String("original") && m_view != QLatin1String("compare") && m_info.contains(pid);
    const QString key = want ? pid + QLatin1Char('|') + m_view + QLatin1Char('|') + m_info.value(pid)["render"].toString()
                                   + m_info.value(pid)["stamp"].toString()
                             : QString();
    if (key == m_shownKey)
        return;
    m_shownKey = key;
    if (!want) {
        view->setExtraLayers({});
        return;
    }
    PageDoc::Doc doc;
    QString err;
    if (!PageDoc::load(m_project, pid, doc, &err)) {
        qWarning().noquote() << "Документ страницы не прочитался:" << err;
        view->setExtraLayers({});
        return;
    }
    std::vector<Layer> layers;
    for (Layer &l : doc.layers) {
        if (l.role == QLatin1String("original"))
            continue;
        if (m_view == QLatin1String("clean") && l.role != QLatin1String("clean") && l.role != QLatin1String("brush"))
            continue;          // «Чистая» — без перевода (с мазками кистей)
        layers.push_back(std::move(l));
    }
    view->setExtraLayers(std::move(layers));
}

// Страница сделана, но часть фраз ждёт чистки нейросетью (LaMa не было)
bool Chapter::pageWaits(int page) const {
    const QJsonObject info = m_info.value(m_pids.value(page));
    return !info.isEmpty() && info["error"].toString().isEmpty() && !info["waiting"].toArray().isEmpty()
           && info["render"].toString().toLatin1() == renderSig(page);
}

bool Chapter::pageStale(int page) const {
    for (const Project::Phrase &p : pagePhraseList(page))
        if (erases(p, m_sfx))
            return m_info.value(m_pids.value(page))["render"].toString().toLatin1() != renderSig(page);
    return false;
}

bool Chapter::lamaCan() const {
    return Models::instance()->lamaReady() || Models::instance()->lamaDownloading();
}

QString Chapter::startNeeds() const {
    const QwenSetup q = qwenSetup();
    if (q.on || !needsHard())
        return {};
    if (q.wanted && Models::instance()->lamaReady())
        return {};                           // ComfyUI нет, а LaMa есть — стирает она
    if (q.wanted && !Models::instance()->hasNvidia())
        return QStringLiteral("nvidia");
    if (q.wanted)
        return QStringLiteral("comfy");
    return Models::instance()->lamaReady() ? QString() : QStringLiteral("lama");
}

bool Chapter::needsLama() const {
    return startNeeds() == QLatin1String("lama");
}

// На какой-то странице нужна нейросеть: фразы ждут её или будут стираться не заливкой простого пузыря
bool Chapter::needsHard() const {
    if (!isOpen())
        return false;
    const bool fast = !m_settings || m_settings->value(QStringLiteral("clean/fast"), true).toBool();
    for (int i = 0; i < m_pages.size(); ++i) {
        if (pageWaits(i))
            return true;
        if (!pageStale(i))
            continue;
        // фразу не в простом пузыре стирает нейросеть (простой пузырь тоже может не стереться заливкой — тогда она подождёт)
        for (const Project::Phrase &p : pagePhraseList(i))
            if (erases(p, m_sfx) && (!p.simple || !fast))
                return true;
    }
    return false;
}

QVariantMap Chapter::phraseResultOf(int n) const {
    for (const Project::Phrase &p : m_phrases)
        if (p.n == n)
            return phraseResult(p);
    return {};
}

QString Chapter::start() {
    QList<int> pages;
    bool waits = false;
    for (int i = 0; i < m_pages.size(); ++i) {
        if (pageStale(i))
            pages << i;
        else if (pageWaits(i)) {
            waits = true;
            if (lamaCan() || qwenSetup().on)
                pages << i;
        }
    }
    if (pages.isEmpty())
        return waits ? QStringLiteral("Текст поверх рисунка ждёт умную заливку LaMa — она не скачана")
                     : QStringLiteral("Все страницы уже готовы");
    return runStart(pages, false, false, QStringLiteral("«Старт»"));
}

QString Chapter::redoAll() {
    QList<int> pages;
    for (int i = 0; i < m_pages.size(); ++i)
        pages << i;
    return runStart(pages, true, true, QStringLiteral("«Переделать все страницы»"));
}

QString Chapter::fontName(const QString &kind) const {
    const QString f = fontFor(kind);
    return f.isEmpty() ? QStringLiteral("стандартный") : QFileInfo(f).completeBaseName();
}

QString Chapter::redraw(bool erase) {
    return runStart({m_page}, erase, true, erase ? QStringLiteral("«Стереть заново»") : QStringLiteral("«Перерисовать»"));
}

struct Chapter::StartJob {
    int page = 0;
    QString pid, path;
    QList<Insert::Phrase> items;
    QHash<int, QString> ru;            // перевод для имени слоя
    QByteArray cleanSig, renderSig;
    QImage reuseClean;                 // чистая страница прошлого «Старт» (отпечаток чистки тот же)
    QJsonObject reuseInfo;
    std::vector<Layer> keep;           // слои документа, которые «Старт» не трогает (их добавил человек)
    QJsonArray brush;                  // мазки кистей шага «Результат»: накладываются на новую чистую страницу
};

namespace {
// Итог одной страницы «Старт»
struct PageOut {
    PageDoc::Doc doc;
    int placed = 0, waiting = 0, lama = 0, qwen = 0;
    QString device;                    // где считала LaMa
};
}

QString Chapter::runStart(const QList<int> &pages, bool forceClean, bool forceAll, const QString &label) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (m_busy || m_modelRunning)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    warmStop(false);      // «Старт» прерывает прогрев Qwen (запуск ComfyUI — нет: он «Старт» и нужен)
    const bool fast = !m_settings || m_settings->value(QStringLiteral("clean/fast"), true).toBool();
    // умная заливка: 2 — на месте, 1 — качается (страницы с непростыми фразами доделаются, когда скачается), 0 — нет
    auto lama = std::make_shared<std::atomic_int>(Models::instance()->lamaReady() ? 2 : Models::instance()->lamaDownloading() ? 1 : 0);
    m_lamaState = lama;
    const QString lamaPath = QDir(Paths::modelsDir()).filePath(Lama::modelRel());
    const QwenSetup qw = qwenSetup();      // текст поверх рисунка стирает Qwen в ComfyUI (иначе LaMa)
    QList<StartJob> jobs;
    QHash<QString, QByteArray> before;
    for (int page : pages) {
        StartJob j;
        j.page = page;
        j.pid = m_pids.value(page);
        j.path = m_pages.value(page);
        j.cleanSig = cleanSig(page);
        j.renderSig = renderSig(page);
        for (const Project::Phrase &p : pagePhraseList(page)) {
            Insert::Phrase ip;
            ip.item.n = p.n;
            ip.item.bbox = QRect(p.x, p.y, p.w, p.h);
            ip.item.cls = p.cls;
            ip.item.kind = p.kind;
            ip.item.orient = p.orient;
            ip.item.en = p.en;
            ip.item.ru = inserts(p, m_sfx) ? p.ru : QString();
            ip.erase = erases(p, m_sfx);
            ip.insert = inserts(p, m_sfx);
            ip.trust = p.manual;
            j.items << ip;
            j.ru.insert(p.n, p.ru);
        }
        // готовая страница пропускается; та, где фразы ждут нейросеть, — только если LaMa есть или качается
        if (!forceAll && !j.items.isEmpty() && m_info.value(j.pid)["render"].toString().toLatin1() == j.renderSig
            && (!pageWaits(page) || (lama->load() == 0 && !qw.on)))
            continue;
        const QByteArray old = m_project.doc(j.pid);
        before.insert(j.pid, old);
        if (!old.isEmpty()) {
            PageDoc::Doc doc;
            if (PageDoc::load(m_project, j.pid, doc)) {
                const bool sameClean = !forceClean && doc.info["clean"].toString().toLatin1() == j.cleanSig;
                j.brush = doc.info["brush"].toArray();
                for (Layer &l : doc.layers) {
                    if (l.role == QLatin1String("brush"))
                        continue;                 // слой «Кисти» считается заново по мазкам
                    if (l.role == QLatin1String("clean") && sameClean) {
                        j.reuseClean = l.image;
                        j.reuseInfo = doc.info;
                    } else if (l.role != QLatin1String("original") && l.role != QLatin1String("clean") && l.role != QLatin1String("phrase")) {
                        j.keep.push_back(std::move(l));
                    }
                }
            }
        }
        jobs << j;
    }
    if (jobs.isEmpty())
        return QStringLiteral("Все страницы уже готовы");

    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 job = ++m_job;
    m_busyDone = 0;
    m_busyTotal = int(jobs.size());
    m_device.clear();
    m_phraseRun.clear();
    for (const StartJob &j : jobs)
        m_pageState[j.page] = QStringLiteral("waiting");
    emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
    m_busyKind = QStringLiteral("start");
    m_runLog.clear();     // «Ход последней работы» — этапы этого запуска
    setBusy(true, QStringLiteral("Идёт %1…").arg(label));
    setMessage({});
    logRun(QStringLiteral("%1: %2 стр. из %3 нужно сделать").arg(label).arg(jobs.size()).arg(m_pages.size()));
    const Insert::Fonts fonts{fontFor(QStringLiteral("dialog")), fontFor(QStringLiteral("sfx"))};
    auto cancel = m_cancel;
    auto done = std::make_shared<QSet<QString>>();   // сделанные страницы (pid)
    // по страницам (pid): вставлено, ждут нейросети, с ошибкой — последний проход страницы главнее
    struct Tally { int placed = 0, waiting = 0; bool error = false; };
    auto tally = std::make_shared<QHash<QString, Tally>>();
    const int pageCount = int(m_pages.size());
    QElapsedTimer timer;
    timer.start();
    auto post = [this, job](auto fn) { QMetaObject::invokeMethod(this, [this, job, fn] { if (job == m_job) fn(); }, Qt::QueuedConnection); };
    // «Выгрузил модель из LM Studio…» — в «Ход последней работы»
    qw.live->say = [this, post](const QString &line) { post([this, line] { logRun(line); }); };
    m_qwenLive = qw.live;

    // Ход Qwen: внизу «Стр. 7 из 12 · Qwen… шаг 13 из 25 · 2 мин 10 с», на странице — кусок с подписью
    auto qwenTick = [=](int page, const QString &part, const QRect &rect, Comfy::Step st, double sec) {
        const QString step = st.ok() ? QStringLiteral("шаг %1 из %2").arg(st.step).arg(st.total) : QString();
        const int m = int(sec) / 60, sc = int(sec) % 60;
        post([=] {
            const QString time = QStringLiteral("%1 мин %2 с").arg(m).arg(sc);
            // страница: «Стр. 7 из 12 · Qwen… шаг 13 из 25 · 2 мин 10 с»; общий лист: «Qwen: лист 1 из 2: … · шаг 13 из 25 · 2 мин 10 с»
            m_busyTitle = (page >= 0 ? QStringLiteral("Стр. %1 из %2 · Qwen… ").arg(page + 1).arg(pageCount) : QStringLiteral("Qwen: %1 · ").arg(part))
                          + (step.isEmpty() ? time : step + QStringLiteral(" · ") + time);
            if (st.ok() && st.eta >= 0)
                m_busyEta = QStringLiteral("осталось ≈ %1").arg(secondsText(st.eta));
            m_qwenPiece = page < 0 || rect.isEmpty() ? QVariantMap()
                                                     : QVariantMap{{"page", page}, {"x", rect.x()}, {"y", rect.y()}, {"w", rect.width()}, {"h", rect.height()},
                                                                   {"label", QStringLiteral("Qwen · ") + part + (step.isEmpty() ? QString() : QStringLiteral(" · ") + step)}};
            emit busyChanged();
        });
    };

    // Одна страница: чистка (заливка простых пузырей, умная заливка, если можно), вставка перевода, документ
    auto doPage = [=](const StartJob &j0, bool useLama) {
        StartJob j = j0;
        PageOut res;
        PageDoc::Doc &doc = res.doc;
        QJsonObject info{{"clean", QString::fromLatin1(j.cleanSig)}, {"render", QString::fromLatin1(j.renderSig)},
                         {"stamp", QString::number(QDateTime::currentMSecsSinceEpoch())}};
        QImageReader reader(j.path);
        reader.setAutoTransform(false);
        const QImage img = reader.read();
        Layer original;
        original.id = QStringLiteral("original");
        original.role = QStringLiteral("original");
        original.name = QStringLiteral("Оригинал");
        doc.layers.push_back(original);
        if (img.isNull()) {
            info["error"] = QStringLiteral("не читается картинка «%1»").arg(QFileInfo(j.path).fileName());
            doc.info = info;
            return res;
        }
        doc.size = img.size();
        const CvLike::Rgb orig = CvLike::Rgb::from(img);
        CvLike::Rgb clean;
        QList<int> waiting;
        const bool reuse = !j.reuseClean.isNull() && j.reuseClean.size() == img.size();
        if (reuse) {
            // отпечаток чистки тот же — чистая страница прошлого раза; стирается только то, что ждало нейросеть
            clean = CvLike::Rgb::from(j.reuseClean);
            const QJsonObject ph = j.reuseInfo["phrases"].toObject();
            for (Insert::Phrase &p : j.items) {
                const QJsonObject o = ph[QString::number(p.item.n)].toObject();
                const QString how = o["how"].toString();
                if (how == QLatin1String("fast") || how == QLatin1String("lama") || how == QLatin1String("qwen")) {
                    p.item.cleaned = how;
                    if (o.contains("ebox"))
                        p.item.ebox = rectOf(o["ebox"]);
                } else if (p.erase) {
                    waiting << p.item.n;
                }
            }
        } else {
            const Insert::Cleaned c = Insert::clean(orig, j.items, fast);
            clean = c.clean;
            waiting = c.waiting;
        }
        if (cancel->load())
            return res;
        if (qw.on && !waiting.isEmpty()) {
            // Qwen: куски вокруг фраз (или страница целиком) → вклейка с мягким краем, как у LaMa
            post([=] {
                m_busyTitle = QStringLiteral("Стр. %1 из %2 · Qwen…").arg(j.page + 1).arg(pageCount);
                for (int n : waiting)
                    m_phraseRun[n] = QStringLiteral("working");
                m_pagePhrases.refreshResult();
                emit busyChanged();
            });
            QList<Clean::HardBox> hard;
            QList<QRect> others, boxes;
            QList<int> hardN;
            for (const Insert::Phrase &p : j.items) {
                if (waiting.contains(p.item.n)) {
                    hard << Clean::HardBox{p.item.bbox, p.item.kind == QLatin1String("sfx") || p.item.cls == QLatin1String("text_free"), p.trust};
                    boxes << p.item.bbox;
                    hardN << p.item.n;
                } else {
                    others << p.item.bbox;
                }
            }
            QString err;
            const int page = j.page;
            const CvLike::Rgb net = qwenNet(qw, j.path, orig, boxes,
                                            [&](const QString &part, const QRect &rect, Comfy::Step st, double sec) { qwenTick(page, part, rect, st, sec); },
                                            cancel, &err);
            post([=] { m_qwenPiece.clear(); m_busyEta.clear(); emit busyChanged(); });
            if (net.px.empty()) {
                if (cancel->load())
                    return res;
                info["error"] = QStringLiteral("Qwen: %1").arg(err);
            } else {
                const QList<QRect> eb = Clean::pasteRegions(orig, net, hard, clean, others);
                for (Insert::Phrase &p : j.items) {
                    const int k = int(hardN.indexOf(p.item.n));
                    if (k < 0)
                        continue;
                    p.item.cleaned = QStringLiteral("qwen");
                    if (k < eb.size())
                        p.item.ebox = eb[k];
                }
                res.qwen = int(hardN.size());
                waiting.clear();
            }
        } else if (useLama && !waiting.isEmpty()) {
            // умная заливка: маска букв на странице → LaMa → вклейка с мягким краем (значки и чужие надписи — как были)
            post([=] {
                m_busyTitle = QStringLiteral("Стр. %1 из %2 · умная заливка LaMa стирает текст…").arg(j.page + 1).arg(pageCount);
                for (int n : waiting)
                    m_phraseRun[n] = QStringLiteral("working");
                m_pagePhrases.refreshResult();
                emit busyChanged();
            });
            QList<Clean::HardBox> hard;
            QList<QRect> others;
            QList<int> hardN;
            for (const Insert::Phrase &p : j.items) {
                if (waiting.contains(p.item.n)) {
                    hard << Clean::HardBox{p.item.bbox, p.item.kind == QLatin1String("sfx") || p.item.cls == QLatin1String("text_free"), p.trust};
                    hardN << p.item.n;
                } else {
                    others << p.item.bbox;
                }
            }
            const CvLike::Gray hole = Clean::lamaHole(orig, hard);
            QString err;
            const CvLike::Rgb net = Lama::fill(lamaPath, orig, hole, &err);
            if (net.px.empty()) {
                info["error"] = QStringLiteral("умная заливка LaMa: %1").arg(err);
            } else {
                const QList<QRect> eb = Clean::pasteRegions(orig, net, hard, clean, others);
                for (Insert::Phrase &p : j.items) {
                    const int k = int(hardN.indexOf(p.item.n));
                    if (k < 0)
                        continue;
                    p.item.cleaned = QStringLiteral("lama");
                    if (k < eb.size())
                        p.item.ebox = eb[k];
                }
                res.lama = int(hardN.size());
                res.device = Lama::deviceName();
                waiting.clear();
            }
        }
        post([=] {
            m_busyTitle = QStringLiteral("Стр. %1 из %2 · вставляю перевод").arg(j.page + 1).arg(pageCount);
            for (const Insert::Phrase &p : j.items)
                if (p.insert && !p.item.cleaned.isEmpty())
                    m_phraseRun[p.item.n] = QStringLiteral("working");
            m_pagePhrases.refreshResult();
            emit busyChanged();
        });
        const QList<Insert::Placed> placed = Insert::place(orig, clean, j.items, fonts);
        Layer cl;
        cl.id = QStringLiteral("clean");
        cl.role = QStringLiteral("clean");
        cl.name = QStringLiteral("Чистка");
        cl.image = clean.toImage().convertToFormat(QImage::Format_RGBA8888);
        doc.layers.push_back(std::move(cl));
        if (!j.brush.isEmpty()) {
            // мазки кистей — на новую чистую страницу (так они переживают «Стереть заново»); разбор шёл без них
            Layer bl = brushLayerOf(orig, clean, j.brush);
            if (!bl.image.isNull())
                doc.layers.push_back(std::move(bl));
            info["brush"] = j.brush;
            info["brushSig"] = QString::fromLatin1(brushSig(j.brush));
        }
        for (Layer &l : j.keep)
            doc.layers.push_back(std::move(l));
        QJsonObject phs;
        for (const Insert::Phrase &p : j.items) {
            QJsonObject o;
            if (!p.item.cleaned.isEmpty()) {
                o["how"] = p.item.cleaned;
                if (p.item.ebox)
                    o["ebox"] = rectJson(*p.item.ebox);
            } else if (p.erase) {
                o["how"] = QStringLiteral("wait");
            }
            if (!o.isEmpty())
                phs[QString::number(p.item.n)] = o;
        }
        int warns = 0;
        for (const Insert::Placed &p : placed) {
            QJsonObject o = phs[QString::number(p.n)].toObject();
            o["warn"] = p.warn;
            o["size"] = p.size;
            o["fits"] = p.fits;
            o["lines"] = QJsonArray::fromStringList(p.lines);
            o["fill"] = p.fill;
            if (!p.stroke.isEmpty()) {
                o["stroke"] = p.stroke;
                o["strokeW"] = p.strokeW;
            }
            if (!p.box.isEmpty())
                o["box"] = rectJson(p.box);
            phs[QString::number(p.n)] = o;
            warns += !p.warn.isEmpty();
            if (p.image.isNull())
                continue;
            Layer l;
            l.id = QStringLiteral("p%1").arg(p.n);
            l.role = QStringLiteral("phrase");
            l.phrase = p.n;
            l.name = layerName(p.n, j.ru.value(p.n));
            l.image = p.image;
            l.pos = p.pos;
            doc.layers.push_back(std::move(l));
            ++res.placed;
        }
        res.waiting = int(waiting.size());
        QJsonArray wa;
        for (int n : waiting)
            wa << n;
        info["phrases"] = phs;
        info["waiting"] = wa;
        info["warns"] = warns;
        info["placed"] = res.placed;
        doc.info = info;
        return res;
    };

    // Записать страницу в проект (в окне); later — ещё доделается умной заливкой, когда она скачается
    auto finishPage = [=](const StartJob &j, PageOut res, int k, int total, bool later) {
        const double secs = timer.elapsed() / 1000.0;
        const int left = total - k;
        post([=, res = std::move(res)] {
            m_pageState.remove(j.page);
            pageStateChanged(j.page);
            for (const Insert::Phrase &p : j.items)
                if (m_phraseRun.contains(p.item.n))
                    m_phraseRun[p.item.n] = QStringLiteral("done");
            if (!res.device.isEmpty())
                m_device = res.device;
            Tally &t = (*tally)[j.pid];
            t = {};
            if (!PageDoc::save(m_project, j.pid, res.doc)) {
                logRun(QStringLiteral("Стр. %1: не записалась в проект").arg(j.page + 1), QStringLiteral("error"));
                t.error = true;
                return;
            }
            done->insert(j.pid);
            m_info.insert(j.pid, res.doc.info);
            t.placed = res.placed;
            t.waiting = res.waiting;
            const QString error = res.doc.info["error"].toString();
            if (!error.isEmpty()) {
                t.error = true;
                logRun(QStringLiteral("Стр. %1: %2").arg(j.page + 1).arg(error), QStringLiteral("error"));
                addMessage(QStringLiteral("Стр. %1: %2").arg(j.page + 1).arg(error), QStringLiteral("error"));
            } else {
                const QJsonObject phs = res.doc.info["phrases"].toObject();
                for (auto it = phs.begin(); it != phs.end(); ++it) {
                    const QString w = it.value().toObject()["warn"].toString();
                    if (!w.isEmpty())
                        addMessage(QStringLiteral("Стр. %1, фраза %2: %3").arg(j.page + 1).arg(it.key(), w), QStringLiteral("warn"));
                }
                logRun(QStringLiteral("Стр. %1: вставлен перевод · %2").arg(j.page + 1).arg(res.placed)
                       + (res.lama ? QStringLiteral(" · умная заливка LaMa стёрла: %1").arg(res.lama) : QString())
                       + (res.qwen ? QStringLiteral(" · Qwen стёр: %1").arg(res.qwen) : QString())
                       + (res.waiting ? (later ? QStringLiteral(" · ждут умную заливку LaMa (скачивается): %1").arg(res.waiting)
                                               : QStringLiteral(" · ждут чистки нейросетью: %1").arg(res.waiting))
                                      : QString()));
            }
            m_busyDone = k;
            m_busyTotal = total;
            m_busyEta = left > 0 ? QStringLiteral("осталось ≈ %1").arg(secondsText(secs / k * left)) : QString();
            emit busyChanged();
            resultRefresh();
        });
    };

    QtConcurrent::run([=] {
        int k = 0, total = int(jobs.size());
        QList<int> later;      // страницы, которые доделает умная заливка, когда скачается
        if (qw.on && jobs.size() > 1) {
            // общие листы: мелкие куски с разных страниц Qwen стирает за один запуск (страницы потом берут готовые куски)
            post([=] { m_busyTitle = QStringLiteral("Готовлю куски для Qwen…"); emit busyChanged(); });
            const QString why = qwenSheets(qw, int(jobs.size()), [=](int i) {
                const StartJob &j = jobs[i];
                QwenPage p{j.page, j.path, {}, {}};
                QImageReader r(j.path);
                r.setAutoTransform(false);
                const QImage img = r.read();
                if (img.isNull())
                    return p;
                p.orig = CvLike::Rgb::from(img);
                QList<int> wait;
                if (!j.reuseClean.isNull() && j.reuseClean.size() == img.size()) {
                    const QJsonObject ph = j.reuseInfo["phrases"].toObject();
                    for (const Insert::Phrase &it : j.items)
                        if (it.erase && ph[QString::number(it.item.n)].toObject()["how"].toString() == QLatin1String("wait"))
                            wait << it.item.n;
                } else {
                    QList<Insert::Phrase> items = j.items;
                    wait = Insert::clean(p.orig, items, fast).waiting;
                }
                for (const Insert::Phrase &it : j.items)
                    if (wait.contains(it.item.n))
                        p.boxes << it.item.bbox;
                return p;
            }, [=](const QString &part, const QRect &rect, Comfy::Step st, double sec) { qwenTick(-1, part, rect, st, sec); },
               cancel, [=](const QString &line) { post([=] { logRun(line); }); });
            post([=] { m_qwenPiece.clear(); m_busyEta.clear(); emit busyChanged(); });
            if (!why.isEmpty() && why != QStringLiteral("Остановлено"))
                post([=] { logRun(QStringLiteral("Qwen: общие листы не стёрлись — %1").arg(why), QStringLiteral("error")); });
        }
        for (int idx = 0; idx < jobs.size(); ++idx) {
            if (cancel->load())
                break;
            const StartJob &j = jobs[idx];
            post([=] {
                m_pageState[j.page] = QStringLiteral("working");
                pageStateChanged(j.page);
                m_busyTitle = QStringLiteral("Стр. %1 из %2 · чистка").arg(j.page + 1).arg(pageCount);
                emit busyChanged();
            });
            const int state = qw.on ? 2 : lama->load();
            PageOut res = doPage(j, state == 2);
            if (cancel->load())
                break;
            const bool wait = !qw.on && res.waiting > 0 && state == 1 && res.doc.info["error"].toString().isEmpty();
            if (wait)
                later << idx;
            finishPage(j, std::move(res), ++k, total, wait);
        }
        if (!later.isEmpty() && !cancel->load()) {
            // всё остальное сделано — ждём умную заливку и доделываем эти страницы
            post([=] {
                m_busyTitle = QStringLiteral("Жду умную заливку LaMa — скачивается");
                m_busyEta.clear();
                for (int idx : later)
                    m_pageState[jobs[idx].page] = QStringLiteral("waiting");
                emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
                emit busyChanged();
            });
            while (lama->load() == 1 && !cancel->load())
                QThread::msleep(100);
            if (lama->load() == 2) {
                total += int(later.size());
                for (int idx : later) {
                    if (cancel->load())
                        break;
                    const StartJob &j = jobs[idx];
                    post([=] {
                        m_pageState[j.page] = QStringLiteral("working");
                        pageStateChanged(j.page);
                        m_busyTitle = QStringLiteral("Стр. %1 из %2 · чистка").arg(j.page + 1).arg(pageCount);
                        emit busyChanged();
                    });
                    PageOut res = doPage(j, true);
                    if (cancel->load())
                        break;
                    finishPage(j, std::move(res), ++k, total, false);
                }
            }
        }
        const bool stopped = cancel->load();
        post([=] {
            for (const StartJob &j : jobs)
                m_pageState.remove(j.page);
            emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
            m_phraseRun.clear();
            m_lamaState.reset();
            // один шаг отмены: документы сделанных страниц — как до «Старт»
            Snapshot s{m_phrases, m_searched, label, m_pasteUndo, {}};
            for (const StartJob &j : jobs)
                if (done->contains(j.pid))
                    s.docs.insert(j.pid, before.value(j.pid));
            if (!s.docs.isEmpty()) {
                m_undo << s;
                if (m_undo.size() > 100)
                    m_undo.removeFirst();
                m_redo.clear();
            }
            setBusy(false);
            const QString time = secondsText(timer.elapsed() / 1000.0);
            const int pagesDone = int(done->size());
            int waitN = 0, errN = 0;
            for (const Tally &t : std::as_const(*tally)) {
                waitN += t.waiting;
                errN += t.error;
            }
            QString text = stopped ? QStringLiteral("%1 остановлен: сделано %2 из %3 стр.").arg(label).arg(pagesDone).arg(jobs.size())
                                   : QStringLiteral("Готово: %1 на %2 стр. за %3").arg(label).arg(pagesDone).arg(time);
            if (waitN > 0)
                text += QStringLiteral(" · %1 %2 %3 чистки нейросетью").arg(waitN)
                            .arg(Translation::plural(waitN, QStringLiteral("фраза"), QStringLiteral("фразы"), QStringLiteral("фраз")))
                            .arg(Translation::plural(waitN, QStringLiteral("ждёт"), QStringLiteral("ждут"), QStringLiteral("ждут")));
            if (errN > 0)
                text += QStringLiteral(" · %1 стр. с ошибкой — подробности в «Сообщениях»").arg(errN);
            logRun(text, stopped || errN ? QStringLiteral("warn") : QStringLiteral("ok"));
            setMessage(text, !stopped && errN == 0);
            resultRefresh();
            emit historyChanged();
            if (!stopped && label == QStringLiteral("«Старт»") && releaseCount() > 0) {
                const QString err = release();   // в конце «Старт» готовые файлы пишутся сами, как в старом Transbik
                if (!err.isEmpty())
                    logRun(QStringLiteral("Готовые файлы не записаны: ") + err, QStringLiteral("error"));
            }
        });
    });
    return {};
}

// ======================================================================== Готовые файлы («Релиз»)
// Формат — как в старом Transbik: PNG и PSD со слоями (у страниц, где «Старт» что-то сделал); страницы без текста
// или без перевода — копия оригинала в PNG. Водяной знак — когда появятся его настройки.

#include "engine/Compositor.h"
#include "engine/Psd.h"
#include "engine/Release.h"
#include <QDesktopServices>
#include <QDir>
#include <QUrl>

struct Chapter::ReleasePlan {
    Release::Plan plan;
    QList<Release::Record> records;
};

QString Chapter::readyDir() const { return m_folder.isEmpty() ? QString() : QDir(m_folder).filePath(QStringLiteral("Transbik/Готово")); }

Chapter::ReleasePlan Chapter::releasePlan() const {
    ReleasePlan rp;
    if (!isOpen())
        return rp;
    QList<Release::Page> pages;
    for (int i = 0; i < m_pages.size(); ++i) {
        const QString pid = m_pids.value(i);
        const QJsonObject info = m_info.value(pid);
        Release::Page p;
        p.pid = pid;
        if (!info.isEmpty() && info["error"].toString().isEmpty()) {
            p.stamp = QStringLiteral("doc:") + info["render"].toString() + QLatin1Char(':') + info["stamp"].toString();
            p.layered = true;
        } else {
            const QFileInfo fi(m_pages[i]);
            p.stamp = QStringLiteral("file:%1:%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
            p.layered = false;
        }
        pages << p;
    }
    for (const Project::Exported &e : m_project.exported())
        rp.records << Release::Record{e.pid, e.ext, e.file, e.stamp};
    const QStringList onDisk = QDir(readyDir()).entryList(QDir::Files);
    const Output o = output();
    rp.plan = Release::plan(pages, o.formats(), rp.records, onDisk, o.psd, o.psdOriginal ? QStringLiteral("original") : QString());
    return rp;
}

// «Релиз» оживает, когда «Старт» сделал хотя бы одну страницу (до этого в «Готово» легли бы одни копии оригиналов)
int Chapter::releaseCount() const { return m_info.isEmpty() ? 0 : releasePlan().plan.pagesToWrite; }

QString Chapter::release() {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (m_busy || m_modelRunning)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    if (m_info.isEmpty())
        return QStringLiteral("Сначала нажми «Старт»");
    const ReleasePlan rp = releasePlan();
    if (rp.plan.empty())
        return QStringLiteral("Готовые файлы уже записаны");
    // документы страниц и картинки их слоёв — заранее, в главном потоке (база проекта — только отсюда)
    auto docs = std::make_shared<QHash<QString, QByteArray>>();
    auto blobs = std::make_shared<QHash<QByteArray, QByteArray>>();
    auto paths = std::make_shared<QHash<QString, QString>>();
    for (int i = 0; i < m_pids.size(); ++i)
        paths->insert(m_pids[i], m_pages[i]);
    QSet<QString> need;
    for (const Release::Write &w : rp.plan.writes)
        need << w.pid;
    for (const QString &pid : std::as_const(need)) {
        if (!m_info.contains(pid))
            continue;
        docs->insert(pid, m_project.doc(pid));
        for (const QByteArray &k : PageDoc::usedBlobs(m_project, pid))
            if (!blobs->contains(k))
                blobs->insert(k, m_project.blob(k));
    }
    const QString dir = readyDir();
    if (!QDir().mkpath(dir))
        return QStringLiteral("Не создаётся папка «%1»").arg(QDir::toNativeSeparators(dir));
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 job = ++m_job;
    m_busyKind = QStringLiteral("release");
    m_busyDone = 0;
    m_busyTotal = int(rp.plan.writes.size());
    setBusy(true, QStringLiteral("Записываю готовые файлы…"));
    logRun(QStringLiteral("Готовые файлы: %1 стр. записать заново").arg(rp.plan.pagesToWrite));
    // слои страницы для готовой картинки и PSD (без оригинала: чистая страница закрывает его целиком;
    // в PSD — по галочке «Оригинал скрытым слоем»)
    auto layersOf = [docs, blobs](const QString &pid, QSize *size, bool withOriginal = false) {
        std::vector<Layer> out;
        PageDoc::Doc doc;
        if (!PageDoc::parse(docs->value(pid), [blobs](const QByteArray &k) { return blobs->value(k); }, doc))
            return out;
        *size = doc.size;
        for (Layer &l : doc.layers)
            if (l.role == QLatin1String("original")) {
                if (withOriginal) {
                    l.name = QStringLiteral("Оригинал");
                    l.visible = false;
                    out.push_back(std::move(l));
                }
            } else {
                if (l.role == QLatin1String("clean"))
                    l.name = QStringLiteral("Чистая страница");
                out.push_back(std::move(l));
            }
        return out;
    };
    auto original = [paths](const QString &pid, Export::Meta *meta) {
        QImageReader r(paths->value(pid));
        r.setAutoTransform(false);
        QImage img = r.read();
        if (meta && !img.isNull()) {
            meta->colorSpace = img.colorSpace();
            meta->dotsPerMeterX = img.dotsPerMeterX();
            meta->dotsPerMeterY = img.dotsPerMeterY();
        }
        return img;
    };
    Release::Render render = [docs, original, layersOf](const QString &pid, Export::Meta *meta) {
        QImage orig = original(pid, meta);
        if (!docs->contains(pid))
            return orig;                         // страница без текста — копия оригинала
        QSize size;
        const std::vector<Layer> layers = layersOf(pid, &size);
        if (layers.empty())
            return orig;
        return Compositor::flatten(layers, size, Qt::transparent, 1);
    };
    const bool psdOriginal = output().psdOriginal;
    Release::RenderPsd renderPsd = [docs, original, layersOf, psdOriginal](const QString &pid, QString *error) {
        QSize size;
        const std::vector<Layer> layers = layersOf(pid, &size, psdOriginal);
        if (layers.empty()) {
            if (error)
                *error = QStringLiteral("нет слоёв страницы");
            return QByteArray();
        }
        Export::Meta meta;
        original(pid, &meta);
        return Psd::write(layers, size, Compositor::flatten(layers, size, Qt::transparent, 1), meta, error);
    };
    QElapsedTimer timer;
    timer.start();
    auto post = [this, job](auto fn) { QMetaObject::invokeMethod(this, [this, job, fn] { if (job == m_job) fn(); }, Qt::QueuedConnection); };
    const Release::Plan plan = rp.plan;
    const QList<Release::Record> records = rp.records;
    QtConcurrent::run([=] {
        const Release::Outcome out = Release::apply(dir, plan, records, render, 0, [=](int done, int total) {
            post([=] { m_busyDone = done; m_busyTotal = total; emit busyChanged(); });
        }, renderPsd);
        post([=] {
            QList<Project::Exported> ex;
            for (const Release::Record &r : out.records)
                ex << Project::Exported{r.pid, r.ext, r.file, r.stamp};
            if (!m_project.setExported(ex))
                qWarning().noquote() << "Список готовых файлов не записался в проект";
            setBusy(false);
            for (const QString &e : out.errors)
                logRun(QStringLiteral("Готовые файлы: ") + e, QStringLiteral("error"));
            // предел веса испортил качество: каких страниц и насколько (сравнение с файлом без предела)
            QStringList slight, strong;
            for (const Release::FileResult &f : out.files) {
                if (!f.ok || f.psd)
                    continue;
                const QString n = QStringLiteral("%1 (%2)").arg(f.number).arg(Export::extension(f.format).toUpper());
                if (f.loss == Export::Loss::Strong || !f.fits)
                    strong << n;
                else if (f.loss == Export::Loss::Slight)
                    slight << n;
            }
            if (!strong.isEmpty())
                logRun(QStringLiteral("Предел веса: качество сильно упало на стр. %1 — подними предел").arg(strong.join(QStringLiteral(", "))), QStringLiteral("warn"));
            if (!slight.isEmpty())
                logRun(QStringLiteral("Предел веса: качество немного упало на стр. %1").arg(slight.join(QStringLiteral(", "))), QStringLiteral("warn"));
            QString text = QStringLiteral("Готовые файлы: записано %1 %2 за %3").arg(out.written)
                               .arg(Translation::plural(out.written, QStringLiteral("файл"), QStringLiteral("файла"), QStringLiteral("файлов")))
                               .arg(secondsText(timer.elapsed() / 1000.0));
            if (!out.ok())
                text += QStringLiteral(" · %1 с ошибкой — подробности в «Сообщениях»").arg(out.errors.size());
            logRun(text, out.ok() ? QStringLiteral("ok") : QStringLiteral("warn"));
            setMessage(text, out.ok());
            emit resultChanged();
            // «Релиз и zip»: готовые файлы записаны — собрать zip
            if (!m_zipAfter.isEmpty()) {
                const QString ext = m_zipAfter;
                m_zipAfter.clear();
                const QString err = buildZip(ext);
                if (!err.isEmpty())
                    emit zipFinished(false, err);
            }
        });
    });
    return {};
}
