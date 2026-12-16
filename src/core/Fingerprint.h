#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

// Отпечатки страниц: по ним программа узнаёт главу, папку которой перенесли или переименовали.
// Отпечаток — размер файла и SHA-1 всего содержимого; имя файла и дата не участвуют.
namespace Fingerprint {

struct Print {
    qint64 size = 0;
    QByteArray hash;
    bool operator==(const Print &o) const { return size == o.size && hash == o.hash; }
};

struct Candidate {  // глава из «Недавних», у которой папка пропала
    QString id;
    QList<Print> pages;
};

struct Match {
    QString id;       // пусто — ни одна не подошла
    int matched = 0;  // сколько страниц той главы нашлось в новой папке
    int total = 0;    // сколько страниц было в той главе
    bool found() const { return !id.isEmpty(); }
};

QByteArray fileHash(const QString &path);

// Главу считаем той же, только если в новой папке нашлись все её страницы (решение 16 декабря).
// Лишние файлы в новой папке не мешают.
bool enough(int matched, int total);

// Ищет среди пропавших глав ту, чьи страницы лежат в новой папке. Сначала сверяет размеры файлов —
// содержимое читается, только если размеры совпали (обычная новая глава не читается вовсе).
// hash — чем считать отпечаток файла (в тестах подменяется).
Match findMoved(const QStringList &newPages, const QList<Candidate> &candidates,
                const std::function<QByteArray(const QString &)> &hash = fileHash);

// Что проект главы (data/Проекты/<id>) помнит о ней: папку и отпечатки страниц. Пусто, если проекта нет.
struct Stored {
    QString folder;
    bool detached = false; // от этого проекта отказались («Начать заново») — больше его не предлагаем
    QList<Print> pages;
};
Stored ofProject(const QString &projectDir);

// Одна и та же папка? (в Windows регистр букв не важен)
bool samePath(const QString &a, const QString &b);

// «Начать заново»: проект остаётся на диске, но программа его больше не предлагает.
bool detach(const QString &projectDir);

}
