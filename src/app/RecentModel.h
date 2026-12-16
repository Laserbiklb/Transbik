#pragma once
#include "core/RecentStore.h"
#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QQmlEngine>
#include <QTimer>

// Недавние главы для стартового экрана.
class RecentModel : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(Recent)
    QML_SINGLETON
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString openId READ openId NOTIFY openChanged)
    Q_PROPERTY(QString openName READ openName NOTIFY openChanged)
public:
    enum Role { NameRole = Qt::UserRole + 1, OpenedRole, PagesRole, FoundRole, TranslatedRole, InsertedRole,
                StatusRole, MissingRole, IsOpenRole, ThumbRole };

    static RecentModel *instance();
    static RecentModel *create(QQmlEngine *, QJSEngine *);
    void load();

    int rowCount(const QModelIndex & = {}) const override { return int(m_store.entries().size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return rowCount(); }
    QString openId() const { return m_openId; }
    QString openName() const;
    QString folderAt(int row) const;

    // Открыть папку главы или папку перетащенной картинки. Пусто — открыто, иначе что не так.
    Q_INVOKABLE QString openFolder(const QString &pathOrUrl);
    Q_INVOKABLE QString openAt(int row);
    // «Указать, где теперь папка» у главы с пропавшей папкой
    Q_INVOKABLE QString relink(int row, const QString &folder);
    Q_INVOKABLE QString remove(int row);   // возвращает имя убранной главы
    Q_INVOKABLE void undoRemove();
    Q_INVOKABLE void forgetUndo();

signals:
    void countChanged();
    void openChanged();
    void chapterOpened(const QString &id, const QString &folder);

private:
    explicit RecentModel(QObject *parent = nullptr);
    void checkFolders();
    void save();
    RecentStore m_store;
    QList<bool> m_missing;
    QString m_openId;
    QTimer m_checkTimer;
    QFutureWatcher<QList<bool>> m_checkWatch;
};
