#include "Fingerprint.h"
#include "Project.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>

namespace Fingerprint {

QByteArray fileHash(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash h(QCryptographicHash::Sha1);
    return h.addData(&f) ? h.result() : QByteArray();
}

bool enough(int matched, int total) { return total > 0 && matched == total; }

Match findMoved(const QStringList &newPages, const QList<Candidate> &candidates,
                const std::function<QByteArray(const QString &)> &hash) {
    if (candidates.isEmpty() || newPages.isEmpty())
        return {};
    // Файлы новой папки по размеру
    QHash<qint64, QStringList> bySize;
    for (const QString &p : newPages)
        bySize[QFileInfo(p).size()] << p;
    QHash<QString, QByteArray> hashes; // содержимое каждого файла читается не больше одного раза
    auto hashOf = [&](const QString &p) {
        auto it = hashes.constFind(p);
        return it != hashes.constEnd() ? *it : *hashes.insert(p, hash(p));
    };

    Match best;
    for (const Candidate &c : candidates) {
        const int total = int(c.pages.size());
        if (total == 0)
            continue;
        // Дешёвая сверка: сколько страниц могло бы совпасть по размеру (каждый файл считается один раз)
        QHash<qint64, int> left;
        for (auto it = bySize.constBegin(); it != bySize.constEnd(); ++it)
            left[it.key()] = int(it.value().size());
        int possible = 0;
        for (const Print &p : c.pages)
            if (!p.hash.isEmpty() && left.value(p.size) > 0) {
                --left[p.size];
                ++possible;
            }
        if (!enough(possible, total))
            continue;
        // Точная сверка по содержимому
        QSet<QString> used;
        int matched = 0;
        for (const Print &p : c.pages) {
            if (p.hash.isEmpty())
                continue;
            for (const QString &file : bySize.value(p.size)) {
                if (!used.contains(file) && hashOf(file) == p.hash) {
                    used.insert(file);
                    ++matched;
                    break;
                }
            }
        }
        if (enough(matched, total)
            && (matched * qint64(qMax(best.total, 1)) > best.matched * qint64(total) // доля больше
                || (!best.found()) || (matched * qint64(best.total) == best.matched * qint64(total) && matched > best.matched)))
            best = {c.id, matched, total};
    }
    return best;
}

Stored ofProject(const QString &projectDir) {
    Stored out;
    if (!QFileInfo::exists(QDir(projectDir).filePath(QStringLiteral("project.sqlite"))))
        return out;
    Project p;
    if (!p.open(projectDir))
        return out;
    out.folder = p.meta(QStringLiteral("folder")).toString();
    out.detached = p.meta(QStringLiteral("detached"), 0).toInt() != 0;
    for (const Project::Page &pg : p.pages())
        out.pages << Print{pg.size, pg.hash};
    return out;
}

bool detach(const QString &projectDir) {
    Project p;
    return QFileInfo::exists(QDir(projectDir).filePath(QStringLiteral("project.sqlite"))) && p.open(projectDir)
           && p.setMeta(QStringLiteral("detached"), 1);
}

bool samePath(const QString &a, const QString &b) {
#ifdef Q_OS_WIN
    return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
#else
    return QDir::cleanPath(a) == QDir::cleanPath(b);
#endif
}

}
