#pragma once
#include <QList>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QVariant>

// Проект главы: data/Проекты/<id>/project.sqlite. Один файл SQLite с журналом WAL:
// запись идёт транзакциями, вылет программы файл не портит.
// Новые версии Transbik 2 всегда открывают проекты прошлых версий (номер схемы в meta.schema).
class Project {
public:
    struct Page { QString file; qint64 size = 0; qint64 mtimeMs = 0; QByteArray hash; QString pid; }; // hash — отпечаток содержимого (SHA-1), пусто — ещё не посчитан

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

    // Постоянные номера страниц. Работа над страницей (слои, фразы) привязана к её pid, а не к имени файла
    // и не к порядку: файл можно переименовать, страницы — переставить или добавить.
    // scanned — страницы папки сейчас (без pid); known — как их запомнил проект. Узнаёт страницу по имени
    // (если файл не менялся или отпечаток тот же), иначе по отпечатку (файл переименовали); остальным даёт новый pid.
    static QList<Page> reconcile(const QList<Page> &scanned, const QList<Page> &known);

    // Документ страницы (слои без картинок) — текстом JSON
    QByteArray doc(const QString &pid) const;
    bool setDoc(const QString &pid, const QByteArray &json);   // пусто — убрать документ

    // Картинки слоёв: ключ — отпечаток содержимого, одинаковые картинки хранятся один раз
    bool hasBlob(const QByteArray &key) const;
    QByteArray blob(const QByteArray &key) const;
    bool putBlob(const QByteArray &key, const QByteArray &data);
    // Убрать картинки, на которые больше не ссылается ни один документ; сколько убрано
    int dropBlobsExcept(const QSet<QByteArray> &used);

    // Что уже записано в «Готово»: страница (pid), формат (расширение), имя файла и отметка того, из чего он сделан.
    // По этому списку кнопка «Релиз» понимает, какие страницы новые или изменились, и какие файлы — её собственные.
    struct Exported { QString pid, ext, file, stamp; };
    QList<Exported> exported() const;
    bool setExported(const QList<Exported> &list);   // одной транзакцией, заменяет весь список

    // Фразы главы (шаг «Найти текст»). n — сквозной номер на всю главу (перевод привязан к нему), pid — страница,
    // ord — порядок чтения на странице. kind: dialog — реплика, sfx — звук, skip — «не трогать».
    struct Phrase {
        int n = 0;
        QString pid;
        int ord = 0;
        int x = 0, y = 0, w = 0, h = 0;
        QString cls;        // text_bubble — в пузыре, text_free — поверх рисунка
        QString kind;
        QString en;         // распознанный текст оригинала
        QString orient;     // h, stack, ccw, cw
        bool simple = false;  // ровный фон — чистится без нейросети
        bool manual = false;  // рамку поправили или фразу добавили вручную
        double score = 0;     // уверенность распознавания
        double det = 0;       // уверенность детектора
        QString ru;           // перевод (шаг «Перевод»): пусто — нет; «-» — оставить как в оригинале
        bool operator==(const Phrase &) const = default;
    };
    // На каких страницах уже искали и какой тогда была картинка (размер и время файла)
    struct Searched { QString pid; qint64 size = 0, mtimeMs = 0; bool operator==(const Searched &) const = default; };
    QList<Phrase> phrases() const;
    QList<Searched> searched() const;
    bool setFound(const QList<Phrase> &phrases, const QList<Searched> &searched);   // одной транзакцией, заменяет всё

    bool transaction() { return m_db.transaction(); }
    bool commit() { return m_db.commit(); }
    void rollback() { m_db.rollback(); }

    static constexpr int kSchema = 5;

private:
    bool exec(const QString &sql);
    QSqlDatabase m_db;
    QString m_name, m_dir;
};
