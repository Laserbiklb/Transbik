#include "Project.h"
#include <QDir>
#include <QSet>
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
    // Схема растёт только добавлением: проекты прошлых версий открываются и дополняются на месте
    if (schema < kSchema) {
        if (!m_db.transaction())
            return fail(m_db.lastError().text());
        bool ok = exec(QStringLiteral("CREATE TABLE IF NOT EXISTS pages (idx INTEGER PRIMARY KEY, file TEXT NOT NULL, size INTEGER, mtime INTEGER, hash BLOB, pid TEXT)"));
        QSet<QString> cols;
        QSqlQuery info(m_db);
        if (info.exec(QStringLiteral("PRAGMA table_info(pages)")))
            while (info.next())
                cols << info.value(1).toString();
        if (ok && !cols.contains(QStringLiteral("hash")))
            ok = exec(QStringLiteral("ALTER TABLE pages ADD COLUMN hash BLOB"));
        if (ok && !cols.contains(QStringLiteral("pid")))
            ok = exec(QStringLiteral("ALTER TABLE pages ADD COLUMN pid TEXT"));
        ok = ok && exec(QStringLiteral("CREATE TABLE IF NOT EXISTS docs (pid TEXT PRIMARY KEY, json BLOB NOT NULL)"))
                && exec(QStringLiteral("CREATE TABLE IF NOT EXISTS blobs (key BLOB PRIMARY KEY, data BLOB NOT NULL)"))
                && exec(QStringLiteral("CREATE TABLE IF NOT EXISTS exported (pid TEXT NOT NULL, ext TEXT NOT NULL, file TEXT NOT NULL, stamp TEXT NOT NULL, PRIMARY KEY(pid, ext))"))
                && exec(QStringLiteral("CREATE TABLE IF NOT EXISTS phrases (n INTEGER PRIMARY KEY, pid TEXT NOT NULL, ord INTEGER, x INTEGER, y INTEGER, "
                                       "w INTEGER, h INTEGER, cls TEXT, kind TEXT, en TEXT, orient TEXT, simple INTEGER, manual INTEGER, score REAL, det REAL)"))
                && exec(QStringLiteral("CREATE TABLE IF NOT EXISTS searched (pid TEXT PRIMARY KEY, size INTEGER, mtime INTEGER)"));
        // схема 5: перевод фразы
        QSet<QString> pcols;
        QSqlQuery pinfo(m_db);
        if (ok && pinfo.exec(QStringLiteral("PRAGMA table_info(phrases)")))
            while (pinfo.next())
                pcols << pinfo.value(1).toString();
        if (ok && !pcols.contains(QStringLiteral("ru")))
            ok = exec(QStringLiteral("ALTER TABLE phrases ADD COLUMN ru TEXT"));
        ok = ok && setMeta(QStringLiteral("schema"), kSchema);
        if (!ok || !m_db.commit()) {
            const QString why = m_db.lastError().text();
            m_db.rollback();
            return fail(why);
        }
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
    if (q.exec(QStringLiteral("SELECT file, size, mtime, hash, pid FROM pages ORDER BY idx")))
        while (q.next())
            out << Page{q.value(0).toString(), q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toByteArray(), q.value(4).toString()};
    return out;
}

bool Project::setPages(const QList<Page> &pages) {
    if (!m_db.transaction())
        return false;
    QSqlQuery q(m_db);
    bool ok = q.exec(QStringLiteral("DELETE FROM pages"));
    q.prepare(QStringLiteral("INSERT INTO pages(idx, file, size, mtime, hash, pid) VALUES(?, ?, ?, ?, ?, ?)"));
    for (int i = 0; ok && i < pages.size(); ++i) {
        q.addBindValue(i);
        q.addBindValue(pages[i].file);
        q.addBindValue(pages[i].size);
        q.addBindValue(pages[i].mtimeMs);
        q.addBindValue(pages[i].hash.isEmpty() ? QVariant(QMetaType(QMetaType::QByteArray)) : QVariant(pages[i].hash));
        q.addBindValue(pages[i].pid);
        ok = q.exec();
    }
    if (!ok) {
        m_db.rollback();
        return false;
    }
    return m_db.commit();
}

QList<Project::Page> Project::reconcile(const QList<Page> &scanned, const QList<Page> &known) {
    QList<Page> out = scanned;
    QList<bool> used(known.size(), false);
    auto take = [&](Page &p, int k) {
        p.pid = known[k].pid;
        if (p.hash.isEmpty() && known[k].size == p.size && known[k].mtimeMs == p.mtimeMs)
            p.hash = known[k].hash; // файл не менялся — отпечаток прежний
        used[k] = true;
    };
    // 1. То же имя: тот же файл (не менялся) или то же содержимое
    for (Page &p : out)
        for (int k = 0; k < known.size(); ++k) {
            if (used[k] || known[k].pid.isEmpty() || known[k].file != p.file)
                continue;
            const bool same = (known[k].size == p.size && known[k].mtimeMs == p.mtimeMs)
                              || (!p.hash.isEmpty() && p.hash == known[k].hash);
            if (same) { take(p, k); break; }
        }
    // 2. Имя другое, содержимое то же: файл переименовали
    for (Page &p : out) {
        if (!p.pid.isEmpty() || p.hash.isEmpty())
            continue;
        for (int k = 0; k < known.size(); ++k)
            if (!used[k] && !known[k].pid.isEmpty() && known[k].size == p.size && known[k].hash == p.hash) { take(p, k); break; }
    }
    // 3. То же имя, но файл заменили другим (улучшили, пересохранили): страница та же по месту в главе
    for (Page &p : out) {
        if (!p.pid.isEmpty())
            continue;
        for (int k = 0; k < known.size(); ++k)
            if (!used[k] && !known[k].pid.isEmpty() && known[k].file == p.file) { p.pid = known[k].pid; used[k] = true; break; }
    }
    // Проект прошлой версии (страницы ещё без номеров): отпечаток неизменённого файла всё равно прежний
    for (Page &p : out) {
        if (!p.hash.isEmpty())
            continue;
        for (const Page &k : known)
            if (k.file == p.file && k.size == p.size && k.mtimeMs == p.mtimeMs && !k.hash.isEmpty()) { p.hash = k.hash; break; }
    }
    for (Page &p : out)
        if (p.pid.isEmpty())
            p.pid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return out;
}

QList<Project::Exported> Project::exported() const {
    QList<Exported> out;
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT pid, ext, file, stamp FROM exported ORDER BY rowid")))
        while (q.next())
            out << Exported{q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString()};
    return out;
}

bool Project::setExported(const QList<Exported> &list) {
    if (!m_db.transaction())
        return false;
    QSqlQuery q(m_db);
    bool ok = q.exec(QStringLiteral("DELETE FROM exported"));
    q.prepare(QStringLiteral("INSERT INTO exported(pid, ext, file, stamp) VALUES(?, ?, ?, ?)"));
    for (int i = 0; ok && i < list.size(); ++i) {
        q.addBindValue(list[i].pid);
        q.addBindValue(list[i].ext);
        q.addBindValue(list[i].file);
        q.addBindValue(list[i].stamp);
        ok = q.exec();
    }
    if (!ok) {
        m_db.rollback();
        return false;
    }
    return m_db.commit();
}

QByteArray Project::doc(const QString &pid) const {
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT json FROM docs WHERE pid = ?"));
    q.addBindValue(pid);
    return q.exec() && q.next() ? q.value(0).toByteArray() : QByteArray();
}

bool Project::setDoc(const QString &pid, const QByteArray &json) {
    QSqlQuery q(m_db);
    if (json.isEmpty()) {   // пусто — документа у страницы больше нет
        q.prepare(QStringLiteral("DELETE FROM docs WHERE pid = ?"));
        q.addBindValue(pid);
        return q.exec();
    }
    q.prepare(QStringLiteral("INSERT INTO docs(pid, json) VALUES(?, ?) ON CONFLICT(pid) DO UPDATE SET json = excluded.json"));
    q.addBindValue(pid);
    q.addBindValue(json);
    return q.exec();
}

bool Project::hasBlob(const QByteArray &key) const {
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT 1 FROM blobs WHERE key = ?"));
    q.addBindValue(key);
    return q.exec() && q.next();
}

QByteArray Project::blob(const QByteArray &key) const {
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT data FROM blobs WHERE key = ?"));
    q.addBindValue(key);
    return q.exec() && q.next() ? q.value(0).toByteArray() : QByteArray();
}

bool Project::putBlob(const QByteArray &key, const QByteArray &data) {
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("INSERT OR IGNORE INTO blobs(key, data) VALUES(?, ?)"));
    q.addBindValue(key);
    q.addBindValue(data);
    return q.exec();
}

int Project::dropBlobsExcept(const QSet<QByteArray> &used) {
    QList<QByteArray> gone;
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT key FROM blobs")))
        while (q.next())
            if (!used.contains(q.value(0).toByteArray()))
                gone << q.value(0).toByteArray();
    if (gone.isEmpty() || !m_db.transaction())
        return 0;
    QSqlQuery d(m_db);
    d.prepare(QStringLiteral("DELETE FROM blobs WHERE key = ?"));
    for (const QByteArray &k : std::as_const(gone)) {
        d.addBindValue(k);
        if (!d.exec()) {
            m_db.rollback();
            return 0;
        }
    }
    return m_db.commit() ? int(gone.size()) : 0;
}

QList<Project::Phrase> Project::phrases() const {
    QList<Phrase> out;
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT n, pid, ord, x, y, w, h, cls, kind, en, orient, simple, manual, score, det, ru FROM phrases ORDER BY n")))
        while (q.next()) {
            Phrase p;
            p.n = q.value(0).toInt();
            p.pid = q.value(1).toString();
            p.ord = q.value(2).toInt();
            p.x = q.value(3).toInt();
            p.y = q.value(4).toInt();
            p.w = q.value(5).toInt();
            p.h = q.value(6).toInt();
            p.cls = q.value(7).toString();
            p.kind = q.value(8).toString();
            p.en = q.value(9).toString();
            p.orient = q.value(10).toString();
            p.simple = q.value(11).toBool();
            p.manual = q.value(12).toBool();
            p.score = q.value(13).toDouble();
            p.det = q.value(14).toDouble();
            p.ru = q.value(15).toString();
            out << p;
        }
    return out;
}

QList<Project::Searched> Project::searched() const {
    QList<Searched> out;
    QSqlQuery q(m_db);
    if (q.exec(QStringLiteral("SELECT pid, size, mtime FROM searched ORDER BY rowid")))
        while (q.next())
            out << Searched{q.value(0).toString(), q.value(1).toLongLong(), q.value(2).toLongLong()};
    return out;
}

bool Project::setFound(const QList<Phrase> &phrases, const QList<Searched> &searched) {
    if (!m_db.transaction())
        return false;
    QSqlQuery q(m_db);
    bool ok = q.exec(QStringLiteral("DELETE FROM phrases")) && q.exec(QStringLiteral("DELETE FROM searched"));
    q.prepare(QStringLiteral("INSERT INTO phrases(n, pid, ord, x, y, w, h, cls, kind, en, orient, simple, manual, score, det, ru) "
                             "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    for (int i = 0; ok && i < phrases.size(); ++i) {
        const Phrase &p = phrases[i];
        for (const QVariant &v : {QVariant(p.n), QVariant(p.pid), QVariant(p.ord), QVariant(p.x), QVariant(p.y), QVariant(p.w), QVariant(p.h),
                                  QVariant(p.cls), QVariant(p.kind), QVariant(p.en), QVariant(p.orient), QVariant(int(p.simple)), QVariant(int(p.manual)),
                                  QVariant(p.score), QVariant(p.det), QVariant(p.ru)})
            q.addBindValue(v);
        ok = q.exec();
    }
    QSqlQuery s(m_db);
    s.prepare(QStringLiteral("INSERT INTO searched(pid, size, mtime) VALUES(?, ?, ?)"));
    for (int i = 0; ok && i < searched.size(); ++i) {
        s.addBindValue(searched[i].pid);
        s.addBindValue(searched[i].size);
        s.addBindValue(searched[i].mtimeMs);
        ok = s.exec();
    }
    if (!ok) {
        m_db.rollback();
        return false;
    }
    return m_db.commit();
}
