#include "PhraseList.h"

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
    default: return {};
    }
}

QHash<int, QByteArray> PhraseList::roleNames() const {
    return {{NRole, "n"}, {KindRole, "kind"}, {TextRole, "text"}, {ScoreRole, "score"}, {XRole, "bx"}, {YRole, "by"},
            {WRole, "bw"}, {HRole, "bh"}, {ClsRole, "cls"}, {ManualRole, "manual"}};
}

void PhraseList::set(const QList<Project::Phrase> &items) {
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
            {"cls", p.cls}, {"manual", p.manual}};
}
