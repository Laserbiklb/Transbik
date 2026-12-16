#pragma once
#include "core/Project.h"
#include <QAbstractListModel>
#include <QQmlEngine>
#include <QFutureWatcher>
#include <QTimer>

class Settings;

// Открытая глава: страницы, текущая страница и шаг, сохранение проекта.
// «Сохранить» (Ctrl+S) и автосохранение пишут только проект.
class Chapter : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool isOpen READ isOpen NOTIFY openChanged)
    Q_PROPERTY(QString name READ name NOTIFY openChanged)
    Q_PROPERTY(int pageCount READ pageCount NOTIFY openChanged)
    Q_PROPERTY(int page READ page WRITE setPage NOTIFY pageChanged)          // с нуля
    Q_PROPERTY(QString pagePath READ pagePath NOTIFY pageChanged)
    Q_PROPERTY(int step READ step WRITE setStep NOTIFY stepChanged)          // 1…4
    Q_PROPERTY(QString saveState READ saveState NOTIFY saveStateChanged)     // saved | dirty | saving
public:
    enum Role { NumberRole = Qt::UserRole + 1, ThumbRole };
    static Chapter *instance();
    static Chapter *create(QQmlEngine *, QJSEngine *);
    void init(Settings *settings);

    int rowCount(const QModelIndex & = {}) const override { return int(m_pages.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool isOpen() const { return m_project.isOpen(); }
    QString name() const { return m_name; }
    int pageCount() const { return int(m_pages.size()); }
    int page() const { return m_page; }
    void setPage(int p);
    QString pagePath() const { return m_pages.value(m_page); }
    int step() const { return m_step; }
    void setStep(int s);
    QString saveState() const { return m_saving ? QStringLiteral("saving") : m_dirty ? QStringLiteral("dirty") : QStringLiteral("saved"); }

    // Пусто — открыта; иначе что не так. Глава открывается с того же места: та же страница и шаг.
    Q_INVOKABLE QString open(const QString &id, const QString &folder);
    Q_INVOKABLE void close();
    Q_INVOKABLE bool save();
    Q_INVOKABLE void showFolder(); // открыть в Проводнике папку, где лежит комикс

signals:
    void openChanged();
    void pageChanged();
    void stepChanged();
    void saveStateChanged();

private:
    explicit Chapter(QObject *parent = nullptr);
    void touch();
    void applyAutosave();
    Settings *m_settings = nullptr;
    Project m_project;
    QString m_id, m_name, m_folder;
    QStringList m_pages;
    int m_page = 0, m_step = 1;
    bool m_dirty = false, m_saving = false, m_afterEach = false;
    QTimer m_autosave, m_place;
    void savePlace();
    // Отпечатки страниц считаются в фоне после открытия — по ним глава узнаётся, если папку перенесут
    struct Prints { QString id; QList<Project::Page> pages; };
    void startPrints(const QList<Project::Page> &pages);
    QFutureWatcher<Prints> m_prints;
};
