#include "RecentStore.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

namespace {
const char *const kMonths[] = {"янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек"};

double part(int done, int total) {
    if (total <= 0 || done <= 0)
        return 0;
    return done >= total ? 1.0 : 0.5;
}

QString samePathKey(const QString &p) {
    QString k = QDir::cleanPath(p);
#ifdef Q_OS_WIN
    k = k.toLower(); // в Windows регистр букв в пути не важен
#endif
    return k;
}
}

double RecentEntry::foundPart() const { return found ? 1.0 : 0.0; }
double RecentEntry::translatedPart() const { return part(translated, phrases); }
double RecentEntry::insertedPart() const { return part(insertedPages, textPages); }

QString RecentEntry::statusText() const {
    if (!found)
        return QStringLiteral("Ещё не начата");
    if (phrases > 0 && translated >= phrases && textPages > 0 && insertedPages >= textPages)
        return QStringLiteral("Все шаги пройдены · Готово");
    if (insertedPages > 0)
        return QStringLiteral("Вставка: %1 из %2 стр.").arg(insertedPages).arg(textPages);
    if (translated > 0)
        return QStringLiteral("Перевод: %1 из %2").arg(translated).arg(phrases);
    const int m10 = phrases % 10, m100 = phrases % 100;
    const char *w = (m10 == 1 && m100 != 11) ? "фраза" : (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) ? "фразы" : "фраз";
    return QStringLiteral("Найдено %1 %2").arg(phrases).arg(QString::fromUtf8(w));
}

QString RecentStore::openedText(const QDateTime &when, const QDateTime &now) {
    const QDate d = when.date(), today = now.date();
    const QString hm = when.toString(QStringLiteral("HH:mm"));
    if (d == today)
        return QStringLiteral("сегодня, %1").arg(hm);
    if (d == today.addDays(-1))
        return QStringLiteral("вчера, %1").arg(hm);
    const QString dm = QStringLiteral("%1 %2").arg(d.day()).arg(QString::fromUtf8(kMonths[d.month() - 1]));
    return d.year() == today.year() ? dm : QStringLiteral("%1 %2").arg(dm).arg(d.year());
}

bool RecentStore::load() {
    m_items.clear();
    QFile f(m_file);
    if (!f.exists())
        return true;
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray())
        return false;
    for (const QJsonValue &v : doc.array()) {
        const QJsonObject o = v.toObject();
        RecentEntry e;
        e.id = o.value(QLatin1String("id")).toString();
        e.path = o.value(QLatin1String("path")).toString();
        e.name = o.value(QLatin1String("name")).toString();
        e.firstPage = o.value(QLatin1String("firstPage")).toString();
        e.firstPageMtime = qint64(o.value(QLatin1String("firstPageMtime")).toDouble());
        e.pages = o.value(QLatin1String("pages")).toInt();
        e.opened = QDateTime::fromMSecsSinceEpoch(qint64(o.value(QLatin1String("opened")).toDouble()));
        e.phrases = o.value(QLatin1String("phrases")).toInt();
        e.translated = o.value(QLatin1String("translated")).toInt();
        e.textPages = o.value(QLatin1String("textPages")).toInt();
        e.insertedPages = o.value(QLatin1String("insertedPages")).toInt();
        e.found = o.value(QLatin1String("found")).toBool();
        if (!e.id.isEmpty() && !e.path.isEmpty() && m_items.size() < kMax)
            m_items << e;
    }
    return true;
}

bool RecentStore::save() const {
    QJsonArray arr;
    for (const RecentEntry &e : m_items) {
        arr << QJsonObject{{QLatin1String("id"), e.id}, {QLatin1String("path"), e.path}, {QLatin1String("name"), e.name},
                           {QLatin1String("firstPage"), e.firstPage}, {QLatin1String("firstPageMtime"), double(e.firstPageMtime)},
                           {QLatin1String("pages"), e.pages}, {QLatin1String("opened"), double(e.opened.toMSecsSinceEpoch())},
                           {QLatin1String("phrases"), e.phrases}, {QLatin1String("translated"), e.translated},
                           {QLatin1String("textPages"), e.textPages}, {QLatin1String("insertedPages"), e.insertedPages},
                           {QLatin1String("found"), e.found}};
    }
    QSaveFile f(m_file);
    return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(arr).toJson()) >= 0 && f.commit();
}

int RecentStore::indexOfPath(const QString &folder) const {
    const QString key = samePathKey(folder);
    for (int i = 0; i < m_items.size(); ++i)
        if (samePathKey(m_items[i].path) == key)
            return i;
    return -1;
}

int RecentStore::indexOfId(const QString &id) const {
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items[i].id == id)
            return i;
    return -1;
}

QString RecentStore::touch(const QString &folder, int pages, const QString &firstPage, const QDateTime &now, const QString &knownId) {
    RecentEntry e;
    const int row = indexOfPath(folder);
    if (row >= 0) {
        e = m_items.takeAt(row);
    } else {
        e.id = knownId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : knownId;
        e.name = QFileInfo(QDir::cleanPath(folder)).fileName();
    }
    e.path = QDir::cleanPath(folder);
    e.pages = pages;
    e.firstPage = firstPage;
    e.firstPageMtime = QFileInfo(firstPage).lastModified().toMSecsSinceEpoch();
    e.opened = now;
    m_items.prepend(e);
    while (m_items.size() > kMax)
        m_items.removeLast();
    return e.id;
}

void RecentStore::update(int row, const RecentEntry &e) {
    if (row >= 0 && row < m_items.size())
        m_items[row] = e;
}

void RecentStore::remove(int row) {
    if (row < 0 || row >= m_items.size())
        return;
    m_removed = m_items.takeAt(row);
    m_removedRow = row;
    m_hasRemoved = true;
}

int RecentStore::undoRemove() {
    if (!m_hasRemoved)
        return -1;
    m_hasRemoved = false;
    // Пока глава была убрана, список мог заполниться — тогда лишняя (самая старая) уходит.
    const int row = qBound(0, m_removedRow, int(m_items.size()));
    m_items.insert(row, m_removed);
    while (m_items.size() > kMax)
        m_items.removeLast();
    return row < m_items.size() ? row : -1;
}

void RecentStore::forgetUndo() { m_hasRemoved = false; }
