#include <QDesktopServices>
#include <QUrl>
#include "Chapter.h"
#include "Models.h"
#include "ThumbProvider.h"
#include "core/ChapterFolder.h"
#include "core/Fingerprint.h"
#include "core/Paths.h"
#include "core/Translation.h"
#include "core/Spell.h"
#include <QClipboard>
#include <QGuiApplication>
#include "core/Settings.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QtConcurrent>
#include <QElapsedTimer>
#include <QImageReader>
#include "engine/TextFind.h"
#include "engine/Ml.h"
#include "core/Download.h"
#include "engine/Numbered.h"
#include <QImageWriter>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSaveFile>
#include <QMutex>
#include <QThreadPool>

Chapter *Chapter::instance() {
    static Chapter *c = new Chapter;
    return c;
}

Chapter *Chapter::create(QQmlEngine *, QJSEngine *) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

Chapter::Chapter(QObject *parent) : QAbstractListModel(parent) {
    // скачалась модель или поставился ComfyUI — чем стирать могло поменяться (кнопка «Чистка: …», страницы для «Старт»)
    for (auto sig : {&Models::readyChanged, &Models::comfyChanged})
        connect(Models::instance(), sig, this, [this] {
            emit cleanerChanged();
            if (isOpen())
                emit resultChanged();
        });
    // идущий «Старт» ждёт умную заливку: скачалась — доделает страницы, нет — фразы подождут
    connect(Models::instance(), &Models::lamaFinished, this, [this](bool ok) {
        if (m_lamaState && m_lamaState->load() == 1)
            m_lamaState->store(ok ? 2 : 3);
        emit resultChanged();
    });
    connect(&m_autosave, &QTimer::timeout, this, [this] { if (m_dirty) save(); });
    // Qwen заранее (прогрев): условия проверяются каждые 5 с
    m_warmTimer.setInterval(5000);
    connect(&m_warmTimer, &QTimer::timeout, this, &Chapter::warmTick);
    m_warmTimer.start();
    // Где остановился (страница и шаг) — это не работа, а место: пишется само через полсекунды,
    // «Есть несохранённое» из-за этого не загорается.
    m_place.setSingleShot(true);
    m_place.setInterval(400);
    connect(&m_place, &QTimer::timeout, this, &Chapter::savePlace);
    m_numTimer.setSingleShot(true);
    m_numTimer.setInterval(1000);
    connect(&m_numTimer, &QTimer::timeout, this, &Chapter::writeNumbered);
    m_readerIdle.setSingleShot(true);
    m_readerIdle.setInterval(120000);
    connect(&m_readerIdle, &QTimer::timeout, this, [this] {
        if (!m_readingCount.isEmpty()) { // ещё читает — подождать
            m_readerIdle.start();
            return;
        }
        m_reader.reset(); // модель чтения выгружается (поток дождётся конца, если что-то ещё идёт)
    });
    // подписи частей зависят от фраз (их число и страницы) и от того, переводятся ли звуки
    connect(this, &Chapter::phrasesChanged, this, &Chapter::partsChanged);
    connect(this, &Chapter::phrasesChanged, this, &Chapter::modelChanged);
    connect(this, &Chapter::sfxChanged, this, &Chapter::modelChanged);
    connect(this, &Chapter::sfxChanged, this, &Chapter::partsChanged);
    connect(&m_prints, &QFutureWatcher<Prints>::finished, this, [this] {
        const Prints r = m_prints.result();
        if (!isOpen() || r.id != m_id)
            return; // пока считались, открыли другую главу
        if (!m_project.setPages(r.pages))
            qWarning().noquote() << "Отпечатки страниц не записались";
    });
}

void Chapter::init(Settings *settings) {
    m_settings = settings;
    connect(settings, &Settings::changed, this, [this](const QString &key) {
        if (key == QLatin1String("save/every"))
            applyAutosave();
        if (key == QLatin1String("clean/fast") || key == QLatin1String("clean/method") || key.startsWith(QLatin1String("comfy/"))) {
            resultRefresh();     // меняет отпечаток чистки: страницы снова ждут «Старт»
            emit cleanerChanged();
        }
        if (key == QLatin1String("spell/words"))
            SpellChecker::instance()->setWords(m_settings->value(key).toStringList());
        if (key == QLatin1String("spell/on"))
            m_spellTimer.start();
        if (key == QLatin1String("translate/perPart"))
            emit partsChanged();
        if (key == QLatin1String("translate/method"))
            emit methodChanged();
    });
    // Проверка ошибок: проверенные тексты и словарь — в data/cache (можно удалить без потерь)
    SpellChecker *sc = SpellChecker::instance();
    sc->init(QDir(Paths::cacheDir()).filePath(QStringLiteral("spell.json")), QDir(Paths::cacheDir()).filePath(QStringLiteral("dict")));
    sc->setWords(settings->value(QStringLiteral("spell/words")).toStringList());
#ifdef TRANSBIK_DEV
    // для проверок: свой адрес «LanguageTool» (недоступный — проверка только словарём, снимки одинаковые)
    if (qEnvironmentVariableIsSet("TRANSBIK_DEV_LT_URL"))
        sc->setUrl(qEnvironmentVariable("TRANSBIK_DEV_LT_URL"));
#endif
    m_spellTimer.setSingleShot(true);
    m_spellTimer.setInterval(0);
    connect(&m_spellTimer, &QTimer::timeout, this, &Chapter::spellRefresh);
    connect(sc, &SpellChecker::changed, &m_spellTimer, qOverload<>(&QTimer::start));
    connect(this, &Chapter::phrasesChanged, &m_spellTimer, qOverload<>(&QTimer::start));
    connect(this, &Chapter::openChanged, &m_spellTimer, qOverload<>(&QTimer::start));
    connect(this, &Chapter::historyChanged, &m_spellTimer, qOverload<>(&QTimer::start));
    connect(this, &Chapter::sfxChanged, &m_spellTimer, qOverload<>(&QTimer::start));
    auto source = [this](const Project::Phrase &p) { return errorsOf(p); };
    m_pagePhrases.setErrorsSource(source);
    m_allPhrases.setErrorsSource(source);
    m_pagePhrases.setResultSource([this](const Project::Phrase &p) { return phraseResult(p); });
    applyAutosave();
}

// Само — каждые 2 минуты по умолчанию; в настройках: каждую 1, 2 или 5 минут или после каждого действия (0).
void Chapter::applyAutosave() {
    const int minutes = m_settings->value(QStringLiteral("save/every"), 2).toInt();
    m_afterEach = minutes == 0;
    if (m_afterEach)
        m_autosave.stop();
    else
        m_autosave.start((minutes == 1 || minutes == 5 ? minutes : 2) * 60 * 1000);
}

QVariant Chapter::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_pages.size())
        return {};
    const QString &p = m_pages[index.row()];
    if (role == NumberRole)
        return index.row() + 1;
    if (role == ThumbRole)
        return ThumbProvider::url(p, QFileInfo(p).lastModified().toMSecsSinceEpoch());
    if (role == StateRole)
        return m_pageState.value(index.row());
    if (role == DoneRole)
        return doneOf(index.row());
    return {};
}

QHash<int, QByteArray> Chapter::roleNames() const { return {{NumberRole, "number"}, {ThumbRole, "thumb"}, {StateRole, "state"}, {DoneRole, "done"}}; }

QString Chapter::open(const QString &id, const QString &folder) {
    if (isOpen() && id == m_id)
        return {}; // эта глава уже открыта — просто вернуться к ней
    const QStringList pages = ChapterFolder::pages(folder);
    if (pages.isEmpty())
        return QStringLiteral("В папке нет картинок");
    close();
    QString err;
    if (!m_project.open(QDir(Paths::projectsDir()).filePath(id), &err)) {
        qWarning().noquote() << "Проект главы не открылся:" << err;
        return QStringLiteral("Проект главы не открылся: ") + err;
    }
    // Страницы получают постоянные номера (pid): работа над страницей не теряется,
    // если файл переименовали или страницы переставили. Отпечаток остаётся прежним, пока файл не менялся.
    QList<Project::Page> scanned;
    for (const QString &p : pages) {
        const QFileInfo fi(p);
        scanned << Project::Page{fi.fileName(), fi.size(), fi.lastModified().toMSecsSinceEpoch(), {}, {}};
    }
    // новая глава (страниц в проекте ещё не было) — форматы готовых файлов спросит окно «Новая глава»;
    // у глав, сделанных до выбора форматов, — умолчания, записываются в проект (дальше их не меняют настройки)
    const bool fresh = m_project.pages().isEmpty();
    m_askFormats = fresh && m_project.meta(QStringLiteral("output")).toString().isEmpty();
    if (!fresh && m_project.meta(QStringLiteral("output")).toString().isEmpty())
        m_project.setMeta(QStringLiteral("output"), QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(outputDefaults(m_settings).toMap())).toJson(QJsonDocument::Compact)));
    emit outputChanged();
    const QList<Project::Page> rec = Project::reconcile(scanned, m_project.pages());
    m_project.setPages(rec);
    m_project.setMeta(QStringLiteral("folder"), folder);

    beginResetModel();
    m_id = id;
    m_folder = folder;
    m_name = QFileInfo(folder).fileName();
    m_pages = pages;
    m_page = qBound(0, m_project.meta(QStringLiteral("page"), 0).toInt(), int(pages.size()) - 1);
    m_step = qBound(1, m_project.meta(QStringLiteral("step"), 1).toInt(), 4);
    m_dirty = false;
    m_pids.clear();
    for (const Project::Page &pg : rec)
        m_pids << pg.pid;
    m_phrases = m_project.phrases();
    m_searched = m_project.searched();
    loadInfo();
    m_runLog.clear();
    m_messages.clear();
    m_view = m_project.meta(QStringLiteral("view"), QStringLiteral("ready")).toString();
    if (m_view == QLatin1String("compare"))
        m_view = QStringLiteral("ready");
    m_numSig.clear();
    m_numOwn.clear();
    {
        const QJsonObject o = QJsonDocument::fromJson(m_project.meta(QStringLiteral("numbered")).toString().toUtf8()).object();
        for (auto it = o.begin(); it != o.end(); ++it)
            m_numSig.insert(it.key(), it.value().toString());
        for (const QJsonValue v : QJsonDocument::fromJson(m_project.meta(QStringLiteral("numberedFiles")).toString().toUtf8()).array())
            m_numOwn << v.toString();
    }
    m_numFailShown = false;
    m_sfx = m_project.meta(QStringLiteral("sfx"), m_settings ? m_settings->value(QStringLiteral("find/sfx"), QStringLiteral("translate")) : QStringLiteral("translate")).toString();
    m_selected = 0;
    m_undo.clear();
    m_redo.clear();
    m_pageState.clear();
    m_message.clear();
    // перевод: часть, последний скопированный текст и «Отменить вставку» — с прошлого раза
    m_part = qMax(0, m_project.meta(QStringLiteral("part"), 0).toInt());
    m_pasteUndo.clear();
    {
        const QJsonObject o = QJsonDocument::fromJson(m_project.meta(QStringLiteral("pasteUndo")).toString().toUtf8()).object();
        for (auto it = o.begin(); it != o.end(); ++it)
            m_pasteUndo.insert(it.key().toInt(), it.value().toString());
        const QJsonObject c = QJsonDocument::fromJson(m_project.meta(QStringLiteral("copied")).toString().toUtf8()).object();
        m_copied.clear();
        for (const QJsonValue v : c.value(QStringLiteral("nums")).toArray())
            m_copied << v.toInt();
        m_copiedName = c.value(QStringLiteral("name")).toString();
    }
    m_pasted.clear();
    m_foreign.clear();
    endResetModel();
    refreshPage(true);
    emit phrasesChanged();
    emit selectedChanged();
    emit sfxChanged();
    emit historyChanged();
    emit messageChanged();
    emit pastedChanged();
    emit shiftNoteChanged();
    emit openChanged();
    emit pageChanged();
    emit stepChanged();
    emit saveStateChanged();
    emit viewChanged();
    emit resultChanged();
    emit logChanged();
    addMessage(QStringLiteral("Глава открыта: %1 стр.").arg(pages.size()), QStringLiteral("info"));
    startPrints(rec);
    m_numTimer.start(); // проверить картинки «С номерами» (папку могли почистить, страницы — поменять)
    return {};
}

void Chapter::startPrints(const QList<Project::Page> &pages) {
    bool need = false;
    for (const Project::Page &pg : pages)
        need = need || pg.hash.isEmpty();
    if (!need)
        return;
    const QString id = m_id, folder = m_folder;
    m_prints.setFuture(QtConcurrent::run([id, folder, pages] {
        Prints out{id, pages};
        for (Project::Page &pg : out.pages)
            if (pg.hash.isEmpty())
                pg.hash = Fingerprint::fileHash(QDir(folder).filePath(pg.file));
        return out;
    }));
}

void Chapter::close() {
    if (!isOpen())
        return;
    warmStop(true);
    if (m_modelRunning) // перевод моделью: готовые части уже записаны
        stop();
    m_runParts.clear();
    // Qwen считает — прервать задание в ComfyUI сразу (свой ComfyUI и так закроется вместе с программой, чужой — нет)
    for (const auto &live : {m_busy ? m_qwenLive : nullptr, m_warming ? m_warmLive : nullptr})
        if (live && !live->url.isEmpty())
            Comfy::interrupt(live->url);
    m_qwenLive.reset();
    m_warmLive.reset();
    if (m_busy) { // глава закрывается — работа останавливается, найденное до этого остаётся
        if (m_cancel)
            m_cancel->store(true);
        ++m_job;
        setBusy(false);
        m_pageState.clear();
    }
    if (m_place.isActive())
        savePlace();
    if (m_dirty)
        save(); // при обычном закрытии несохранённое сохраняется само, без вопроса
    beginResetModel();
    m_project.close();
    m_pages.clear();
    m_pids.clear();
    m_phrases.clear();
    m_searched.clear();
    m_info.clear();
    m_runLog.clear();
    m_messages.clear();
    emit messagesChanged();
    m_numTimer.stop();
    ++m_readEpoch;
    m_readingCount.clear();
    m_fresh.clear();
    m_waiting.clear();
    m_findPending = -1;
    m_pagePhrases.set({});
    m_allPhrases.set({});
    m_pasteUndo.clear();
    m_pasted.clear();
    m_foreign.clear();
    m_copied.clear();
    m_copiedName.clear();
    m_selected = 0;
    m_undo.clear();
    m_redo.clear();
    m_id.clear();
    m_name.clear();
    endResetModel();
    emit openChanged();
}

void Chapter::setPage(int p) {
    p = qBound(0, p, qMax(0, int(m_pages.size()) - 1));
    if (p == m_page)
        return;
    m_page = p;
    emit pageChanged();
    refreshPage(true);
    emit shiftNoteChanged();
    m_place.start();
}

void Chapter::setStep(int s) {
    s = qBound(1, s, 4);
    if (s == m_step)
        return;
    m_step = s;
    emit stepChanged();
    m_place.start();
}

void Chapter::touch() {
    if (!m_dirty) {
        m_dirty = true;
        emit saveStateChanged();
    }
    if (m_afterEach)
        QTimer::singleShot(0, this, &Chapter::save);
}

void Chapter::savePlace() {
    m_place.stop();
    if (isOpen() && !m_project.setMetaMany({{QStringLiteral("page"), m_page}, {QStringLiteral("step"), m_step}}))
        qWarning().noquote() << "Место в главе не записалось";
}

void Chapter::showFolder() {
    if (isOpen() && !QDesktopServices::openUrl(QUrl::fromLocalFile(m_folder)))
        qWarning().noquote() << "Папка главы не открылась:" << m_folder;
}

bool Chapter::save() {
    if (!isOpen())
        return false;
    m_saving = true;
    emit saveStateChanged();
    QJsonObject pasteUndo;
    for (auto it = m_pasteUndo.cbegin(); it != m_pasteUndo.cend(); ++it)
        pasteUndo.insert(QString::number(it.key()), it.value());
    const bool ok = m_project.setFound(m_phrases, m_searched)
                    && m_project.setMetaMany({{QStringLiteral("page"), m_page}, {QStringLiteral("step"), m_step}, {QStringLiteral("sfx"), m_sfx},
                                              {QStringLiteral("pasteUndo"), QString::fromUtf8(QJsonDocument(pasteUndo).toJson(QJsonDocument::Compact))},
                                              {QStringLiteral("saved"), QDateTime::currentDateTime().toString(Qt::ISODate)}});
    m_saving = false;
    if (ok)
        m_dirty = false;
    else
        qWarning().noquote() << "Проект главы не сохранился";
    emit saveStateChanged();
    return ok;
}

// ======================================================================== Шаг 1 «Найти текст»

QList<Project::Phrase> Chapter::pagePhraseList(int page) const {
    QList<Project::Phrase> out;
    const QString pid = m_pids.value(page);
    for (const Project::Phrase &p : m_phrases)
        if (p.pid == pid)
            out << p;
    std::stable_sort(out.begin(), out.end(), [](const Project::Phrase &a, const Project::Phrase &b) { return a.ord < b.ord; });
    return out;
}

void Chapter::refreshPage(bool refilter) {
    QHash<QString, int> pageNo;
    for (int i = 0; i < m_pids.size(); ++i)
        pageNo.insert(m_pids[i], i + 1);
    m_pagePhrases.setContext(sfxTranslate(), pageNo);
    m_allPhrases.setContext(sfxTranslate(), pageNo);
    m_pagePhrases.set(pagePhraseList(m_page), readingSet(), m_fresh, refilter);
    m_allPhrases.set(m_phrases, {}, {}, refilter);
    // выбранная фраза — только с открытой страницы
    if (m_selected && m_pagePhrases.indexOf(m_selected) < 0) {
        m_selected = 0;
        emit selectedChanged();
    }
}

void Chapter::phrasesEdited() {
    refreshPage();
    emit phrasesChanged();
    resultRefresh();   // отпечатки поменялись: страницы могли устареть
    touch();
    m_numTimer.start(); // картинки «С номерами» — через секунду тишины
}

int Chapter::searchedPages() const {
    int n = 0;
    for (const QString &pid : m_pids)
        for (const Project::Searched &s : m_searched)
            if (s.pid == pid) {
                ++n;
                break;
            }
    return n;
}

int Chapter::newPages() const {
    int n = 0;
    for (int i = 0; i < m_pids.size(); ++i) {
        const QFileInfo fi(m_pages.value(i));
        bool same = false;
        for (const Project::Searched &s : m_searched)
            if (s.pid == m_pids[i]) {
                same = s.size == fi.size() && s.mtimeMs == fi.lastModified().toMSecsSinceEpoch();
                break;
            }
        n += !same;
    }
    return n;
}

void Chapter::setSelected(int n) {
    if (n && m_pagePhrases.indexOf(n) < 0) {
        // фраза с другой страницы — перейти на её страницу
        for (const Project::Phrase &p : std::as_const(m_phrases))
            if (p.n == n) {
                const int page = int(m_pids.indexOf(p.pid));
                if (page >= 0) {
                    m_selected = n; // до смены страницы, чтобы refreshPage её не сбросил
                    setPage(page);
                }
                break;
            }
    }
    if (n == m_selected && (n == 0 || m_pagePhrases.indexOf(n) >= 0)) {
        emit selectedChanged();
        return;
    }
    m_selected = m_pagePhrases.indexOf(n) >= 0 ? n : 0;
    emit selectedChanged();
}

void Chapter::selectNext(int step) {
    QList<int> nums;
    for (const Project::Phrase &p : std::as_const(m_phrases))
        nums << p.n;
    std::sort(nums.begin(), nums.end());
    if (nums.isEmpty())
        return;
    int at = int(nums.indexOf(m_selected));
    at = at < 0 ? (step > 0 ? 0 : int(nums.size()) - 1) : qBound(0, at + step, int(nums.size()) - 1);
    setSelected(nums[at]);
}

void Chapter::setSfx(const QString &v) {
    if (v == m_sfx || (v != QLatin1String("translate") && v != QLatin1String("erase") && v != QLatin1String("skip")))
        return;
    m_sfx = v;
    refreshPage(true);
    emit sfxChanged();
    emit phrasesChanged();   // сколько фраз ждут перевода
    touch();
}

void Chapter::setMessage(const QString &text, bool ok) {
    m_message = text;
    m_messageOk = ok;
    m_messageError = false;
    emit messageChanged();
    if (!text.isEmpty())
        addMessage(text, ok ? QStringLiteral("ok") : QStringLiteral("info"));
}

void Chapter::setBusy(bool on, const QString &title) {
    m_busy = on;
    m_busyTitle = title;
    if (!on) {
        m_busyKind.clear();
        m_busyDone = m_busyTotal = 0;
        m_busyEta.clear();
    }
    emit busyChanged();
    emit historyChanged();
    emit pastedChanged();
}

void Chapter::pageStateChanged(int page) {
    if (page >= 0 && page < m_pages.size())
        emit dataChanged(index(page), index(page), {StateRole});
}

void Chapter::remember(const QString &label) {
    m_undo << Snapshot{m_phrases, m_searched, label, m_pasteUndo};
    if (m_undo.size() > 100)
        m_undo.removeFirst();
    m_redo.clear();
    emit historyChanged();
}

void Chapter::restore(const Snapshot &s) {
    // документы страниц («Старт») — как были до шага
    for (auto it = s.docs.cbegin(); it != s.docs.cend(); ++it) {
        if (!m_project.setDoc(it.key(), it.value()))
            qWarning().noquote() << "Документ страницы не вернулся:" << it.key();
        const QJsonObject info = QJsonDocument::fromJson(it.value()).object()["info"].toObject();
        if (info.isEmpty())
            m_info.remove(it.key());
        else
            m_info.insert(it.key(), info);
    }
    if (!s.docs.isEmpty())
        resultRefresh();
    for (auto it = s.docs.cbegin(); it != s.docs.cend(); ++it)
        brushRefresh(it.key());     // слой «Кисти» мог не успеть досчитаться до отмены
    m_phrases = s.phrases;
    m_searched = s.searched;
    m_pasteUndo = s.pasteUndo;
    clearPasted();   // итог вставки уже не про то, что на экране
    refreshPage(true);
    phrasesEdited();
}

void Chapter::undo() {
    if (!canUndo())
        return;
    const Snapshot back = m_undo.takeLast();
    QHash<QString, QByteArray> now;   // документы тех же страниц сейчас — для повтора
    for (auto it = back.docs.cbegin(); it != back.docs.cend(); ++it)
        now.insert(it.key(), m_project.doc(it.key()));
    m_redo << Snapshot{m_phrases, m_searched, back.label, m_pasteUndo, now};
    restore(back);
    setMessage(QStringLiteral("Отменено: %1").arg(back.label));
    emit historyChanged();
}

void Chapter::redo() {
    if (!canRedo())
        return;
    const Snapshot fwd = m_redo.takeLast();
    QHash<QString, QByteArray> now;
    for (auto it = fwd.docs.cbegin(); it != fwd.docs.cend(); ++it)
        now.insert(it.key(), m_project.doc(it.key()));
    m_undo << Snapshot{m_phrases, m_searched, fwd.label, m_pasteUndo, now};
    restore(fwd);
    setMessage(QStringLiteral("Повторено: %1").arg(fwd.label));
    emit historyChanged();
}

void Chapter::setPhraseText(int n, const QString &text) {
    if (m_busy) // пока идёт поиск, фразы не правятся
        return;
    // Сначала снимок для отмены, потом правка по индексу: ссылка, взятая до снимка, писала бы и в снимок (общие данные QList)
    const int i = phraseIndex(n);
    if (i < 0 || m_phrases[i].en == text)
        return;
    remember(QStringLiteral("Текст фразы %1").arg(n));
    m_phrases[i].en = text;
    phrasesEdited();
}

void Chapter::setPhraseKind(int n, const QString &kind) {
    if (m_busy) // пока идёт поиск, фразы не правятся
        return;
    if (kind != QLatin1String("dialog") && kind != QLatin1String("sfx") && kind != QLatin1String("skip"))
        return;
    const int i = phraseIndex(n);
    if (i < 0 || m_phrases[i].kind == kind)
        return;
    remember(QStringLiteral("Тип фразы %1").arg(n));
    m_phrases[i].kind = kind;
    phrasesEdited();
}

int Chapter::phraseIndex(int n) const {
    for (int i = 0; i < m_phrases.size(); ++i)
        if (m_phrases[i].n == n)
            return i;
    return -1;
}

namespace {
QString etaText(double seconds) {
    if (seconds < 60)
        return QStringLiteral("осталось ≈ %1 с").arg(qMax(1, int(std::ceil(seconds / 5.0) * 5)));
    return QStringLiteral("осталось ≈ %1 мин").arg(int(std::ceil(seconds / 60.0)));
}
QString deviceText(const QString &d) { return d; }
}

QString Chapter::findText(bool everything) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (m_busy)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    if (!m_readingCount.isEmpty())
        return QStringLiteral("Подожди, пока прочитается текст в рамке");
    const QString models = Paths::modelsDir();
    if (!Download::ready(models, Download::findModels()))
        return QStringLiteral("models");
    // NVIDIA без дополнения CUDA: сначала предложить (один раз), поиск — после ответа или скачивания
    if (Models::instance()->offerCuda() || Models::instance()->cudaDownloading())
        return QStringLiteral("cuda");
    m_findPending = -1;
    struct Job { int page; QString pid, path; qint64 size, mtime; };
    QList<Job> jobs;
    for (int i = 0; i < m_pages.size(); ++i) {
        const QFileInfo fi(m_pages[i]);
        const qint64 mt = fi.lastModified().toMSecsSinceEpoch();
        bool same = false;
        for (const Project::Searched &s : std::as_const(m_searched))
            if (s.pid == m_pids.value(i)) {
                same = s.size == fi.size() && s.mtimeMs == mt;
                break;
            }
        if (everything || !same)
            jobs << Job{i, m_pids.value(i), m_pages[i], fi.size(), mt};
    }
    if (jobs.isEmpty()) {
        setMessage(QStringLiteral("Новых страниц нет: текст на всех %1 уже найден").arg(m_pages.size()), true);
        return {};
    }
    // Поиск — один шаг истории: Ctrl+Z вернёт главу как до него, со старыми номерами
    remember(everything ? QStringLiteral("Искать заново") : searchedPages() ? QStringLiteral("Найти на новых") : QStringLiteral("Найти текст"));
    QSet<QString> redoPids;
    for (const Job &j : jobs)
        redoPids << j.pid;
    // фразы страниц, где ищем, убираются сразу; номера новых — после самого большого из оставшихся (как в старом Transbik)
    QList<Project::Phrase> kept;
    int next = 1;
    for (const Project::Phrase &p : std::as_const(m_phrases))
        if (!redoPids.contains(p.pid)) {
            kept << p;
            next = qMax(next, p.n + 1);
        }
    m_phrases = kept;
    QList<Project::Searched> seen;
    for (const Project::Searched &s : std::as_const(m_searched))
        if (!redoPids.contains(s.pid))
            seen << s;
    m_searched = seen;
    m_selected = 0;
    emit selectedChanged();
    phrasesEdited();

    for (const Job &j : jobs)
        m_pageState[j.page] = QStringLiteral("waiting");
    emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 job = ++m_job;
    m_busyDone = 0;
    m_busyTotal = int(jobs.size());
    m_device.clear();
    setBusy(true, QStringLiteral("Загружаю модели поиска текста…"));
    setMessage({});
    const bool noSfx = m_sfx == QLatin1String("skip");
    const int pageCount = int(m_pages.size());
    auto cancel = m_cancel;
    auto nextN = std::make_shared<int>(next);
    auto found = std::make_shared<int>(0);
    QElapsedTimer timer;
    timer.start();
    // Результат страницы — в главное окно (по одной странице: найденное появляется сразу)
    auto post = [this, job](auto fn) { QMetaObject::invokeMethod(this, [this, job, fn] { if (job == m_job) fn(); }, Qt::QueuedConnection); };
    QtConcurrent::run([=] {
        TextFind::Finder finder(models);
        if (!finder.ok()) {
            const QString err = finder.error();
            post([=] {
                qWarning().noquote() << "Поиск текста не начался:" << err;
                for (const Job &j : jobs)
                    m_pageState.remove(j.page);
                emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
                setBusy(false);
                setMessage(QStringLiteral("Поиск текста не начался: ") + err);
            });
            return;
        }
        int done = 0;
        for (const Job &j : jobs) {
            if (cancel->load())
                break;
            post([=] {
                m_pageState[j.page] = QStringLiteral("working");
                pageStateChanged(j.page);
                m_busyTitle = QStringLiteral("Поиск текста · стр. %1 из %2").arg(j.page + 1).arg(pageCount);
                emit busyChanged();
            });
            QImageReader reader(j.path);
            reader.setAutoTransform(false);
            const QImage img = reader.read();
            QString err;
            std::vector<TextFind::Phrase> res;
            if (img.isNull())
                err = QStringLiteral("не читается картинка «%1»").arg(QFileInfo(j.path).fileName());
            else
                res = finder.findPage(img, noSfx);
            if (cancel->load())
                break;
            ++done;
            const QString dev = finder.detector() ? finder.detector()->deviceName() : QString();
            const double secs = timer.elapsed() / 1000.0;
            const int left = int(jobs.size()) - done;
            post([=] {
                m_pageState.remove(j.page);
                pageStateChanged(j.page);
                if (!err.isEmpty()) {
                    qWarning().noquote() << "Поиск текста, стр." << j.page + 1 << ":" << err;
                } else {
                    int ord = 0;
                    for (const TextFind::Phrase &f : res) {
                        Project::Phrase p;
                        p.n = (*nextN)++;
                        p.pid = j.pid;
                        p.ord = ord++;
                        p.x = f.x;
                        p.y = f.y;
                        p.w = f.w;
                        p.h = f.h;
                        p.cls = f.cls;
                        p.kind = f.sfx ? QStringLiteral("sfx") : QStringLiteral("dialog");
                        p.en = f.read.text;
                        p.orient = f.read.orient;
                        p.simple = f.simple;
                        p.score = f.read.score;
                        p.det = f.score;
                        m_phrases << p;
                        ++*found;
                    }
                    m_searched << Project::Searched{j.pid, j.size, j.mtime};
                }
                m_busyDone = done;
                m_busyEta = left > 0 ? etaText(secs / done * left) : QString();
                m_device = deviceText(dev);
                emit busyChanged();
                phrasesEdited();
            });
        }
        const bool stopped = cancel->load();
        post([=] {
            for (const Job &j : jobs)
                m_pageState.remove(j.page);
            emit dataChanged(index(0), index(int(m_pages.size()) - 1), {StateRole});
            setBusy(false);
            // главу не держим открытой в памяти моделей: Finder удалится вместе с потоком
            if (stopped)
                setMessage(QStringLiteral("Поиск остановлен: найдено %1 фраз на %2 из %3 стр. Остальное найдёт «Найти на новых», Ctrl+Z вернёт как было")
                               .arg(*found).arg(done).arg(jobs.size()));
            else if (newPages() > 0)
                setMessage(QStringLiteral("Готово: %1 фраз на %2 стр. · %3 стр. новые — нажми «Найти на новых»").arg(m_phrases.size()).arg(m_pages.size()).arg(newPages()), true);
            else
                setMessage(QStringLiteral("Готово: %1 фраз на %2 стр.").arg(m_phrases.size()).arg(m_pages.size()), true);
            // CUDA не заработала: это важнее «Готово» — сказать (один раз за запуск)
            if (const QString note = Models::instance()->cudaNote(); !note.isEmpty())
                setMessage(note);
            qInfo().noquote() << QStringLiteral("Поиск текста: %1 стр. за %2 с, %3, найдено фраз %4").arg(done).arg(timer.elapsed() / 1000.0, 0, 'f', 1)
                                     .arg(m_device.isEmpty() ? QStringLiteral("—") : m_device).arg(*found);
        });
    });
    return {};
}

void Chapter::stop() {
    if (m_modelRunning) {   // перевод моделью: готовые части остаются
        m_model->stop();
        modelFinish({}, true);
        return;
    }
    if (m_busy && m_cancel)
        m_cancel->store(true);
}

// ---------------------------------------------------------------- рамки, поставленные человеком

// Модель чтения и свой поток: чтения идут по одному, по порядку
struct Chapter::Reader {
    QMutex mu;
    std::unique_ptr<TextFind::Finder> finder;
    QString dir;
    QThreadPool pool;
    explicit Reader(const QString &modelsDir) : dir(modelsDir) { pool.setMaxThreadCount(1); }
    ~Reader() { pool.waitForDone(); }
};

int Chapter::nextNumber() const {
    int n = 0;
    for (const Project::Phrase &p : m_phrases)
        n = qMax(n, p.n);
    return n + 1;
}

QSize Chapter::pageSize() const {
    if (m_page < 0 || m_page >= m_pages.size())
        return {};
    QImageReader r(m_pages[m_page]);
    r.setAutoTransform(false); // как при поиске: точки картинки как в файле
    return r.size();
}

QRect Chapter::clampBox(int x, int y, int w, int h) const {
    const QSize ps = pageSize();
    if (ps.width() < 8 || ps.height() < 8)
        return {};
    w = qBound(8, w, ps.width());
    h = qBound(8, h, ps.height());
    x = qBound(0, x, ps.width() - w);
    y = qBound(0, y, ps.height() - h);
    return {x, y, w, h};
}

QSet<int> Chapter::readingSet() const {
    QSet<int> out;
    for (auto it = m_readingCount.cbegin(); it != m_readingCount.cend(); ++it)
        out << it.key();
    return out;
}

namespace {
bool modelsReady(const QString &dir) { return Download::ready(dir, Download::readModels()); }
QString shortText(const QString &t) { return t.size() > 60 ? t.left(57) + QStringLiteral("…") : t; }
}

QString Chapter::startRead(const ReadJob &job) {
    const QString dir = Paths::modelsDir();
    if (!modelsReady(dir)) { // прочитается, когда модели скачаются
        m_waiting << job;
        ++m_readingCount[job.n];
        refreshPage();
        return QStringLiteral("models");
    }
    if (!m_reader || m_reader->dir != dir)
        m_reader = std::make_shared<Reader>(dir);
    m_readerIdle.stop();
    ++m_readingCount[job.n];
    auto reader = m_reader;
    const quint64 epoch = m_readEpoch;
    QPointer<Chapter> self(this);
    reader->pool.start([=] {
        QString text, orient, err;
        double score = 0;
        bool simple = false, ok = false;
        {
            QMutexLocker lock(&reader->mu);
            if (!reader->finder) {
                reader->finder = std::make_unique<TextFind::Finder>(reader->dir, true);
                if (!reader->finder->ok()) {
                    err = reader->finder->error();
                    reader->finder.reset();
                }
            }
            QImageReader ir(job.path);
            ir.setAutoTransform(false);
            const QImage img = err.isEmpty() ? ir.read() : QImage();
            if (err.isEmpty() && img.isNull())
                err = QStringLiteral("не читается картинка «%1»").arg(QFileInfo(job.path).fileName());
            if (err.isEmpty()) {
                const TextFind::Read r = reader->finder->readBox(img, job.box.x(), job.box.y(), job.box.width(), job.box.height());
                text = r.text;
                orient = r.orient;
                score = r.score;
                simple = TextFind::isSimple(img, TextFind::Box{double(job.box.x()), double(job.box.y()), double(job.box.width()),
                                                               double(job.box.height()), job.cls, 0});
                ok = true;
            }
        }
        if (!err.isEmpty())
            qWarning().noquote() << "Чтение текста в рамке:" << err;
        QMetaObject::invokeMethod(self, [=] {
            if (self && epoch == self->m_readEpoch)
                self->readDone(job, text, orient, score, simple, ok);
        }, Qt::QueuedConnection);
    });
    refreshPage();
    return {};
}

void Chapter::readDone(const ReadJob &job, const QString &text, const QString &orient, double score, bool simple, bool ok) {
    if (--m_readingCount[job.n] <= 0)
        m_readingCount.remove(job.n);
    if (m_readingCount.isEmpty()) {
        m_readerIdle.start();
        if (m_findPending >= 0) // поиск ждал, пока прочитаются рамки
            QTimer::singleShot(0, this, &Chapter::startPendingFind);
    }
    const bool got = !text.isEmpty();
    // Прочитанное ложится туда, где у фразы та же рамка и тот же текст, что был до чтения: в главу и в шаги истории,
    // сделанные после этой правки (иначе Ctrl+Z / Ctrl+Y вернули бы рамку без прочитанного текста)
    auto apply = [&](QList<Project::Phrase> &list) {
        for (Project::Phrase &p : list)
            if (p.n == job.n && p.pid == job.pid && QRect(p.x, p.y, p.w, p.h) == job.box) {
                if (ok)
                    p.simple = simple;
                if (p.en == job.before) {
                    if (got) {
                        p.en = text;
                        p.orient = orient;
                        p.score = score;
                    } else if (job.fresh) {
                        p.en = QStringLiteral("?");
                        p.score = 0;
                    }
                }
                return true;
            }
        return false;
    };
    for (Snapshot &sn : m_undo)
        apply(sn.phrases);
    for (Snapshot &sn : m_redo)
        apply(sn.phrases);
    // рамку уже поменяли снова (идёт новое чтение) или отменили — сообщение не нужно
    const bool still = apply(m_phrases) && !m_readingCount.contains(job.n);
    if (!m_readingCount.contains(job.n))
        m_fresh.remove(job.n);
    phrasesEdited();
    if (!still)
        return;
    const QString shown = shortText(m_phrases[phraseIndex(job.n)].en);
    if (job.fresh)
        setMessage(QStringLiteral("Добавлена фраза %1: «%2». Перевод для неё впиши на шаге «Перевод»").arg(job.n).arg(shown), true);
    else
        setMessage(QStringLiteral("Рамка изменена. Текст в ней: «%1»").arg(shown), true);
}

QString Chapter::setPhraseBox(int n, int x, int y, int w, int h) {
    if (m_busy)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    const int i = phraseIndex(n);
    if (i < 0)
        return QStringLiteral("Нет такой фразы");
    const QRect box = clampBox(x, y, w, h);
    if (box.isNull())
        return QStringLiteral("Страница не читается");
    const Project::Phrase &cur = m_phrases[i];
    if (QRect(cur.x, cur.y, cur.w, cur.h) == box)
        return {};
    remember(QStringLiteral("Рамка фразы %1").arg(n));
    Project::Phrase &p = m_phrases[i];
    p.x = box.x();
    p.y = box.y();
    p.w = box.width();
    p.h = box.height();
    p.manual = true; // рамку поправил человек: при чистке программа её почти не расширяет
    const ReadJob job{n, p.pid, m_pages.value(m_page), p.cls, box, p.en, m_fresh.contains(n)};
    phrasesEdited();
    // нет моделей — рамка всё равно сохранена, текст прежний
    const QString r = startRead(job);
    if (r.isEmpty())
        setMessage(QStringLiteral("Читаю текст в новой рамке…"));
    return r;
}

QString Chapter::addPhrase(int x, int y, int w, int h) {
    if (m_busy)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    if (w < 8 || h < 8)
        return QStringLiteral("small");
    const QRect box = clampBox(x, y, w, h);
    if (box.isNull())
        return QStringLiteral("Страница не читается");
    const QString pid = m_pids.value(m_page);
    Project::Phrase p;
    p.n = nextNumber();
    p.pid = pid;
    p.ord = 0;
    for (const Project::Phrase &q : std::as_const(m_phrases))
        if (q.pid == pid)
            p.ord = qMax(p.ord, q.ord + 1); // в конец списка страницы
    p.x = box.x();
    p.y = box.y();
    p.w = box.width();
    p.h = box.height();
    p.cls = QStringLiteral("text_free");
    p.kind = QStringLiteral("dialog");
    p.manual = true;
    remember(QStringLiteral("Добавлена фраза %1").arg(p.n));
    m_phrases << p;
    m_fresh << p.n;
    phrasesEdited();
    setSelected(p.n);
    const QString r = startRead(ReadJob{p.n, pid, m_pages.value(m_page), p.cls, box, QString(), true});
    if (r.isEmpty())
        setMessage(QStringLiteral("Читаю текст в новой рамке…"));
    return r;
}

void Chapter::removePhrase(int n) {
    if (m_busy)
        return;
    const int i = phraseIndex(n);
    if (i < 0)
        return;
    remember(QStringLiteral("Удалена фраза %1").arg(n));
    m_phrases.removeAt(i);
    m_fresh.remove(n);
    if (m_selected == n) {
        m_selected = 0;
        emit selectedChanged();
    }
    phrasesEdited();
    setMessage(QStringLiteral("Фраза %1 удалена. Ctrl+Z — вернуть.").arg(n));
}

void Chapter::findWhenReady(bool everything) {
    if (isOpen())
        m_findPending = everything ? 1 : 0;
}

void Chapter::startPendingFind() {
    if (m_findPending < 0 || !isOpen() || m_busy || !m_readingCount.isEmpty())
        return;
    const bool everything = m_findPending == 1;
    m_findPending = -1;
    const QString err = findText(everything);
    if (err == QLatin1String("cuda")) { // ждём ответа на предложение CUDA или конца скачивания
        m_findPending = everything ? 1 : 0;
        if (!Models::instance()->cudaDownloading())
            emit needCuda();
    } else if (!err.isEmpty() && err != QLatin1String("models"))
        setMessage(err);
}

void Chapter::cudaDone(bool ok, const QString &message) {
    if (!isOpen())
        return;
    setMessage(message, ok);
    startPendingFind(); // не скачалось — поиск всё равно идёт, как раньше
}

void Chapter::modelsDone(bool ok, const QString &message) {
    if (!isOpen())
        return;
    const QList<ReadJob> waiting = m_waiting;
    m_waiting.clear();
    if (!ok) {
        m_findPending = -1;
        // прочитать нечем: рамка остаётся, текст прежний (у новой — «?»)
        for (const ReadJob &j : waiting)
            readDone(j, {}, {}, 0, false, false);
        setMessage(message);
        return;
    }
    setMessage(message, true);
    for (const ReadJob &j : waiting) {
        if (--m_readingCount[j.n] <= 0)
            m_readingCount.remove(j.n);
        startRead(j);
    }
    if (m_readingCount.isEmpty())
        startPendingFind();
}

// ---------------------------------------------------------------- картинки «С номерами»

QString Chapter::numberedDir() const {
    return m_folder.isEmpty() ? QString() : QDir(m_folder).filePath(QStringLiteral("Transbik/С номерами"));
}

void Chapter::writeNumbered() {
    if (!isOpen())
        return;
    if (m_busy) { // идёт поиск: нарисуем, когда закончится
        m_numTimer.start();
        return;
    }
    if (m_numBusy) { // прошлые ещё пишутся — потом ещё раз
        m_numAgain = true;
        return;
    }
    if (m_numFont.isEmpty()) {
        QFile f(QStringLiteral(":/qt/qml/Transbik/assets/fonts/Inter-Bold.ttf"));
        if (f.open(QIODevice::ReadOnly))
            m_numFont = f.readAll();
    }
    struct Job { QString pid, path, out, sig; QList<Numbered::Item> items; };
    QList<Job> jobs;
    QSet<QString> keep;     // имена картинок, которые должны быть
    QSet<QString> searchedPids;
    for (const Project::Searched &sp : std::as_const(m_searched))
        searchedPids << sp.pid;
    const QString dir = numberedDir();
    for (int i = 0; i < m_pages.size(); ++i) {
        const QString pid = m_pids.value(i);
        if (!searchedPids.contains(pid))
            continue; // где не искали — картинки нет
        const QFileInfo fi(m_pages[i]);
        const QString name = fi.completeBaseName() + QStringLiteral(".jpg");
        if (keep.contains(name)) { // «1.png» и «1.jpg» в одной главе — вторая не поместится под тем же именем
            qWarning().noquote() << "С номерами: у двух страниц одно имя" << name;
            continue;
        }
        keep << name;
        QList<Numbered::Item> items;
        QJsonArray sigItems;
        for (const Project::Phrase &p : std::as_const(m_phrases))
            if (p.pid == pid && p.kind != QLatin1String("skip")) {
                items << Numbered::Item{p.n, p.x, p.y, p.w, p.h};
                sigItems << QJsonArray{p.n, p.x, p.y, p.w, p.h};
            }
        // отпечаток: что нарисовано и с какого файла (у файла — размер и время)
        const QString sig = QString::fromUtf8(QJsonDocument(QJsonArray{1, name, fi.size(), fi.lastModified().toMSecsSinceEpoch(), sigItems}).toJson(QJsonDocument::Compact));
        const QString out = QDir(dir).filePath(name);
        if (m_numSig.value(pid) != sig || !QFile::exists(out))
            jobs << Job{pid, m_pages[i], out, sig, items};
    }
    // лишние картинки: страницы убрали, переименовали или там не искали — только те, что записал сам Transbik 2
    QStringList stale, staleNames;
    for (const QString &f : std::as_const(m_numOwn))
        if (!keep.contains(f)) {
            staleNames << f;
            if (QFile::exists(QDir(dir).filePath(f)))
                stale << QDir(dir).filePath(f);
        }
    if (jobs.isEmpty() && staleNames.isEmpty())
        return;
    m_numBusy = true;
    const QByteArray font = m_numFont;
    const quint64 epoch = m_readEpoch;
    QPointer<Chapter> self(this);
    QtConcurrent::run([=] {
        QElapsedTimer t;
        t.start();
        QString err;
        QHash<QString, QString> done;
        QStringList written, removed = staleNames;
        for (const QString &f : stale)
            if (!QFile::remove(f)) {
                removed.removeAll(QFileInfo(f).fileName());
                if (err.isEmpty())
                    err = QStringLiteral("не удаляется «%1»").arg(QDir::toNativeSeparators(f));
            }
        if (!jobs.isEmpty() && !QDir().mkpath(dir))
            err = QStringLiteral("не создаётся папка «%1»").arg(QDir::toNativeSeparators(dir));
        for (const Job &j : jobs) {
            if (!err.isEmpty() && done.isEmpty() && err.startsWith(QStringLiteral("не создаётся")))
                break;
            QImageReader r(j.path);
            r.setAutoTransform(false); // рамки — в точках файла, как при поиске
            const QImage page = r.read();
            if (page.isNull()) {
                if (err.isEmpty())
                    err = QStringLiteral("не читается картинка «%1»").arg(QFileInfo(j.path).fileName());
                continue;
            }
            const QImage img = Numbered::render(page, j.items, font);
            // целиком или никак: недописанный файл не появится (сначала временный, потом подмена)
            QSaveFile file(j.out);
            QImageWriter w(&file, "jpg");
            w.setQuality(Numbered::kJpegQuality);
            if (!file.open(QIODevice::WriteOnly) || !w.write(img) || !file.commit()) {
                if (err.isEmpty())
                    err = QStringLiteral("не записывается «%1»: %2").arg(QDir::toNativeSeparators(j.out), file.errorString().isEmpty() ? w.errorString() : file.errorString());
                continue;
            }
            done.insert(j.pid, j.sig);
            written << QFileInfo(j.out).fileName();
        }
        const qint64 ms = t.elapsed();
        QMetaObject::invokeMethod(self, [=] {
            if (!self)
                return;
            self->m_numBusy = false;
            if (epoch != self->m_readEpoch || !self->isOpen())
                return; // главу закрыли
            for (auto it = done.cbegin(); it != done.cend(); ++it)
                self->m_numSig.insert(it.key(), it.value());
            for (const QString &f : removed)
                self->m_numOwn.remove(f);
            for (const QString &f : written)
                self->m_numOwn << f;
            QJsonArray own;
            QStringList ownSorted(self->m_numOwn.cbegin(), self->m_numOwn.cend());
            ownSorted.sort();
            for (const QString &f : ownSorted)
                own << f;
            self->m_project.setMeta(QStringLiteral("numberedFiles"), QString::fromUtf8(QJsonDocument(own).toJson(QJsonDocument::Compact)));
            QJsonObject o;
            for (auto it = self->m_numSig.cbegin(); it != self->m_numSig.cend(); ++it)
                o.insert(it.key(), it.value());
            self->m_project.setMeta(QStringLiteral("numbered"), QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
            qInfo().noquote() << QStringLiteral("С номерами: %1 стр. за %2 мс, удалено своих лишних %3").arg(done.size()).arg(ms).arg(stale.size() - (staleNames.size() - removed.size()));
            if (!err.isEmpty()) {
                qWarning().noquote() << "С номерами:" << err;
                if (!self->m_numFailShown) { // сказать один раз, не на каждую правку
                    self->m_numFailShown = true;
                    self->setMessage(QStringLiteral("Не получилось записать картинки «С номерами»: %1").arg(err));
                }
            } else {
                self->m_numFailShown = false;
            }
            if (self->m_numAgain) {
                self->m_numAgain = false;
                self->m_numTimer.start();
            }
        }, Qt::QueuedConnection);
    });
}

// ======================================================================== Шаг 2 «Перевод»

int Chapter::perPart() const { return qBound(1, m_settings ? m_settings->value(QStringLiteral("translate/perPart"), 10).toInt() : 10, 50); }

QList<QList<int>> Chapter::partPages() const {
    QList<Translation::Page> pages;
    for (int i = 0; i < m_pids.size(); ++i)
        pages << Translation::Page{i + 1, {}, pagePhraseList(i)};
    return Translation::parts(pages, perPart(), sfxTranslate());
}

int Chapter::toTranslate() const {
    int n = 0;
    for (const Project::Phrase &p : m_phrases)
        n += Translation::needs(p, sfxTranslate());
    return n;
}

int Chapter::untranslated() const {
    int n = 0;
    for (const Project::Phrase &p : m_phrases)
        n += Translation::needs(p, sfxTranslate()) && !Translation::translated(p);
    return n;
}

namespace {
QString pagesText(const QList<int> &pages) {   // номера страниц с 1: «стр. 5» или «стр. 1–10»
    if (pages.isEmpty())
        return {};
    return pages.size() == 1 ? QStringLiteral("стр. %1").arg(pages.first()) : QStringLiteral("стр. %1–%2").arg(pages.first()).arg(pages.last());
}
QString phrasesText(int n) { return QStringLiteral("%1 %2").arg(n).arg(Translation::plural(n, QStringLiteral("фраза"), QStringLiteral("фразы"), QStringLiteral("фраз"))); }
// номера коротко, не больше 30 (дальше «…»)
QString numbersText(const QList<int> &nums) {
    return Translation::ranges(nums.mid(0, 30)) + (nums.size() > 30 ? QStringLiteral("…") : QString());
}
}

QStringList Chapter::parts() const {
    QStringList out;
    const QList<QList<int>> parts = partPages();
    for (int k = 0; k < parts.size(); ++k) {
        QList<int> pages;
        int count = 0;
        for (int i : parts[k]) {
            pages << i + 1;
            for (const Project::Phrase &p : pagePhraseList(i))
                count += Translation::needs(p, sfxTranslate());
        }
        out << QStringLiteral("Часть %1 из %2 · %3 · %4").arg(k + 1).arg(parts.size()).arg(pagesText(pages), phrasesText(count));
    }
    return out;
}

void Chapter::setPart(int p) {
    p = qMax(0, p);
    if (p == m_part)
        return;
    m_part = p;
    emit partsChanged();
    if (isOpen())
        m_project.setMeta(QStringLiteral("part"), m_part);   // место, а не работа: «несохранённое» не загорается
}

QString Chapter::copyText(bool onlyMissing) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    QList<Translation::Page> pages;
    for (int i = 0; i < m_pids.size(); ++i)
        pages << Translation::Page{i + 1, QFileInfo(m_pages.value(i)).completeBaseName() + QStringLiteral(".jpg"), pagePhraseList(i)};
    QList<int> part;
    QString name;
    if (onlyMissing) {
        for (int i = 0; i < pages.size(); ++i)
            part << i;
        name = QStringLiteral("текста «Только без перевода»");
    } else {
        const QList<QList<int>> parts = Translation::parts(pages, perPart(), sfxTranslate());
        if (!parts.isEmpty()) {
            const int k = qBound(0, m_part, int(parts.size()) - 1);
            part = parts[k];
            name = QStringLiteral("части %1").arg(k + 1);
        }
    }
    const QString prompt = m_settings ? m_settings->value(QStringLiteral("translate/prompt")).toString() : QString();
    const Translation::Copy c = Translation::copyText(pages, part, onlyMissing, sfxTranslate(), prompt);
    if (c.text.isEmpty()) {
        const QString why = onlyMissing ? QStringLiteral("Фраз без перевода нет — всё переведено.") : QStringLiteral("Нет текста для перевода");
        setMessage(why, onlyMissing);
        return why;
    }
    if (QClipboard *cb = QGuiApplication::clipboard())
        cb->setText(c.text);
    m_copied = QSet<int>(c.numbers.cbegin(), c.numbers.cend());
    m_copiedName = name;
    QJsonArray nums;
    for (int n : c.numbers)
        nums << n;
    m_project.setMeta(QStringLiteral("copied"), QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("nums"), nums}, {QStringLiteral("name"), name}}).toJson(QJsonDocument::Compact)));
    setMessage(QStringLiteral("Скопировано: %1, %2. Теперь вставь текст в ChatGPT.").arg(phrasesText(c.count), pagesText(c.pages)), true);
    qInfo().noquote() << QStringLiteral("Перевод: скопировано %1 фраз (%2), %3 знаков").arg(c.count).arg(name).arg(c.text.size());
    return {};
}

void Chapter::clearPasted() {
    if (m_pasted.isEmpty() && m_foreign.isEmpty())
        return;
    m_pasted.clear();
    m_foreign.clear();
    emit pastedChanged();
    emit shiftNoteChanged();
}

void Chapter::translationEdited(bool refilter) {
    refreshPage(refilter);
    emit phrasesChanged();
    touch();
}

void Chapter::pasteAnswer(const QString &answer) {
    if (!isOpen() || m_busy)
        return;
    QList<Project::Phrase> next = m_phrases;
    Translation::Pasted r = Translation::paste(next, answer, sfxTranslate(), m_copied);
    // Как в макете: «без перевода» — только среди скопированных фраз (старый Transbik перечислял всю главу)
    if (!m_copied.isEmpty())
        r.missing.removeIf([this](int n) { return !m_copied.contains(n); });
    QVariantMap out;
    if (r.got == 0) {
        out = {{"kind", "error"}, {"title", QString()}, {"lines", QVariantList{QVariantMap{{"text", QStringLiteral("Не нашёл в тексте строк вида «1. перевод».")}, {"dim", false}}}}};
        m_pasted = out;
        m_foreign.clear();
        emit pastedChanged();
        emit shiftNoteChanged();
        return;
    }
    if (!r.before.isEmpty()) {
        remember(QStringLiteral("Вставка перевода"));
        m_phrases = next;
        m_pasteUndo = r.before;
    }
    m_foreign = QSet<int>(r.foreign.cbegin(), r.foreign.cend());

    // Итог. <w>…</w> — номера, выделенные жёлтым
    QString pageOfMissing;
    if (!r.missing.isEmpty()) {
        QSet<QString> pids;
        for (const Project::Phrase &p : std::as_const(m_phrases))
            if (r.missing.contains(p.n))
                pids << p.pid;
        if (pids.size() == 1)
            pageOfMissing = QStringLiteral(" на стр. %1").arg(m_pids.indexOf(*pids.cbegin()) + 1);
    }
    const QString missing = r.missing.isEmpty() ? QString()
                            : r.missing.size() == 1 ? QStringLiteral("Без перевода осталась 1: <w>№ %1</w>%2.").arg(r.missing.first()).arg(pageOfMissing)
                                                    : QStringLiteral("Без перевода остались: <w>№ %1</w>%2.").arg(numbersText(r.missing), pageOfMissing);
    const QString accepted = QStringLiteral("%1 %2.").arg(Translation::plural(r.matched, QStringLiteral("Принята"), QStringLiteral("Принято"), QStringLiteral("Принято")), phrasesText(r.matched));
    const bool warn = r.suspicious || !r.replaced.isEmpty() || !r.unknown.isEmpty();
    QVariantList lines;
    auto line = [&](const QString &t, bool dim) { lines << QVariantMap{{"text", t}, {"dim", dim}}; };
    if (!warn) {
        line(accepted + QLatin1Char(' ') + (missing.isEmpty() ? QStringLiteral("Переведено всё.") : missing), false);
    } else {
        line(accepted + (r.suspicious ? QStringLiteral(" У %1 из них длина перевода не похожа на оригинал.").arg(r.odd) : QString()), false);
        if (!r.replaced.isEmpty())
            line(QStringLiteral("Заменён уже готовый перевод у %1 (№ %2) — похоже, ChatGPT начал нумерацию с 1.")
                     .arg(QStringLiteral("%1 %2").arg(r.replaced.size()).arg(Translation::plural(int(r.replaced.size()), QStringLiteral("фразы"), QStringLiteral("фраз"), QStringLiteral("фраз"))),
                          numbersText(r.replaced)), false);
        if (!r.unknown.isEmpty())
            line(QStringLiteral("В ответе есть номера, которых нет в главе: %1.").arg(numbersText(r.unknown)), false);
        if (!missing.isEmpty())
            line(QString(missing).remove(QStringLiteral("<w>")).remove(QStringLiteral("</w>")), true);
        if (!m_pasteUndo.isEmpty())
            line(QStringLiteral("«Отменить вставку» вернёт перевод, каким он был до неё."), true);
    }
    m_pasted = {{"kind", warn ? "warn" : "ok"}, {"title", r.suspicious ? QStringLiteral("ПОХОЖЕ, ПЕРЕВОД НЕ СОВПАДАЕТ С НОМЕРАМИ") : QString()}, {"lines", lines}};
    qInfo().noquote() << QStringLiteral("Перевод: вставка — строк %1, принято %2, без перевода %3, заменено %4, не похоже по длине %5 из %6, чужих номеров %7, не из скопированного %8")
                             .arg(r.got).arg(r.matched).arg(r.missing.size()).arg(r.replaced.size()).arg(r.odd).arg(r.compared).arg(r.unknown.size()).arg(r.foreign.size());
    if (warn)
        setMessage(QStringLiteral("%1 — проверь предупреждение слева").arg(accepted.chopped(1)));
    else
        setMessage({});
    translationEdited(true);
    emit pastedChanged();
    emit shiftNoteChanged();
}

void Chapter::undoPaste() {
    if (!isOpen() || m_busy || m_pasteUndo.isEmpty())
        return;
    remember(QStringLiteral("Отмена вставки"));
    int k = 0;
    for (Project::Phrase &p : m_phrases) {
        const auto it = m_pasteUndo.constFind(p.n);
        if (it != m_pasteUndo.cend()) {
            p.ru = *it;
            ++k;
        }
    }
    m_pasteUndo.clear();
    m_foreign.clear();
    m_pasted = {{"kind", "ok"}, {"title", QString()},
                {"lines", QVariantList{QVariantMap{{"text", QStringLiteral("Вставка отменена: %1 %2.")
                                                               .arg(Translation::plural(k, QStringLiteral("возвращена"), QStringLiteral("возвращено"), QStringLiteral("возвращено")), phrasesText(k))},
                                                   {"dim", false}}}}};
    setMessage({});
    translationEdited(true);
    emit pastedChanged();
    emit shiftNoteChanged();
}

void Chapter::setTranslation(int n, const QString &text) {
    if (m_busy)
        return;
    const QString t = text.trimmed();
    const int i = phraseIndex(n);
    if (i < 0 || m_phrases[i].ru == t)
        return;
    remember(QStringLiteral("Перевод фразы %1").arg(n));
    m_phrases[i].ru = t;
    translationEdited();
}

QString Chapter::shiftNote() const {
    if (m_foreign.isEmpty())
        return {};
    QList<int> here;
    for (const Project::Phrase &p : pagePhraseList(m_page))
        if (m_foreign.contains(p.n))
            here << p.n;
    if (here.isEmpty())
        return {};
    return here.size() == 1 ? QStringLiteral("На этой странице видно, что перевод съехал: фразе %1 досталась строка из %2.").arg(here.first()).arg(m_copiedName)
                            : QStringLiteral("На этой странице видно, что перевод съехал: фразам %1 достались строки из %2.").arg(Translation::ranges(here), m_copiedName);
}

void Chapter::showNumbered() {
    if (!isOpen())
        return;
    const QString dir = numberedDir();
    if (!QFileInfo::exists(dir)) {
        setMessage(QStringLiteral("Картинок с номерами ещё нет — они появятся после поиска текста"));
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
        qWarning().noquote() << "Папка «С номерами» не открылась:" << dir;
}

#ifdef TRANSBIK_DEV
QString Chapter::devTranslateDemo(bool part2) {
    if (!isOpen() || m_pids.size() < 12)
        return {};
    // {страница, вид, оригинал, перевод}; вид: d — реплика, s — звук, k — не трогать; перевод «-» — как в оригинале
    struct Row { int page; char kind; const char *en; const char *ru; };
    static const Row rows[] = {
        {1, 'd', "WAIT UP!", "ПОДОЖДИ!"}, {1, 'd', "WE'RE GOING TO BE LATE AGAIN.", "МЫ ОПЯТЬ ОПОЗДАЕМ."}, {1, 's', "SPLASH", "ПЛЮХ"}, {1, 'd', "LOOK AT THE SKY.", "ПОСМОТРИ НА НЕБО."},
        {2, 'd', "SO WHAT?", "И ЧТО?"}, {2, 'd', "IT'S GOING TO POUR.", "СЕЙЧАС ХЛЫНЕТ."}, {2, 'd', "CLOSED", "-"}, {2, 'k', "©2026 STUDIO", ""},
        {3, 'd', "HEY! WHERE ARE YOU GOING?!", "ЭЙ! ТЫ КУДА СОБРАЛСЯ?!"}, {3, 'd', "IT'S ABOUT TO RAIN...", "ДОЖДЬ ВОТ-ВОТ НАЧЕНТСЯ..."}, {3, 's', "BOOM!", "БУМ!"}, {3, 'd', "I KNOW. I'LL BE QUICK.", "ЗНАЮ. Я БЫСТРО."},
        {4, 'd', "FINE, GO.", "ЛАДНО, ИДИ."}, {4, 'd', "BUT TAKE THE UMBRELLA, YOU IDIOT!", "НО ВОЗЬМИ ЗОНТ ДУРАК!"}, {4, 's', "SLAM", "ХЛОП"}, {4, 'd', "...THANKS.", "...СПАСИБО."},
        {5, 'd', "WHERE IS HE?", "ГДЕ ОН?"}, {5, 'd', "HE SAID FIVE MINUTES.", "ОН СКАЗАЛ, ПЯТЬ МИНУТ."}, {5, 's', "DRIP", "КАП"}, {5, 'd', "TYPICAL.", "КАК ВСЕГДА."},
        {6, 'd', "THE BUS IS LEAVING!", "АВТОБУС УХОДИТ!"}, {6, 's', "VROOM", "ВРУМ"}, {6, 'd', "NO, NO, NO!", "НЕТ, НЕТ, НЕТ!"},
        {7, 'd', "GREAT. JUST GREAT.", "ОТЛИЧНО. ПРОСТО ОТЛИЧНО."}, {7, 'd', "NEED A RIDE?", "ПОДВЕЗТИ?"}, {7, 'd', "YOU AGAIN?", "ОПЯТЬ ТЫ?"}, {7, 's', "HONK", "БИП"},
        {8, 'd', "GET IN BEFORE YOU DROWN.", "САДИСЬ, ПОКА НЕ УТОНУЛ."}, {8, 'd', "FINE.", "ЛАДНО."}, {8, 's', "THUD", "БУХ"},
        {9, 'd', "YOU'RE SOAKED.", "ТЫ ВЕСЬ МОКРЫЙ."}, {9, 'd', "I NOTICED.", "Я ЗАМЕТИЛ."}, {9, 'd', "HERE, TAKE THIS.", "ВОТ, ДЕРЖИ."}, {9, 's', "RUSTLE", "ШУРХ"},
        {10, 'd', "WHERE TO?", "КУДА ЕДЕМ?"}, {10, 'd', "HOME. PLEASE.", "ДОМОЙ. ПОЖАЛУЙСТА."}, {10, 's', "SWISH", "ШУХ"},
        {11, 'd', "YOU'RE ALL WET.", "ТЫ ВЕСЬ ПРОМОК."}, {11, 'd', "I TOLD YOU SO.", "Я ЖЕ ГОВОРИЛА."}, {11, 's', "PITTER-PATTER", "КАП-КАП"}, {11, 'd', "GIVE ME A TOWEL.", "ДАЙ ПОЛОТЕНЦЕ."}, {11, 'd', "THANKS...", "СПАСИБО..."}, {11, 'd', "WHAT WOULD I DO WITHOUT YOU?", "ЧТО БЫ Я БЕЗ ТЕБЯ ДЕЛАЛ?"},
        {12, 'd', "GET WET, PROBABLY.", "ПРОМОК БЫ, НАВЕРНОЕ."}, {12, 'd', "VERY FUNNY.", "ОЧЕНЬ СМЕШНО."}, {12, 's', "YAWN", "ЗЕВ"}, {12, 'd', "GOOD NIGHT.", "СПОКОЙНОЙ НОЧИ."}, {12, 'd', "SEE YOU TOMORROW!", "ДО ЗАВТРА!"},
    };
    // места рамок на странице — доли ширины и высоты, как у четырёх фраз в макете
    static const double at[4][4] = {{0.11, 0.07, 0.36, 0.085}, {0.59, 0.2, 0.32, 0.07}, {0.08, 0.53, 0.35, 0.12}, {0.54, 0.52, 0.34, 0.085}};
    remember(QStringLiteral("Проверка: фразы из макета"));
    m_phrases.clear();
    m_searched.clear();
    QString answer;
    int n = 0, onPage = 0, lastPage = 0;
    for (const Row &r : rows) {
        onPage = r.page == lastPage ? onPage + 1 : 0;
        lastPage = r.page;
        const QSize size = QImageReader(m_pages[r.page - 1]).size();
        const double *f = at[onPage % 4];
        Project::Phrase p;
        p.n = ++n;
        p.pid = m_pids[r.page - 1];
        p.ord = onPage;
        p.x = int(f[0] * size.width()); p.y = int(f[1] * size.height()); p.w = int(f[2] * size.width()); p.h = int(f[3] * size.height());
        if (onPage >= 4)   // пятая и шестая фразы — ниже четвёртой (как на тестовых страницах, tools/make_test_data.py)
            p.y += (onPage - 3) * int(0.16 * size.height());
        p.cls = r.kind == 's' || r.kind == 'k' ? QStringLiteral("text_free") : QStringLiteral("text_bubble");   // звуки — поверх рисунка
        if (r.kind == 's' || r.kind == 'k') {
            // надпись поверх рисунка — рамка вплотную к буквам, как ставит детектор (в макете место шире букв)
            const QImage img = QImage(m_pages[r.page - 1]).convertToFormat(QImage::Format_RGB888);
            int x0 = p.x + p.w, y0 = p.y + p.h, x1 = p.x, y1 = p.y;
            for (int y = std::max(0, p.y); y < std::min(img.height(), p.y + p.h); ++y) {
                const uchar *row = img.constScanLine(y);
                for (int x = std::max(0, p.x); x < std::min(img.width(), p.x + p.w); ++x) {
                    const uchar *c = row + x * 3;
                    if (std::abs(c[0] - 250) + std::abs(c[1] - 248) + std::abs(c[2] - 242) > 60)   // не фон страницы
                        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
                }
            }
            if (x0 < x1 && y0 < y1)
                p.x = x0 - 6, p.y = y0 - 6, p.w = x1 - x0 + 12, p.h = y1 - y0 + 12;
        }
        p.kind = r.kind == 's' ? QStringLiteral("sfx") : r.kind == 'k' ? QStringLiteral("skip") : QStringLiteral("dialog");
        p.en = QString::fromUtf8(r.en);
        p.orient = QStringLiteral("h");
        p.score = p.det = 0.95;
        if (part2 && r.page >= 11)
            p.ru = QString::fromUtf8(r.ru);
        m_phrases << p;
        if (*r.ru && n != 12 && r.page <= 10)
            answer += QStringLiteral("%1. %2\n").arg(n).arg(QString::fromUtf8(r.ru));
    }
    for (int i = 0; i < m_pids.size(); ++i) {
        const QFileInfo fi(m_pages[i]);
        m_searched << Project::Searched{m_pids[i], fi.size(), fi.lastModified().toMSecsSinceEpoch()};
    }
    m_selected = 0;
    emit selectedChanged();
    phrasesEdited();
    return answer;
}
#endif

// ---------------------------------------------------------------- Проверка ошибок в переводе

bool Chapter::spellOn() const { return !m_settings || m_settings->value(QStringLiteral("spell/on"), true).toBool(); }

QVariantList Chapter::errorsOf(const Project::Phrase &p) const {
    QVariantList out;
    // как в старом Transbik: проверяются только реплики (звуки — свои слова, «не трогать» без перевода)
    if (!spellOn() || p.kind != QLatin1String("dialog") || p.ru.isEmpty() || p.ru == QLatin1String("-"))
        return out;
    for (const Spell::Error &e : SpellChecker::instance()->errors(p.ru))
        out << QVariantMap{{"o", e.o}, {"l", e.l}, {"kind", e.kind}, {"what", e.what}, {"msg", e.msg}, {"fix", e.fix}, {"word", p.ru.mid(e.o, e.l)}};
    return out;
}

void Chapter::spellRefresh() {
    QVariantList list;
    if (isOpen() && spellOn()) {
        QStringList texts;
        for (const Project::Phrase &p : std::as_const(m_phrases))
            if (p.kind == QLatin1String("dialog") && !p.ru.isEmpty() && p.ru != QLatin1String("-"))
                texts << p.ru;
        SpellChecker::instance()->check(texts);
        for (const Project::Phrase &p : std::as_const(m_phrases)) {
            const int page = int(m_pids.indexOf(p.pid)) + 1;
            for (const QVariant &v : errorsOf(p)) {
                QVariantMap e = v.toMap();
                e.insert(QStringLiteral("n"), p.n);
                e.insert(QStringLiteral("page"), page);
                list << e;
            }
        }
        std::stable_sort(list.begin(), list.end(), [](const QVariant &a, const QVariant &b) { return a.toMap().value("n").toInt() < b.toMap().value("n").toInt(); });
    }
    m_pagePhrases.refreshErrors();
    m_allPhrases.refreshErrors();
    if (list != m_spellList) {
        m_spellList = list;
        emit spellChanged();
    }
}

void Chapter::applyFix(int n, int o, int l, const QString &fix) {
    const int i = phraseIndex(n);
    if (i < 0 || o < 0 || o + l > m_phrases[i].ru.size())
        return;
    QString ru = m_phrases[i].ru;
    ru.replace(o, l, fix);
    setTranslation(n, ru);
}

void Chapter::ignoreWord(const QString &word) {
    const QString w = word.trimmed().toLower();
    if (w.isEmpty() || !m_settings)
        return;
    QStringList words = m_settings->value(QStringLiteral("spell/words")).toStringList();
    if (words.contains(w))
        return;
    words << w;
    words.sort();
    m_settings->setValue(QStringLiteral("spell/words"), words);   // сам словарь обновится по сигналу настроек
}

void Chapter::showSpellError(int n, const QString &word) {
    const int i = phraseIndex(n);
    if (i < 0)
        return;
    const int page = int(m_pids.indexOf(m_phrases[i].pid));
    if (page >= 0 && page != m_page)
        setPage(page);
    setSelected(n);
    setMessage(QStringLiteral("Ошибка в № %1: «%2» — правая кнопка по слову").arg(n).arg(word));
}

// ---------------------------------------------------------------- Перевод моделью

namespace {
ModelApi::Config modelConfig(Settings *s) {
    ModelApi::Config c;
    if (!s)
        return c;
    c.url = s->value(QStringLiteral("model/url")).toString();
    c.model = s->value(QStringLiteral("model/name")).toString();
    c.key = Secret::unprotect(s->value(QStringLiteral("model/key")).toString());
    c.system = s->value(QStringLiteral("translate/prompt")).toString();   // своё задание — для ChatGPT и модели
    return c;
}
}

struct Chapter::ModelRun {
    QList<QList<ModelApi::Page>> batches;
    int k = 0;                      // какая часть переводится
    int done = 0, total = 0, matched = 0;
    QList<int> missing;
    bool retry = false;             // идёт повторный вопрос о пропущенных номерах
    QHash<int, QString> got;        // ответ по текущей части
    bool remembered = false;        // шаг истории «Перевод моделью» уже есть
    QElapsedTimer timer;
};

QList<QList<ModelApi::Page>> Chapter::modelBatches() const {
    QList<ModelApi::Page> pages;
    for (int i = 0; i < m_pids.size(); ++i) {
        ModelApi::Page p{i + 1, {}};
        for (const Project::Phrase &f : pagePhraseList(i))
            if (Translation::needs(f, sfxTranslate()) && !f.en.trimmed().isEmpty() && f.ru.isEmpty())
                p.phrases << f;
        pages << p;
    }
    return ModelApi::batches(pages);
}

int Chapter::modelTodo() const {
    int n = 0;
    for (const auto &b : modelBatches())
        for (const ModelApi::Page &p : b)
            n += int(p.phrases.size());
    return n;
}

int Chapter::modelTodoPages() const {
    int n = 0;
    for (const auto &b : modelBatches())
        n += int(b.size());
    return n;
}

namespace {
QVariantMap partInfo(int k, const QList<ModelApi::Page> &b, const QString &state) {
    int n = 0;
    for (const ModelApi::Page &p : b)
        n += int(p.phrases.size());
    const int a = b.first().number, z = b.last().number;
    return {{"title", QStringLiteral("Часть %1").arg(k + 1)}, {"count", n}, {"pages", int(b.size())},
            {"sub", QStringLiteral("%1 · %2").arg(a == z ? QStringLiteral("стр. %1").arg(a) : QStringLiteral("стр. %1–%2").arg(a).arg(z),
                                                   QStringLiteral("%1 %2").arg(n).arg(Translation::plural(n, QStringLiteral("фраза"), QStringLiteral("фразы"), QStringLiteral("фраз"))))},
            {"state", state}};
}
}

QString Chapter::method() const {
    return m_settings && m_settings->value(QStringLiteral("translate/method")).toString() == QLatin1String("model") ? QStringLiteral("model") : QStringLiteral("chatgpt");
}

void Chapter::setMethod(const QString &m) {
    if (m_settings && m != method())
        m_settings->setValue(QStringLiteral("translate/method"), m == QLatin1String("model") ? QStringLiteral("model") : QStringLiteral("chatgpt"));
}

QVariantList Chapter::modelParts() const {
    if (!m_runParts.isEmpty())
        return m_runParts;   // последний перевод: что с какой частью
    QVariantList out;
    const auto b = modelBatches();
    for (int k = 0; k < b.size(); ++k)
        out << partInfo(k, b[k], QString());
    return out;
}

void Chapter::setWorking(const QSet<int> &numbers) {
    m_pagePhrases.setWorking(numbers);
    m_allPhrases.setWorking(numbers);
}

void Chapter::checkModel() {
    if (!m_modelCheck) {
        m_modelCheck = new ModelClient(this);
        connect(m_modelCheck, &ModelClient::checked, this, [this](bool ok, const QStringList &models, const QStringList &loaded, bool lmStudio, const QString &error) {
            const ModelApi::Config c = modelConfig(m_settings);
            QVariantMap st{{"name", lmStudio ? QStringLiteral("LM Studio") : ModelApi::serviceName(c.url)}};
            if (!ok) {
                st.insert("status", "error");
                st.insert("line", error);
                qInfo().noquote() << QStringLiteral("Модель: нет связи — %1").arg(error);
            } else {
                // модель — из настроек; пусто — та, что загружена (у LM Studio видно какая), иначе первая по адресу
                QString name = c.model.trimmed();
                if (name.isEmpty())
                    name = !loaded.isEmpty() ? loaded.first() : models.value(0);
                const bool isLoaded = loaded.contains(name);
                st.insert("status", "ok");
                st.insert("line", QStringLiteral("%1 · модель: %2%3").arg(ModelApi::base(c.url), name.isEmpty() ? QStringLiteral("нет") : name,
                                                                           isLoaded ? QStringLiteral(" (загружена)") : QString()));
                st.insert("models", models);
                st.insert("model", name);
                st.insert("loaded", isLoaded);
                qInfo().noquote() << QStringLiteral("Модель: %1 отвечает, моделей %2, загружена %3").arg(st["name"].toString()).arg(models.size()).arg(loaded.join(", "));
            }
            m_modelState = st;
            emit modelChanged();
        });
    }
    const ModelApi::Config c = modelConfig(m_settings);
    m_modelState = {{"name", ModelApi::serviceName(c.url)}, {"status", "checking"}, {"line", ModelApi::base(c.url)}};
    emit modelChanged();
    m_modelCheck->check(c);
}

QString Chapter::translateModel() {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (m_busy)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    auto run = std::make_shared<ModelRun>();
    run->batches = modelBatches();
    if (run->batches.isEmpty()) {
        setMessage(QStringLiteral("Фраз без перевода нет — всё переведено."), true);
        return {};
    }
    for (const auto &b : run->batches)
        for (const ModelApi::Page &p : b)
            run->total += int(p.phrases.size());
    if (!m_model) {
        m_model = new ModelClient(this);
        connect(m_model, &ModelClient::answered, this, &Chapter::modelAnswered);
    }
    m_run = run;
    m_runParts.clear();
    for (int k = 0; k < run->batches.size(); ++k)
        m_runParts << partInfo(k, run->batches[k], QStringLiteral("wait"));
    clearPasted();
    emit pastedChanged();
    m_modelRunning = true;
    run->timer.start();
    setBusy(true, {});
    m_busyTotal = run->total;
    qInfo().noquote() << QStringLiteral("Перевод моделью: %1 фраз, частей %2, %3").arg(run->total).arg(run->batches.size()).arg(ModelApi::base(modelConfig(m_settings).url));
    modelNext();
    return {};
}

void Chapter::modelNext() {
    ModelRun &r = *m_run;
    const QList<ModelApi::Page> &b = r.batches[r.k];
    QSet<int> nums;
    for (const ModelApi::Page &p : b)
        for (const Project::Phrase &f : p.phrases)
            nums << f.n;
    QVariantMap part = m_runParts[r.k].toMap();
    part["state"] = QStringLiteral("work");
    m_runParts[r.k] = part;
    m_busyTitle = QStringLiteral("Перевожу моделью: часть %1 из %2 (%3). Локальная модель может думать несколько минут")
                      .arg(r.k + 1).arg(r.batches.size()).arg(QStringLiteral("%1 %2").arg(nums.size()).arg(Translation::plural(int(nums.size()), QStringLiteral("фраза"), QStringLiteral("фразы"), QStringLiteral("фраз"))));
    m_busyDone = r.done;
    emit busyChanged();
    emit modelChanged();
    setWorking(nums);
    r.retry = false;
    r.got.clear();
    m_model->ask(modelConfig(m_settings), ModelApi::userText(b), int(nums.size()));
}

void Chapter::modelAnswered(bool ok, const QString &text, const QString &error) {
    if (!m_modelRunning || !m_run)
        return;
    ModelRun &r = *m_run;
    if (!ok) {
        modelFinish(error);
        return;
    }
    const QList<ModelApi::Page> &b = r.batches[r.k];
    QSet<int> want;
    for (const ModelApi::Page &p : b)
        for (const Project::Phrase &f : p.phrases)
            if (!r.got.contains(f.n))
                want << f.n;
    const QHash<int, QString> got = ModelApi::numbered(text, want);
    r.got.insert(got);
    int items = 0;
    for (const ModelApi::Page &p : b)
        items += int(p.phrases.size());
    QList<ModelApi::Page> again;
    for (const ModelApi::Page &p : b) {
        ModelApi::Page q{p.number, {}};
        for (const Project::Phrase &f : p.phrases)
            if (!r.got.contains(f.n))
                q.phrases << f;
        if (!q.phrases.isEmpty())
            again << q;
    }
    int lost = 0;
    for (const ModelApi::Page &p : again)
        lost += int(p.phrases.size());
    // часть номеров модель пропустила — спрашиваем только их, с той же страницей (один раз)
    if (!r.retry && lost > 0 && lost < items) {
        r.retry = true;
        qInfo().noquote() << QStringLiteral("Перевод моделью: часть %1 — пропущено %2, спрашиваю ещё раз").arg(r.k + 1).arg(lost);
        m_model->ask(modelConfig(m_settings), ModelApi::userText(again), lost);
        return;
    }
    if (r.got.isEmpty()) {
        modelFinish(QStringLiteral("Модель ответила не списком «номер. перевод». Попробуй другую модель или нажми ещё раз."));
        return;
    }
    // первый готовый ответ — один шаг истории на весь перевод; «Отменить вставку» вернёт как было до модели
    if (!r.remembered) {
        remember(QStringLiteral("Перевод моделью"));
        r.remembered = true;
        m_pasteUndo.clear();
    }
    for (const ModelApi::Page &p : b)
        for (const Project::Phrase &f : p.phrases) {
            const int i = phraseIndex(f.n);
            if (i < 0)
                continue;
            const auto it = r.got.constFind(f.n);
            if (it == r.got.cend()) {
                r.missing << f.n;
                continue;
            }
            m_pasteUndo.insert(f.n, m_phrases[i].ru);
            m_phrases[i].ru = ModelApi::clean(*it);
            ++r.matched;
        }
    r.done += items;
    QVariantMap part = m_runParts[r.k].toMap();
    part["state"] = QStringLiteral("done");
    m_runParts[r.k] = part;
    const double secs = r.timer.elapsed() / 1000.0;
    m_busyDone = r.done;
    m_busyEta = r.done < r.total ? etaText(secs / r.done * (r.total - r.done)) : QString();
    translationEdited();
    save();   // перевод сохраняется после каждой части
    qInfo().noquote() << QStringLiteral("Перевод моделью: часть %1 из %2 — %3 из %4 фраз, %5 с").arg(r.k + 1).arg(r.batches.size()).arg(r.got.size()).arg(items).arg(secs, 0, 'f', 1);
    if (++r.k < r.batches.size())
        modelNext();
    else
        modelFinish({});
}

void Chapter::modelFinish(const QString &error, bool stopped) {
    if (!m_modelRunning)
        return;
    ModelRun &r = *m_run;
    m_modelRunning = false;
    if (r.k < m_runParts.size() && (stopped || !error.isEmpty())) {
        QVariantMap part = m_runParts[r.k].toMap();
        part["state"] = stopped ? QStringLiteral("wait") : QStringLiteral("error");
        m_runParts[r.k] = part;
    }
    setWorking({});
    setBusy(false);
    QVariantList lines;
    auto line = [&](const QString &t, bool dim) { lines << QVariantMap{{"text", t}, {"dim", dim}}; };
    const QString count = QStringLiteral("Модель перевела %1 из %2 %3.").arg(r.matched).arg(r.total)
                              .arg(Translation::plural(r.total, QStringLiteral("фразы"), QStringLiteral("фраз"), QStringLiteral("фраз")));
    QString kind = QStringLiteral("ok");
    if (!error.isEmpty()) {
        kind = QStringLiteral("error");
        line(error, false);
        if (r.matched > 0)
            line(count + QStringLiteral(" Готовые части остались."), true);
        setMessage(error);
    } else if (stopped) {
        line(QStringLiteral("Остановлено. ") + count, false);
        setMessage(QStringLiteral("Перевод моделью остановлен: ") + count.left(1).toLower() + count.mid(1));
    } else {
        line(count + (r.missing.isEmpty() ? QString() : QStringLiteral(" Без перевода остались: <w>№ %1</w>.").arg(Translation::ranges(r.missing))), false);
        setMessage(QStringLiteral("Переведено моделью: %1 из %2").arg(r.matched).arg(r.total), r.missing.isEmpty());
    }
    if (r.matched > 0)
        line(QStringLiteral("Проверь перевод в списке справа; «Отменить вставку» или Ctrl+Z вернёт как было."), true);
    m_pasted = {{"kind", kind}, {"title", QString()}, {"lines", lines}, {"from", "model"}};
    qInfo().noquote() << QStringLiteral("Перевод моделью: %1 — переведено %2 из %3 за %4 с").arg(!error.isEmpty() ? QStringLiteral("ошибка") : stopped ? QStringLiteral("остановлен") : QStringLiteral("готово"))
                             .arg(r.matched).arg(r.total).arg(r.timer.elapsed() / 1000.0, 0, 'f', 1);
    emit pastedChanged();
    emit modelChanged();
    if (r.matched > 0)
        translationEdited(true);
}

// ---------------------------------------------------------------- Найти и заменить

QVariantList Chapter::findMatches(const QString &query, bool original, bool pageOnly, bool matchCase, bool wholeWord) const {
    QList<Project::Phrase> list;   // порядок чтения: страница за страницей
    for (int i = 0; i < m_pids.size(); ++i)
        if (!pageOnly || i == m_page)
            list << pagePhraseList(i);
    QVariantList out;
    for (const Translation::Match &m : Translation::find(list, query, original, matchCase, wholeWord)) {
        const int i = phraseIndex(m.n);
        out << QVariantMap{{"n", m.n}, {"o", m.o}, {"l", m.l}, {"page", i >= 0 ? int(m_pids.indexOf(m_phrases[i].pid)) + 1 : 0}};
    }
    return out;
}

int Chapter::replaceMatches(const QVariantList &matches, const QString &with, const QString &query) {
    if (!isOpen() || m_busy || matches.isEmpty())
        return 0;
    QList<Translation::Match> list;
    for (const QVariant &v : matches) {
        const QVariantMap m = v.toMap();
        list << Translation::Match{m.value("n").toInt(), m.value("o").toInt(), m.value("l").toInt()};
    }
    QList<Project::Phrase> next = m_phrases;
    const int k = Translation::replace(next, list, with);
    if (k == 0 || next == m_phrases)
        return 0;
    remember(QStringLiteral("Замена «%1» → «%2»").arg(query, with));
    m_phrases = next;
    translationEdited();
    return k;
}
