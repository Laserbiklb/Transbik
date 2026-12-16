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
    // Ответ на вопрос «Это глава «…»?» или «Продолжить «…»?» (см. movedFound, knownFound):
    // продолжить с прежней работой или открыть как новую
    Q_INVOKABLE QString continueMoved();
    Q_INVOKABLE QString openAsNew();
    // «Указать, где теперь папка» у главы с пропавшей папкой
    Q_INVOKABLE QString relink(int row, const QString &folder);
    Q_INVOKABLE QString remove(int row);   // возвращает имя убранной главы
    Q_INVOKABLE void undoRemove();
    Q_INVOKABLE void forgetUndo();

signals:
    void countChanged();
    void openChanged();
    void chapterOpened(const QString &id, const QString &folder);
    // В открываемой папке лежат страницы главы, у которой папка пропала: её перенесли или переименовали
    void movedFound(const QString &name, const QString &was, const QString &now, int matched, int total, const QString &thumb);
    // Эту папку уже открывали, а потом главу убрали из списка (или она ушла за восьмую): её работа сохранилась
    void knownFound(const QString &name, const QString &folder, const QString &thumb);
    void openFailed(const QString &message, const QString &folder);

private:
    explicit RecentModel(QObject *parent = nullptr);
    void checkFolders();
    void save();
    RecentStore m_store;
    QList<bool> m_missing;
    QString m_openId;
    QTimer m_checkTimer;
    QFutureWatcher<QList<bool>> m_checkWatch;
    struct Moved { int ticket = 0; QString folder; QStringList pages;
                   QString knownId;                       // проект этой самой папки уже есть (главу убирали из списка)
                   QString id, was; int matched = 0, total = 0; };  // глава с пропавшей папкой, чьи страницы тут лежат
    QString finishOpen(const QString &folder, const QStringList &pages, const QString &knownId = {});
    QFutureWatcher<Moved> m_movedWatch;
    Moved m_moved;      // ждёт ответа пользователя
    int m_ticket = 0;   // номер последнего запроса: ответ на устаревший не нужен
};
