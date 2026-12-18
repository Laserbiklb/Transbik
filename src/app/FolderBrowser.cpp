#include "FolderBrowser.h"
#include "RecentModel.h"
#include "ThumbProvider.h"
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QUrl>
#include <QtConcurrent>

FolderBrowser::FolderBrowser(QObject *parent) : QAbstractListModel(parent) {}

QVariant FolderBrowser::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_view.size())
        return {};
    const FolderInfo &f = m_view[index.row()];
    switch (role) {
    case NameRole: return f.name;
    case PathRole: return f.path;
    case PicturesRole: return f.pictures;
    case SubtitleRole:
        if (!m_chapters && !f.isFile && f.pictures == 0)
            return f.hasFolders ? QStringLiteral("папки внутри") : QString();
        return FolderScan::subtitle(f);
    case IsFileRole: return f.isFile;
    case ThumbsRole: {
        QStringList urls;
        for (const QString &p : f.firstPictures)
            urls << ThumbProvider::url(p, QFileInfo(p).lastModified().toMSecsSinceEpoch());
        return urls;
    }
    }
    return {};
}

QHash<int, QByteArray> FolderBrowser::roleNames() const {
    return {{NameRole, "name"}, {PathRole, "path"}, {PicturesRole, "pictures"}, {SubtitleRole, "subtitle"}, {ThumbsRole, "thumbs"}, {IsFileRole, "isFile"}};
}

QString FolderBrowser::displayPath() const { return m_path.isEmpty() ? QString() : QDir::toNativeSeparators(m_path); }

// «D: › Комиксы» — части пути, по каждой можно щёлкнуть
QVariantList FolderBrowser::crumbs() const {
    QVariantList out;
    if (m_path.isEmpty()) {
        out << QVariantMap{{QStringLiteral("name"), QStringLiteral("Недавние главы")}, {QStringLiteral("path"), QString()}};
        return out;
    }
    QDir d(m_path);
    forever {
        QString name = d.dirName();
        if (d.isRoot()) {
            name = QDir::toNativeSeparators(d.absolutePath());
            if (name.size() > 1 && name.endsWith(QLatin1Char('\\')))
                name.chop(1);
        }
        out.prepend(QVariantMap{{QStringLiteral("name"), name}, {QStringLiteral("path"), d.absolutePath()}});
        if (d.isRoot() || !d.cdUp())
            break;
    }
    return out;
}

QVariantList FolderBrowser::places() const {
    QVariantList out;
    auto add = [&out](const QString &name, QStandardPaths::StandardLocation loc) {
        const QString p = QStandardPaths::writableLocation(loc);
        if (!p.isEmpty() && QFileInfo(p).isDir())
            out << QVariantMap{{QStringLiteral("name"), name}, {QStringLiteral("path"), QDir(p).absolutePath()}};
    };
    add(QStringLiteral("Рабочий стол"), QStandardPaths::DesktopLocation);
    add(QStringLiteral("Загрузки"), QStandardPaths::DownloadLocation);
    add(QStringLiteral("Документы"), QStandardPaths::DocumentsLocation);
    return out;
}

QVariantList FolderBrowser::drives() const {
    QVariantList out;
    for (const QStorageInfo &s : QStorageInfo::mountedVolumes()) {
        if (!s.isValid() || !s.isReady())
            continue;
        const QString root = QDir(s.rootPath()).absolutePath();
#ifdef Q_OS_WIN
        out << QVariantMap{{QStringLiteral("name"), QStringLiteral("Диск %1").arg(root.left(2))}, {QStringLiteral("path"), root}};
#else
        if (root == QLatin1String("/"))
            out << QVariantMap{{QStringLiteral("name"), QStringLiteral("Диск /")}, {QStringLiteral("path"), root}};
#endif
    }
    return out;
}

void FolderBrowser::setFilter(const QString &f) {
    if (f == m_filter)
        return;
    m_filter = f;
    emit filterChanged();
    rebuild();
}

void FolderBrowser::setSort(int s) {
    if (s == m_sort)
        return;
    m_sort = s;
    emit sortChanged();
    rebuild();
}

void FolderBrowser::start(const QString &preferred) {
    m_back.clear();
    m_forward.clear();
    QString p = preferred;
    if (p.isEmpty() || !QFileInfo(p).isDir())
        p = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (p.isEmpty() || !QFileInfo(p).isDir())
        p = QDir::homePath();
    go(QDir(p).absolutePath(), false);
}

bool FolderBrowser::open(const QString &pathOrUrl) {
    QString p = pathOrUrl.trimmed();
    if (p.startsWith(QLatin1String("file:")))
        p = QUrl(p).toLocalFile();
    if (p.size() >= 2 && p.startsWith(QLatin1Char('"')) && p.endsWith(QLatin1Char('"')))
        p = p.mid(1, p.size() - 2); // «Копировать как путь» в Проводнике даёт путь в кавычках
    QFileInfo fi(p);
    if (fi.isFile())
        fi = QFileInfo(fi.absolutePath());
    if (p.isEmpty() || !fi.isDir())
        return false;
    go(QDir(fi.absoluteFilePath()).absolutePath(), true);
    return true;
}

void FolderBrowser::openRecent() { go(QString(), true); }

void FolderBrowser::back() {
    if (m_back.isEmpty())
        return;
    m_forward.prepend(m_path);
    go(m_back.takeLast(), false);
}

void FolderBrowser::forward() {
    if (m_forward.isEmpty())
        return;
    m_back << m_path;
    go(m_forward.takeFirst(), false);
}

void FolderBrowser::go(const QString &path, bool remember) {
    if (remember && path == m_path)
        return;
    if (remember && m_path != QLatin1String("?")) {
        m_back << m_path;
        m_forward.clear();
    }
    m_path = path;
    if (!m_filter.isEmpty()) {
        m_filter.clear();
        emit filterChanged();
    }
    m_here = FolderInfo();
    m_loading = true;
    emit loadingChanged();
    emit pathChanged();

    // Папки читаются в фоне: медленный диск не замораживает окно.
    QStringList recent;
    if (path.isEmpty())
        for (int i = 0; i < RecentModel::instance()->rowCount(); ++i)
            recent << RecentModel::instance()->folderAt(i);
    struct Result { FolderInfo here; QList<FolderInfo> list; };
    const quint64 id = ++m_scan;
    auto *watch = new QFutureWatcher<Result>(this);
    connect(watch, &QFutureWatcher<Result>::finished, this, [this, watch, id] {
        watch->deleteLater();
        if (id != m_scan)
            return; // уже ушли в другую папку
        const Result r = watch->result();
        m_here = r.here;
        m_all = r.list;
        m_loading = false;
        emit loadingChanged();
        emit pathChanged();
        rebuild();
    });
    const QStringList exts = m_exts;
    watch->setFuture(QtConcurrent::run([path, recent, exts] {
        Result r;
        if (path.isEmpty()) {
            for (const QString &p : recent)
                if (QFileInfo(p).isDir())
                    r.list << FolderScan::info(p);
        } else {
            r.here = FolderScan::info(path);
            r.list = FolderScan::subfolders(path);
            if (!exts.isEmpty()) {
                r.list << FolderScan::files(path, exts);
                FolderScan::sort(r.list, FolderScan::ByName);
            }
        }
        return r;
    }));
}

void FolderBrowser::rebuild() {
    beginResetModel();
    m_view = FolderScan::filtered(m_all, m_filter);
    if (!m_path.isEmpty() || m_sort == FolderScan::ByDate) // «Недавние главы» по умолчанию — в порядке открытия
        FolderScan::sort(m_view, FolderScan::Sort(m_sort));
    endResetModel();
}
