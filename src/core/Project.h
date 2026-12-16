#pragma once
#include <QList>
#include <QSqlDatabase>
#include <QString>
#include <QVariant>

// Проект главы: data/Проекты/<id>/project.sqlite. Один файл SQLite с журналом WAL:
// запись идёт транзакциями, вылет программы файл не портит.
// Новые версии Transbik 2 всегда открывают проекты прошлых версий (номер схемы в meta.schema).
class Project {
public:
    struct Page { QString file; qint64 size = 0; qint64 mtimeMs = 0; QByteArray hash; }; // hash — отпечаток содержимого (SHA-1), пусто — ещё не посчитан

    Project() = default;
    ~Project();
    Project(const Project &) = delete;
    Project &operator=(const Project &) = delete;

    bool open(const QString &dir, QString *error = nullptr);
    void close();
    bool isOpen() const { return m_db.isOpen(); }
    QString dir() const { return m_dir; }

    QVariant meta(const QString &key, const QVariant &fallback = {}) const;
    bool setMeta(const QString &key, const QVariant &value);
    bool setMetaMany(const QList<QPair<QString, QVariant>> &values);   // одной транзакцией

    QList<Page> pages() const;
    bool setPages(const QList<Page> &pages);

    static constexpr int kSchema = 1;

private:
    bool exec(const QString &sql);
    QSqlDatabase m_db;
    QString m_name, m_dir;
};
