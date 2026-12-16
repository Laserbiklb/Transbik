#include "Release.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QSet>
#include <QThreadPool>
#include <QtConcurrent>

namespace Release {
namespace {
QString keyOf(const QString &pid, const QString &ext) { return pid + QLatin1Char('\n') + ext; }
// Windows не различает регистр в именах файлов
QString low(const QString &name) { return name.toLower(); }
}

QString stampFor(const QString &pageStamp, const Export::Options &o) {
    QCryptographicHash h(QCryptographicHash::Sha1);
    h.addData(pageStamp.toUtf8());
    const bool lossy = o.format != Export::Format::Png && !(o.format == Export::Format::Webp && o.lossless);
    // Качество важно только там, где оно есть; предел веса — всегда
    h.addData(QStringLiteral("|%1|%2|%3|%4").arg(int(o.format)).arg(lossy ? qBound(1, o.quality, 100) : 0).arg(o.lossless ? 1 : 0).arg(qMax<qint64>(0, o.maxBytes)).toUtf8());
    return QString::fromLatin1(h.result().toHex());
}

QString fileName(int number, Export::Format format) { return QStringLiteral("%1.%2").arg(number).arg(Export::extension(format)); }

Plan plan(const QList<Page> &pages, const QList<Export::Options> &formats, const QList<Record> &records, const QStringList &filesOnDisk,
          bool psd, const QString &psdStamp) {
    Plan p;
    QSet<QString> disk;
    for (const QString &f : filesOnDisk)
        disk << low(f);
    QHash<QString, Record> known;
    for (const Record &r : records)
        known.insert(keyOf(r.pid, r.ext), r);
    QSet<QString> wantedKeys, targets, pagesWritten;
    for (int i = 0; i < pages.size(); ++i) {
        for (const Export::Options &o : formats) {
            const QString ext = Export::extension(o.format), target = fileName(i + 1, o.format), stamp = stampFor(pages[i].stamp, o);
            const QString key = keyOf(pages[i].pid, ext);
            wantedKeys << key;
            targets << low(target);
            const auto it = known.constFind(key);
            const bool fresh = it != known.constEnd() && it->stamp == stamp && disk.contains(low(it->file));
            if (fresh) {
                if (it->file != target)
                    p.renames << Rename{pages[i].pid, ext, it->file, target};
                continue;
            }
            p.writes << Write{pages[i].pid, i + 1, o, false, target, stamp};
            pagesWritten << pages[i].pid;
            // старый файл этой страницы под другим номером больше не нужен
            if (it != known.constEnd() && it->file != target && disk.contains(low(it->file)))
                p.deletes << it->file;
        }
    }
    // PSD: только у страниц со слоями
    if (psd) {
        for (int i = 0; i < pages.size(); ++i) {
            if (!pages[i].layered)
                continue;
            const QString ext = QStringLiteral("psd"), target = QStringLiteral("%1.psd").arg(i + 1);
            QCryptographicHash h(QCryptographicHash::Sha1);
            h.addData(pages[i].stamp.toUtf8());
            h.addData(QByteArray("|psd|") + psdStamp.toUtf8());
            const QString stamp = QString::fromLatin1(h.result().toHex());
            const QString key = keyOf(pages[i].pid, ext);
            wantedKeys << key;
            targets << low(target);
            const auto it = known.constFind(key);
            const bool fresh = it != known.constEnd() && it->stamp == stamp && disk.contains(low(it->file));
            if (fresh) {
                if (it->file != target)
                    p.renames << Rename{pages[i].pid, ext, it->file, target};
                continue;
            }
            Write w;
            w.pid = pages[i].pid;
            w.number = i + 1;
            w.psd = true;
            w.file = target;
            w.stamp = stamp;
            p.writes << w;
            pagesWritten << pages[i].pid;
            if (it != known.constEnd() && it->file != target && disk.contains(low(it->file)))
                p.deletes << it->file;
        }
    }
    // Свои файлы выключенных форматов и убранных страниц
    for (const Record &r : records)
        if (!wantedKeys.contains(keyOf(r.pid, r.ext)) && disk.contains(low(r.file)))
            p.deletes << r.file;
    // Не удалять файл, имя которого займёт другая страница (его перезапишут или в него переименуют)
    QStringList deletes;
    for (const QString &d : std::as_const(p.deletes))
        if (!targets.contains(low(d)) && !deletes.contains(d))
            deletes << d;
    p.deletes = deletes;
    p.pagesToWrite = int(pagesWritten.size());
    return p;
}

Outcome apply(const QString &dirPath, const Plan &plan, const QList<Record> &records, const Render &render, int threads, const Progress &progress,
              const RenderPsd &renderPsd) {
    Outcome out;
    QDir dir(dirPath);
    if (!plan.empty() && !dir.exists() && !QDir().mkpath(dirPath)) {
        out.errors << QStringLiteral("Не удалось создать папку «%1»").arg(QDir::toNativeSeparators(dirPath));
        out.records = records;
        return out;
    }
    QHash<QString, Record> state;
    QStringList order;
    for (const Record &r : records) {
        state.insert(keyOf(r.pid, r.ext), r);
        order << keyOf(r.pid, r.ext);
    }

    QHash<QString, QString> claimed; // имя файла → чья это теперь запись
    // 1) Переименования в два шага — через временные имена: страницы могут меняться местами (1 ↔ 2)
    struct Moved { Rename r; QString temp; };
    QList<Moved> moved;
    int n = 0;
    for (const Rename &r : plan.renames) {
        const QString temp = QStringLiteral(".tb-move-%1.%2").arg(++n).arg(r.ext);
        QFile::remove(dir.filePath(temp));
        if (QFile::rename(dir.filePath(r.from), dir.filePath(temp)))
            moved << Moved{r, temp};
        else
            out.errors << QStringLiteral("Не удалось переименовать «%1»").arg(r.from);
    }
    // 2) Ненужные свои файлы (до второго шага переименований: имя может быть нужно)
    for (const QString &d : plan.deletes) {
        if (!QFile::exists(dir.filePath(d)) || QFile::remove(dir.filePath(d)))
            ++out.deleted;
        else
            out.errors << QStringLiteral("Не удалось удалить «%1»").arg(d);
    }
    for (const Moved &m : std::as_const(moved)) {
        const QString to = dir.filePath(m.r.to);
        // на месте может лежать файл другой страницы, который сейчас будет переписан под новым номером
        if (QFile::exists(to))
            QFile::remove(to);
        const QString key = keyOf(m.r.pid, m.r.ext);
        if (QFile::rename(dir.filePath(m.temp), to)) {
            ++out.renamed;
            state[key].file = m.r.to;
            claimed.insert(low(m.r.to), key);
        } else {
            // вернуть как было, чтобы файл не потерялся под временным именем
            QFile::rename(dir.filePath(m.temp), dir.filePath(m.r.from));
            out.errors << QStringLiteral("Не удалось переименовать «%1» в «%2»").arg(m.r.from, m.r.to);
        }
    }

    // 3) Запись: страница собирается один раз и сжимается во все свои форматы; страницы — одновременно
    QHash<QString, QList<Write>> byPage;
    QStringList pageOrder;
    for (const Write &w : plan.writes) {
        if (!byPage.contains(w.pid))
            pageOrder << w.pid;
        byPage[w.pid] << w;
    }
    QMutex mutex;
    int done = 0;
    const int total = int(plan.writes.size());
    QList<FileResult> results;
    QThreadPool pool;
    pool.setMaxThreadCount(threads > 0 ? threads : qMax(1, QThread::idealThreadCount()));
    QtConcurrent::blockingMap(&pool, pageOrder, [&](const QString &pid) {
        Export::Meta meta;
        bool needPicture = false;
        for (const Write &w : std::as_const(byPage[pid]))
            needPicture = needPicture || !w.psd;
        const QImage page = needPicture ? render(pid, &meta) : QImage();
        for (const Write &w : std::as_const(byPage[pid])) {
            FileResult fr;
            fr.pid = pid;
            fr.file = w.file;
            fr.number = w.number;
            fr.format = w.options.format;
            fr.psd = w.psd;
            const QString ext = w.psd ? QStringLiteral("psd") : Export::extension(w.options.format);
            if (w.psd) {
                QString why;
                const QByteArray data = renderPsd ? renderPsd(pid, &why) : QByteArray();
                if (data.isEmpty()) {
                    fr.error = QStringLiteral("Страница %1: PSD не записан (%2)").arg(w.number).arg(why.isEmpty() ? QStringLiteral("не удалось собрать") : why);
                } else if (Export::writeFile(dir.filePath(w.file), data, &why)) {
                    fr.ok = true;
                    fr.bytes = data.size();
                } else {
                    fr.error = QStringLiteral("Страница %1: не удалось записать «%2» (%3)").arg(w.number).arg(w.file, why);
                }
            } else if (page.isNull()) {
                fr.error = QStringLiteral("Страница %1: не удалось собрать картинку").arg(w.number);
            } else {
                const Export::Result r = Export::encode(page, w.options, meta);
                if (!r.ok) {
                    fr.error = QStringLiteral("Страница %1: %2").arg(w.number).arg(r.error);
                } else {
                    QString why;
                    if (Export::writeFile(dir.filePath(w.file), r.data, &why)) {
                        fr.ok = true;
                        fr.bytes = r.data.size();
                        fr.quality = r.quality;
                        fr.fits = r.fits;
                        fr.loss = r.loss;
                    } else {
                        fr.error = QStringLiteral("Страница %1: не удалось записать «%2» (%3)").arg(w.number).arg(w.file, why);
                    }
                }
            }
            QMutexLocker lock(&mutex);
            results << fr;
            if (fr.ok) {
                const QString key = keyOf(pid, ext);
                if (!state.contains(key))
                    order << key;
                state[key] = Record{pid, ext, w.file, w.stamp};
                claimed.insert(low(w.file), key);
            }
            ++done;
            if (progress)
                progress(done, total);
        }
    });
    std::sort(results.begin(), results.end(), [](const FileResult &a, const FileResult &b) {
        return a.number != b.number ? a.number < b.number : a.psd != b.psd ? !a.psd : int(a.format) < int(b.format);
    });
    for (const FileResult &fr : std::as_const(results)) {
        if (fr.ok)
            ++out.written;
        else
            out.errors << fr.error;
    }
    out.files = results;

    // Новый список: только то, что на самом деле лежит в папке, и у каждого файла один хозяин
    for (const QString &key : std::as_const(order)) {
        const Record &r = state[key];
        const auto owner = claimed.constFind(low(r.file));
        if (owner != claimed.constEnd() && *owner != key)
            continue; // это имя теперь занято другой страницей
        if (!QFile::exists(dir.filePath(r.file)))
            continue;
        out.records << r;
    }
    return out;
}
}
