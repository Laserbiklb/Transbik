#include <QDesktopServices>
#include <QUrl>
#include "Chapter.h"
#include "ThumbProvider.h"
#include "core/ChapterFolder.h"
#include "core/Fingerprint.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QtConcurrent>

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
    return {};
}

QHash<int, QByteArray> Chapter::roleNames() const { return {{NumberRole, "number"}, {ThumbRole, "thumb"}}; }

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
    // Отпечаток страницы остаётся прежним, пока файл не менялся (то же имя, размер и дата)
    QHash<QString, Project::Page> known;
    for (const Project::Page &pg : m_project.pages())
        known.insert(pg.file, pg);
    QList<Project::Page> rec;
    for (const QString &p : pages) {
        const QFileInfo fi(p);
        Project::Page pg{fi.fileName(), fi.size(), fi.lastModified().toMSecsSinceEpoch(), {}};
        const auto old = known.constFind(pg.file);
        if (old != known.constEnd() && old->size == pg.size && old->mtimeMs == pg.mtimeMs)
            pg.hash = old->hash;
        rec << pg;
    }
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
    endResetModel();
    emit openChanged();
    emit pageChanged();
    emit stepChanged();
    emit saveStateChanged();
    startPrints(rec);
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
    if (m_place.isActive())
        savePlace();
    if (m_dirty)
        save(); // при обычном закрытии несохранённое сохраняется само, без вопроса
    beginResetModel();
    m_project.close();
    m_pages.clear();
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
    const bool ok = m_project.setMetaMany({{QStringLiteral("page"), m_page}, {QStringLiteral("step"), m_step},
                                           {QStringLiteral("saved"), QDateTime::currentDateTime().toString(Qt::ISODate)}});
    m_saving = false;
    if (ok)
        m_dirty = false;
    else
        qWarning().noquote() << "Проект главы не сохранился";
    emit saveStateChanged();
    return ok;
}
