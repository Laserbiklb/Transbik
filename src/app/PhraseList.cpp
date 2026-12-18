#include "PhraseList.h"
#include "core/Translation.h"

QVariant PhraseList::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_items.size())
        return {};
    const Project::Phrase &p = m_items[index.row()];
    switch (role) {
    case NRole: return p.n;
    case KindRole: return p.kind;
    case TextRole: return p.en;
    case ScoreRole: return p.score;
    case XRole: return p.x;
    case YRole: return p.y;
    case WRole: return p.w;
    case HRole: return p.h;
    case ClsRole: return p.cls;
    case ManualRole: return p.manual;
    case ReadingRole: return m_reading.contains(p.n);
    case FreshRole: return m_fresh.contains(p.n);
    case RuRole: return p.ru;
    case NeedsRole: return needs(p);
    case PageRole: return m_pages.value(p.pid);
    case ErrorsRole: return m_errors ? m_errors(p) : QVariantList();
    case WorkingRole: return m_working.contains(p.n);
    case ResultRole: return m_result ? m_result(p) : QVariantMap();
    default: return {};
    }
}

QHash<int, QByteArray> PhraseList::roleNames() const {
    return {{NRole, "n"}, {KindRole, "kind"}, {TextRole, "text"}, {ScoreRole, "score"}, {XRole, "bx"}, {YRole, "by"},
            {WRole, "bw"}, {HRole, "bh"}, {ClsRole, "cls"}, {ManualRole, "manual"},
            {ReadingRole, "reading"}, {FreshRole, "fresh"}, {RuRole, "ru"}, {NeedsRole, "needs"}, {PageRole, "page"}, {ErrorsRole, "errors"}, {WorkingRole, "working"}, {ResultRole, "result"}};
}

bool PhraseList::needs(const Project::Phrase &p) const { return Translation::needs(p, m_sfxTranslate); }

int PhraseList::missing() const {
    int n = 0;
    for (const Project::Phrase &p : m_all)
        n += isMissing(p);
    return n;
}

QList<Project::Phrase> PhraseList::visible(const QList<Project::Phrase> &all, bool refilter) const {
    if (!m_missingOnly)
        return all;
    QSet<int> shown;
    if (!refilter)
        for (const Project::Phrase &p : m_items)
            shown << p.n;
    QList<Project::Phrase> out;
    for (const Project::Phrase &p : all)
        if (isMissing(p) || shown.contains(p.n))
            out << p;
    return out;
}

void PhraseList::apply(const QList<Project::Phrase> &items) {
    bool sameRows = items.size() == m_items.size();
    for (int i = 0; sameRows && i < items.size(); ++i)
        sameRows = items[i].n == m_items[i].n;
    if (sameRows) {
        for (int i = 0; i < items.size(); ++i)
            if (!(items[i] == m_items[i])) {
                m_items[i] = items[i];
                emit dataChanged(index(i), index(i));
            }
        return;
    }
    beginResetModel();
    m_items = items;
    endResetModel();
    emit countChanged();
}

void PhraseList::set(const QList<Project::Phrase> &items, const QSet<int> &reading, const QSet<int> &fresh, bool refilter) {
    const int oldTotal = total(), oldMissing = missing();
    // чтение и «новая» тоже меняют строку: такие строки обновляются, даже если сама фраза та же
    QSet<int> touched;
    for (const Project::Phrase &p : items)
        if (reading.contains(p.n) != m_reading.contains(p.n) || fresh.contains(p.n) != m_fresh.contains(p.n))
            touched << p.n;
    m_all = items;
    m_reading = reading;
    m_fresh = fresh;
    const QList<Project::Phrase> vis = visible(items, refilter);
    const int before = int(m_items.size());
    apply(vis);
    if (before == m_items.size() && !touched.isEmpty())
        for (int i = 0; i < m_items.size(); ++i)
            if (touched.contains(m_items[i].n))
                emit dataChanged(index(i), index(i));
    if (oldTotal != total() || oldMissing != missing())
        emit countsChanged();
}

void PhraseList::setContext(bool sfxTranslate, const QHash<QString, int> &pages) {
    if (sfxTranslate == m_sfxTranslate && pages == m_pages)
        return;
    const int oldMissing = missing();
    m_sfxTranslate = sfxTranslate;
    m_pages = pages;
    apply(visible(m_all, true));
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(int(m_items.size()) - 1), {NeedsRole, PageRole});
    if (oldMissing != missing())
        emit countsChanged();
}

void PhraseList::setMissingOnly(bool on) {
    if (on == m_missingOnly)
        return;
    m_missingOnly = on;
    apply(visible(m_all, true));
    emit missingOnlyChanged();
}

int PhraseList::indexOf(int n) const {
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items[i].n == n)
            return i;
    return -1;
}

QVariantMap PhraseList::get(int row) const {
    if (row < 0 || row >= m_items.size())
        return {};
    const Project::Phrase &p = m_items[row];
    return {{"n", p.n}, {"kind", p.kind}, {"text", p.en}, {"score", p.score}, {"bx", p.x}, {"by", p.y}, {"bw", p.w}, {"bh", p.h},
            {"cls", p.cls}, {"manual", p.manual},
            {"reading", m_reading.contains(p.n)}, {"fresh", m_fresh.contains(p.n)},
            {"ru", p.ru}, {"needs", needs(p)}, {"page", m_pages.value(p.pid)}, {"errors", m_errors ? m_errors(p) : QVariantList()}, {"working", m_working.contains(p.n)},
            {"result", m_result ? m_result(p) : QVariantMap()}};
}

void PhraseList::refreshErrors() {
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(int(m_items.size()) - 1), {ErrorsRole});
}

void PhraseList::setWorking(const QSet<int> &numbers) {
    if (numbers == m_working)
        return;
    m_working = numbers;
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(int(m_items.size()) - 1), {WorkingRole});
}

void PhraseList::refreshResult() {
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(int(m_items.size()) - 1), {ResultRole});
}
