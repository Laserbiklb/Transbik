#pragma once
#include "core/Project.h"
#include <QAbstractListModel>
#include <QQmlEngine>
#include <QSet>

// Фразы открытой страницы — для списка справа и рамок на странице (в порядке чтения)
class PhraseList : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("фразы страницы даёт Chapter")
    Q_PROPERTY(int count READ count NOTIFY countChanged)
public:
    enum Role { NRole = Qt::UserRole + 1, KindRole, TextRole, ScoreRole, XRole, YRole, WRole, HRole, ClsRole, ManualRole, ReadingRole, FreshRole };
    explicit PhraseList(QObject *parent = nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex & = {}) const override { return int(m_items.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return int(m_items.size()); }
    // Новый список страницы: тот же состав (те же номера) — меняются только поля, рамки на странице не мигают
    // reading — номера фраз, где сейчас перечитывается текст; fresh — из них только что добавленные (текста ещё нет)
    void set(const QList<Project::Phrase> &items, const QSet<int> &reading = {}, const QSet<int> &fresh = {});
    Q_INVOKABLE int indexOf(int n) const;
    Q_INVOKABLE QVariantMap get(int row) const;

signals:
    void countChanged();

private:
    QList<Project::Phrase> m_items;
    QSet<int> m_reading, m_fresh;
};
