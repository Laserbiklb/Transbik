#include "RecentModel.h"
#include "App.h"
#include "ThumbProvider.h"
#include "core/ChapterFolder.h"
#include "core/Fingerprint.h"
#include "core/Paths.h"
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QtConcurrent>

RecentModel *RecentModel::instance() {
    static RecentModel *m = new RecentModel;
    return m;
}

RecentModel *RecentModel::create(QQmlEngine *, QJSEngine *) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

RecentModel::RecentModel(QObject *parent) : QAbstractListModel(parent), m_store(Paths::recentFile()) {
    // Папка на месте? Проверка в фоне и не чаще раза в 20 секунд,
    // чтобы спящий диск или сетевая папка не тормозили окно.
    m_checkTimer.setInterval(20000);
    connect(&m_checkTimer, &QTimer::timeout, this, &RecentModel::checkFolders);
    connect(&m_movedWatch, &QFutureWatcher<Moved>::finished, this, [this] {
        const Moved m = m_movedWatch.result();
        if (m.ticket != m_ticket)
            return; // за это время попросили открыть другое
        const QString thumb = ThumbProvider::url(m.pages.first(), QFileInfo(m.pages.first()).lastModified().toMSecsSinceEpoch());
        if (!m.knownId.isEmpty()) {
            m_moved = m;
            emit knownFound(QFileInfo(m.folder).fileName(), QDir::toNativeSeparators(m.folder), thumb);
            return;
        }
        if (m.id.isEmpty()) {
            const QString err = finishOpen(m.folder, m.pages);
            if (!err.isEmpty())
                emit openFailed(err, m.folder);
            return;
        }
        m_moved = m;
        emit movedFound(QFileInfo(m.was).fileName(), QDir::toNativeSeparators(m.was), QDir::toNativeSeparators(m.folder), m.matched, m.total,
                        ThumbProvider::url(m.pages.first(), QFileInfo(m.pages.first()).lastModified().toMSecsSinceEpoch()));
    });
    connect(&m_checkWatch, &QFutureWatcher<QList<bool>>::finished, this, [this] {
        const QList<bool> missing = m_checkWatch.result();
        if (missing.size() != m_missing.size())
            return; // список успел измениться — дождёмся следующей проверки
        for (int i = 0; i < missing.size(); ++i) {
            if (m_missing[i] != missing[i]) {
                m_missing[i] = missing[i];
                emit dataChanged(index(i), index(i), {MissingRole});
            }
        }
    });
}

void RecentModel::load() {
    beginResetModel();
    if (!m_store.load())
        qWarning().noquote() << "recent.json не прочитался — список недавних глав пуст";
    m_missing.fill(false, m_store.entries().size());
    endResetModel();
    emit countChanged();
    checkFolders();
    m_checkTimer.start();
}

void RecentModel::save() {
    if (!m_store.save())
        qWarning().noquote() << "Не удалось записать список недавних глав";
}

void RecentModel::checkFolders() {
    if (m_checkWatch.isRunning())
        return;
    QStringList paths;
    for (const RecentEntry &e : m_store.entries())
        paths << e.path;
    m_checkWatch.setFuture(QtConcurrent::run([paths] {
        QList<bool> missing;
        for (const QString &p : paths)
            missing << !QFileInfo(p).isDir();
        return missing;
    }));
}

QVariant RecentModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= rowCount())
        return {};
    const RecentEntry &e = m_store.entries()[index.row()];
    switch (role) {
    case NameRole: return e.name;
    case OpenedRole: return RecentStore::openedText(e.opened, QDateTime::currentDateTime());
    case PagesRole: return e.pages;
    case FoundRole: return e.foundPart();
    case TranslatedRole: return e.translatedPart();
    case InsertedRole: return e.insertedPart();
    case StatusRole: return e.statusText();
    case MissingRole: return m_missing.value(index.row(), false);
    case IsOpenRole: return e.id == m_openId;
    case ThumbRole: return ThumbProvider::url(e.firstPage, e.firstPageMtime);
    }
    return {};
}

QHash<int, QByteArray> RecentModel::roleNames() const {
    return {{NameRole, "name"}, {OpenedRole, "opened"}, {PagesRole, "pages"}, {FoundRole, "found"},
            {TranslatedRole, "translated"}, {InsertedRole, "inserted"}, {StatusRole, "status"},
            {MissingRole, "missing"}, {IsOpenRole, "isOpen"}, {ThumbRole, "thumb"}};
}

QString RecentModel::openName() const {
    const int row = m_store.indexOfId(m_openId);
    return row < 0 ? QString() : m_store.entries()[row].name;
}

QString RecentModel::openFolder(const QString &pathOrUrl) {
    App::instance()->markOpenStart();
    QString path = pathOrUrl;
    if (path.startsWith(QLatin1String("file:")))
        path = QUrl(path).toLocalFile();
    QFileInfo fi(path);
    if (fi.isFile())
        fi = QFileInfo(fi.absolutePath()); // перетащили картинку — открываем её папку
    if (!fi.isDir())
        return QStringLiteral("Папка не найдена");
    const QString folder = fi.absoluteFilePath();
    const QStringList pages = ChapterFolder::pages(folder);
    if (pages.isEmpty())
        return QStringLiteral("В папке нет картинок");

    ++m_ticket;
    m_moved = {};
    if (m_store.indexOfPath(folder) >= 0)
        return finishOpen(folder, pages);
    // Папки нет в «Недавних». Смотрим проекты глав (в фоне: диск пропавшей главы может спать):
    // 1) проект этой самой папки уже есть — главу убирали из списка или она ушла за восьмую; продолжаем его;
    // 2) здесь лежат страницы главы, у которой папка пропала, — её перенесли или переименовали; узнаём по картинкам.
    QHash<QString, QString> listed; // id → папка
    for (const RecentEntry &e : m_store.entries())
        listed.insert(e.id, e.path);
    const int ticket = m_ticket;
    const QString projects = Paths::projectsDir();
    m_movedWatch.setFuture(QtConcurrent::run([ticket, folder, pages, listed, projects] {
        Moved out{ticket, folder, pages, {}, {}, {}, 0, 0};
        QList<Fingerprint::Candidate> cands;
        QHash<QString, QString> wasOf;
        const QStringList ids = QDir(projects).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &id : ids) {
            const Fingerprint::Stored st = Fingerprint::ofProject(QDir(projects).filePath(id));
            const QString was = listed.value(id, st.folder);
            if (was.isEmpty() || st.detached)
                continue;
            if (Fingerprint::samePath(was, folder)) {
                out.knownId = id;
                return out;
            }
            if (!QFileInfo(was).isDir()) {
                cands << Fingerprint::Candidate{id, st.pages};
                wasOf.insert(id, was);
            }
        }
        const Fingerprint::Match m = Fingerprint::findMoved(pages, cands);
        out.id = m.id;
        out.was = wasOf.value(m.id);
        out.matched = m.matched;
        out.total = m.total;
        return out;
    }));
    return {};
}

QString RecentModel::continueMoved() {
    const Moved m = m_moved;
    m_moved = {};
    if (m.folder.isEmpty())
        return {};
    if (!m.knownId.isEmpty())
        return finishOpen(m.folder, m.pages, m.knownId);
    if (m.id.isEmpty())
        return {};
    qInfo().noquote() << "Глава узнана по картинкам:" << QDir::toNativeSeparators(m.was) << "→" << QDir::toNativeSeparators(m.folder)
                      << "·" << m.matched << "из" << m.total;
    const int row = m_store.indexOfId(m.id);
    if (row >= 0) {
        RecentEntry e = m_store.entries()[row];
        e.path = QDir::cleanPath(m.folder);
        e.name = QFileInfo(e.path).fileName();
        m_store.update(row, e);
    }
    return finishOpen(m.folder, m.pages, m.id);
}

QString RecentModel::openAsNew() {
    const Moved m = m_moved;
    m_moved = {};
    if (m.folder.isEmpty())
        return {};
    // Прежний проект остаётся на диске, но больше не предлагается
    if (!m.knownId.isEmpty() && !Fingerprint::detach(QDir(Paths::projectsDir()).filePath(m.knownId)))
        qWarning().noquote() << "Не удалось отложить прежний проект главы";
    return finishOpen(m.folder, m.pages);
}

QString RecentModel::finishOpen(const QString &folder, const QStringList &pages, const QString &knownId) {
    beginResetModel();
    m_openId = m_store.touch(folder, int(pages.size()), pages.first(), QDateTime::currentDateTime(), knownId);
    m_missing.fill(false, m_store.entries().size());
    endResetModel();
    save();
    checkFolders();
    emit countChanged();
    emit openChanged();
    qInfo().noquote() << QStringLiteral("Глава открыта: %1 · %2 стр.").arg(QDir::toNativeSeparators(folder)).arg(pages.size());
    emit chapterOpened(m_openId, folder);
    return {};
}

QString RecentModel::openAt(int row) {
    App::instance()->markOpenStart();
    if (row < 0 || row >= rowCount())
        return {};
    if (m_missing.value(row))
        return QStringLiteral("Папка не найдена");
    const RecentEntry e = m_store.entries()[row];
    if (e.id == m_openId) { // эта глава уже открыта — просто вернуться к ней
        App::instance()->takeOpenMs(); // страница уже на экране — замер открытия здесь не идёт
        emit chapterOpened(e.id, e.path);
        return {};
    }
    return openFolder(e.path);
}

QString RecentModel::remove(int row) {
    if (row < 0 || row >= rowCount())
        return {};
    const QString name = m_store.entries()[row].name;
    beginRemoveRows({}, row, row);
    m_store.remove(row);
    m_missing.removeAt(row);
    endRemoveRows();
    save();
    emit countChanged();
    return name;
}

void RecentModel::undoRemove() {
    if (!m_store.canUndo())
        return;
    beginResetModel();
    m_store.undoRemove();
    m_missing.fill(false, m_store.entries().size());
    endResetModel();
    save();
    checkFolders();
    emit countChanged();
}

void RecentModel::forgetUndo() { m_store.forgetUndo(); }

QString RecentModel::folderAt(int row) const {
    return row >= 0 && row < rowCount() ? m_store.entries()[row].path : QString();
}

QString RecentModel::relink(int row, const QString &folder) {
    if (row < 0 || row >= rowCount())
        return {};
    if (ChapterFolder::pageCount(folder) == 0)
        return QStringLiteral("В папке нет картинок");
    const int other = m_store.indexOfPath(folder);
    if (other >= 0 && other != row)
        return openFolder(folder); // эта папка уже есть в списке — открываем её запись
    RecentEntry e = m_store.entries()[row];
    e.path = QDir::cleanPath(folder);
    e.name = QFileInfo(e.path).fileName();
    m_store.update(row, e);
    return openFolder(folder);
}
