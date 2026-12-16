#include "Project.h"
#include <QDir>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

Project::~Project() { close(); }

bool Project::exec(const QString &sql) {
    QSqlQuery q(m_db);
    return q.exec(sql);
}

bool Project::open(const QString &dir, QString *error) {
    close();
    auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        close();
        return false;
    };
    if (!QDir().mkpath(dir))
        return fail(QStringLiteral("Не удалось создать папку проекта"));
    m_dir = dir;
    m_name = QStringLiteral("project-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_name);
    m_db.setDatabaseName(QDir(dir).filePath(QStringLiteral("project.sqlite")));
    if (!m_db.open())
        return fail(m_db.lastError().text());
    exec(QStringLiteral("PRAGMA journal_mode=WAL"));
    exec(QStringLiteral("PRAGMA synchronous=NORMAL"));
    if (!exec(QStringLiteral("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value)")))
        return fail(m_db.lastError().text());
    const int schema = meta(QStringLiteral("schema"), 0).toInt();
    if (schema > kSchema)
        return fail(QStringLiteral("Эта глава сделана в более новой версии Transbik 2"));
    if (schema < 1) {
        if (!m_db.transaction()
            || !exec(QStringLiteral("CREATE TABLE IF NOT EXISTS pages (idx INTEGER PRIMARY KEY, file TEXT NOT NULL, size INTEGER, mtime INTEGER, hash BLOB)"))
            || !setMeta(QStringLiteral("schema"), kSchema) || !m_db.commit())
            return fail(m_db.lastError().text());
    }
    return true;
}

void Project::close() {
    if (m_name.isEmpty())
        return;
    m_db.close();
    m_db = QSqlDatabase();
    QSqlDatabase::removeDatabase(m_name);
    m_name.clear();
}

QVariant Project::meta(const QString &key, const QVariant &fallback) const {
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT value FROM meta WHERE key = ?"));
    q.addBindValue(key);
    return q.exec() && q.next() ? q.value(0) : fallback;
}

bool Project::setMeta(const QString &key, const QVariant &value) {
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT INTO meta(key, value) VALUES(?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value"));
    q.addBindValue(key);
    q.addBindValue(value);
    return q.exec();
}

bool Project::setMetaMany(const QList<QPair<QString, QVariant>> &values) {
    if (!m_db.transaction())
        return false;
    for (const auto &[k, v] : values) {
        if (!setMeta(k, v)) {
            m_db.rollback();
            return false;
        }
    }
    return m_db.commit();
}

QList<Project::Page> Project::pages() const {
    QList<Page> out;
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT file, size, mtime, hash FROM pages ORDER BY idx")))
        while (q.next())
            out << Page{q.value(0).toString(), q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toByteArray()};
    return out;
}

bool Project::setPages(const QList<Page> &pages) {
    if (!m_db.transaction())
        return false;
    QSqlQuery q(m_db);
    bool ok = q.exec(QStringLiteral("DELETE FROM pages"));
    q.prepare(QStringLiteral("INSERT INTO pages(idx, file, size, mtime, hash) VALUES(?, ?, ?, ?, ?)"));
    for (int i = 0; ok && i < pages.size(); ++i) {
        q.addBindValue(i);
        q.addBindValue(pages[i].file);
        q.addBindValue(pages[i].size);
        q.addBindValue(pages[i].mtimeMs);
        q.addBindValue(pages[i].hash.isEmpty() ? QVariant(QMetaType(QMetaType::QByteArray)) : QVariant(pages[i].hash));
        ok = q.exec();
    }
    if (!ok) {
        m_db.rollback();
        return false;
    }
    return m_db.commit();
}
