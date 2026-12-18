// Шаг 3 «Результат»: «Старт», «Перерисовать», «Стереть заново», показ готовой страницы
#include "Chapter.h"
#include "PageView.h"
#include "core/Settings.h"
#include "core/Translation.h"
#include "engine/Insert.h"
#include "engine/PageDoc.h"
#include "engine/Typeset.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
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
                 !m_settings || m_settings->value(QStringLiteral("clean/fast"), true).toBool()};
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
    for (int i = 0; i < m_pages.size(); ++i) {
        bool any = false;
        for (const Project::Phrase &p : pagePhraseList(i))
            any = any || erases(p, m_sfx);
        if (any && m_info.value(m_pids.value(i))["render"].toString().toLatin1() != renderSig(i))
            ++n;
    }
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
    return m;
}

QVariantMap Chapter::phraseResult(const Project::Phrase &p) const {
    QVariantMap m;
    const QJsonObject ph = m_info.value(p.pid)["phrases"].toObject()[QString::number(p.n)].toObject();
    m[QStringLiteral("how")] = ph["how"].toString();      // fast — стёрто сразу, wait — ждёт нейросети, "" — не стиралась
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
        if (m_view == QLatin1String("clean") && l.role != QLatin1String("clean"))
            continue;          // «Чистая» — без перевода
        layers.push_back(std::move(l));
    }
    view->setExtraLayers(std::move(layers));
}

QString Chapter::start() {
    QList<int> pages;
    for (int i = 0; i < m_pages.size(); ++i) {
        bool any = false;
        for (const Project::Phrase &p : pagePhraseList(i))
            any = any || erases(p, m_sfx);
        if (any && m_info.value(m_pids.value(i))["render"].toString().toLatin1() != renderSig(i))
            pages << i;
    }
    if (pages.isEmpty())
        return QStringLiteral("Все страницы уже готовы");
    return runStart(pages, false, false, QStringLiteral("«Старт»"));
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
};

QString Chapter::runStart(const QList<int> &pages, bool forceClean, bool forceAll, const QString &label) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (m_busy || m_modelRunning)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    const bool fast = !m_settings || m_settings->value(QStringLiteral("clean/fast"), true).toBool();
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
        if (!forceAll && !j.items.isEmpty() && m_info.value(j.pid)["render"].toString().toLatin1() == j.renderSig)
            continue;
        const QByteArray old = m_project.doc(j.pid);
        before.insert(j.pid, old);
        if (!old.isEmpty()) {
            PageDoc::Doc doc;
            if (PageDoc::load(m_project, j.pid, doc)) {
                const bool sameClean = !forceClean && doc.info["clean"].toString().toLatin1() == j.cleanSig;
                for (Layer &l : doc.layers) {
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
    auto stats = std::make_shared<QList<int>>(QList<int>{0, 0, 0, 0});   // страниц, вставлено, ждут нейросети, с ошибкой
    const int pageCount = int(m_pages.size());
    QElapsedTimer timer;
    timer.start();
    auto post = [this, job](auto fn) { QMetaObject::invokeMethod(this, [this, job, fn] { if (job == m_job) fn(); }, Qt::QueuedConnection); };
    QtConcurrent::run([=] {
        int k = 0;
        for (const StartJob &j0 : jobs) {
            if (cancel->load())
                break;
            StartJob j = j0;
            post([=] {
                m_pageState[j.page] = QStringLiteral("working");
                pageStateChanged(j.page);
                m_busyTitle = QStringLiteral("Стр. %1 из %2 · чистка").arg(j.page + 1).arg(pageCount);
                emit busyChanged();
            });
            PageDoc::Doc doc;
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
            int placedN = 0, waitingN = 0;
            if (img.isNull()) {
                info["error"] = QStringLiteral("не читается картинка «%1»").arg(QFileInfo(j.path).fileName());
            } else {
                doc.size = img.size();
                const CvLike::Rgb orig = CvLike::Rgb::from(img);
                CvLike::Rgb clean;
                QList<int> waiting;
                const bool reuse = !j.reuseClean.isNull() && j.reuseClean.size() == img.size();
                if (reuse) {
                    // отпечаток чистки тот же — чистая страница прошлого раза, вставляется только перевод
                    clean = CvLike::Rgb::from(j.reuseClean);
                    const QJsonObject ph = j.reuseInfo["phrases"].toObject();
                    for (Insert::Phrase &p : j.items) {
                        const QJsonObject o = ph[QString::number(p.item.n)].toObject();
                        if (o["how"].toString() == QLatin1String("fast")) {
                            p.item.cleaned = QStringLiteral("fast");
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
                    break;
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
                    ++placedN;
                }
                waitingN = int(waiting.size());
                QJsonArray wa;
                for (int n : waiting)
                    wa << n;
                info["phrases"] = phs;
                info["waiting"] = wa;
                info["warns"] = warns;
                info["placed"] = placedN;
            }
            doc.info = info;
            ++k;
            const double secs = timer.elapsed() / 1000.0;
            const int left = int(jobs.size()) - k;
            post([=, doc = std::move(doc)] {
                m_pageState.remove(j.page);
                pageStateChanged(j.page);
                for (const Insert::Phrase &p : j.items)
                    if (m_phraseRun.contains(p.item.n))
                        m_phraseRun[p.item.n] = QStringLiteral("done");
                if (!PageDoc::save(m_project, j.pid, doc)) {
                    logRun(QStringLiteral("Стр. %1: не записалась в проект").arg(j.page + 1), QStringLiteral("error"));
                    ++(*stats)[3];
                    return;
                }
                done->insert(j.pid);
                m_info.insert(j.pid, doc.info);
                ++(*stats)[0];
                (*stats)[1] += placedN;
                (*stats)[2] += waitingN;
                if (!doc.info["error"].toString().isEmpty()) {
                    ++(*stats)[3];
                    logRun(QStringLiteral("Стр. %1: %2").arg(j.page + 1).arg(doc.info["error"].toString()), QStringLiteral("error"));
                } else {
                    const QJsonObject phs = doc.info["phrases"].toObject();
                    for (auto it = phs.begin(); it != phs.end(); ++it) {
                        const QString w = it.value().toObject()["warn"].toString();
                        if (!w.isEmpty())
                            addMessage(QStringLiteral("Стр. %1, фраза %2: %3").arg(j.page + 1).arg(it.key(), w), QStringLiteral("warn"));
                    }
                    logRun(QStringLiteral("Стр. %1: вставлен перевод · %2").arg(j.page + 1).arg(placedN)
                           + (waitingN ? QStringLiteral(" · ждут чистки нейросетью: %1").arg(waitingN) : QString()));
                }
                m_busyDone = k;
                m_busyEta = left > 0 ? QStringLiteral("осталось ≈ %1").arg(secondsText(secs / k * left)) : QString();
                emit busyChanged();
                resultRefresh();
            });
        }
        const bool stopped = cancel->load();
        post([=] {
            for (const StartJob &j : jobs)
                m_pageState.remove(j.page);
            emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
            m_phraseRun.clear();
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
            const QList<int> &st = *stats;
            QString text = stopped ? QStringLiteral("%1 остановлен: сделано %2 из %3 стр.").arg(label).arg(st[0]).arg(jobs.size())
                                   : QStringLiteral("Готово: %1 на %2 стр. за %3").arg(label).arg(st[0]).arg(time);
            if (st[2] > 0)
                text += QStringLiteral(" · %1 %2 %3 чистки нейросетью").arg(st[2])
                            .arg(Translation::plural(st[2], QStringLiteral("фраза"), QStringLiteral("фразы"), QStringLiteral("фраз")))
                            .arg(Translation::plural(st[2], QStringLiteral("ждёт"), QStringLiteral("ждут"), QStringLiteral("ждут")));
            if (st[3] > 0)
                text += QStringLiteral(" · %1 стр. с ошибкой — подробности в «Сообщениях»").arg(st[3]);
            logRun(text, stopped || st[3] ? QStringLiteral("warn") : QStringLiteral("ok"));
            setMessage(text, !stopped && st[3] == 0);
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
    rp.plan = Release::plan(pages, {Export::Options{}}, rp.records, onDisk, true);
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
    // слои страницы для готовой картинки и PSD (без оригинала: чистая страница закрывает его целиком)
    auto layersOf = [docs, blobs](const QString &pid, QSize *size) {
        std::vector<Layer> out;
        PageDoc::Doc doc;
        if (!PageDoc::parse(docs->value(pid), [blobs](const QByteArray &k) { return blobs->value(k); }, doc))
            return out;
        *size = doc.size;
        for (Layer &l : doc.layers)
            if (l.role != QLatin1String("original")) {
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
    Release::RenderPsd renderPsd = [docs, original, layersOf](const QString &pid, QString *error) {
        QSize size;
        const std::vector<Layer> layers = layersOf(pid, &size);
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
            QString text = QStringLiteral("Готовые файлы: записано %1 %2 за %3").arg(out.written)
                               .arg(Translation::plural(out.written, QStringLiteral("файл"), QStringLiteral("файла"), QStringLiteral("файлов")))
                               .arg(secondsText(timer.elapsed() / 1000.0));
            if (!out.ok())
                text += QStringLiteral(" · %1 с ошибкой — подробности в «Сообщениях»").arg(out.errors.size());
            logRun(text, out.ok() ? QStringLiteral("ok") : QStringLiteral("warn"));
            setMessage(text, out.ok());
            emit resultChanged();
        });
    });
    return {};
}
