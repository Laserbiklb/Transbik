#include <QDesktopServices>
#include <QUrl>
#include "Chapter.h"
#include "Models.h"
#include "ThumbProvider.h"
#include "core/ChapterFolder.h"
#include "core/Fingerprint.h"
#include "core/Paths.h"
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
    connect(&m_autosave, &QTimer::timeout, this, [this] { if (m_dirty) save(); });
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
    });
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
    return {};
}

QHash<int, QByteArray> Chapter::roleNames() const { return {{NumberRole, "number"}, {ThumbRole, "thumb"}, {StateRole, "state"}}; }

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
    endResetModel();
    refreshPage();
    emit phrasesChanged();
    emit selectedChanged();
    emit sfxChanged();
    emit historyChanged();
    emit messageChanged();
    emit openChanged();
    emit pageChanged();
    emit stepChanged();
    emit saveStateChanged();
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
    m_numTimer.stop();
    ++m_readEpoch;
    m_readingCount.clear();
    m_fresh.clear();
    m_waiting.clear();
    m_findPending = -1;
    m_pagePhrases.set({});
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
    refreshPage();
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
    const bool ok = m_project.setFound(m_phrases, m_searched)
                    && m_project.setMetaMany({{QStringLiteral("page"), m_page}, {QStringLiteral("step"), m_step}, {QStringLiteral("sfx"), m_sfx},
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

void Chapter::refreshPage() {
    m_pagePhrases.set(pagePhraseList(m_page), readingSet(), m_fresh);
    // выбранная фраза — только с открытой страницы
    if (m_selected && m_pagePhrases.indexOf(m_selected) < 0) {
        m_selected = 0;
        emit selectedChanged();
    }
}

void Chapter::phrasesEdited() {
    refreshPage();
    emit phrasesChanged();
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
    emit sfxChanged();
    touch();
}

void Chapter::setMessage(const QString &text, bool ok) {
    m_message = text;
    m_messageOk = ok;
    emit messageChanged();
}

void Chapter::setBusy(bool on, const QString &title) {
    m_busy = on;
    m_busyTitle = title;
    if (!on) {
        m_busyDone = m_busyTotal = 0;
        m_busyEta.clear();
    }
    emit busyChanged();
    emit historyChanged();
}

void Chapter::pageStateChanged(int page) {
    if (page >= 0 && page < m_pages.size())
        emit dataChanged(index(page), index(page), {StateRole});
}

void Chapter::remember(const QString &label) {
    m_undo << Snapshot{m_phrases, m_searched, label};
    if (m_undo.size() > 100)
        m_undo.removeFirst();
    m_redo.clear();
    emit historyChanged();
}

void Chapter::restore(const Snapshot &s) {
    m_phrases = s.phrases;
    m_searched = s.searched;
    phrasesEdited();
}

void Chapter::undo() {
    if (!canUndo())
        return;
    const Snapshot back = m_undo.takeLast();
    m_redo << Snapshot{m_phrases, m_searched, back.label};
    restore(back);
    setMessage(QStringLiteral("Отменено: %1").arg(back.label));
    emit historyChanged();
}

void Chapter::redo() {
    if (!canRedo())
        return;
    const Snapshot fwd = m_redo.takeLast();
    m_undo << Snapshot{m_phrases, m_searched, fwd.label};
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
