#pragma once
#include "core/FolderScan.h"
#include <QAbstractListModel>
#include <QQmlEngine>

// Своё окно выбора папки: диски и быстрые папки, строка пути (можно вставить путь),
// миниатюры картинок, поиск по имени, сортировка. Для главы видно, сколько в папке картинок.
class FolderBrowser : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString path READ path NOTIFY pathChanged)            // пусто — «Недавние главы»
    Q_PROPERTY(QString displayPath READ displayPath NOTIFY pathChanged)
    Q_PROPERTY(QVariantList crumbs READ crumbs NOTIFY pathChanged)
    Q_PROPERTY(bool canBack READ canBack NOTIFY pathChanged)
    Q_PROPERTY(bool canForward READ canForward NOTIFY pathChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(int sort READ sort WRITE setSort NOTIFY sortChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(int herePictures READ herePictures NOTIFY pathChanged)
    Q_PROPERTY(QString hereName READ hereName NOTIFY pathChanged)
    Q_PROPERTY(QVariantList places READ places CONSTANT)
    Q_PROPERTY(QVariantList drives READ drives NOTIFY pathChanged)
    // Что выбираем: главу (у папок — сколько картинок) или любую папку; exts — ещё и файлы с этими расширениями
    Q_PROPERTY(bool chapters MEMBER m_chapters NOTIFY modeChanged)
    Q_PROPERTY(QStringList exts MEMBER m_exts NOTIFY modeChanged)
public:
    enum Role { NameRole = Qt::UserRole + 1, PathRole, PicturesRole, SubtitleRole, ThumbsRole, IsFileRole };
    explicit FolderBrowser(QObject *parent = nullptr);

    int rowCount(const QModelIndex & = {}) const override { return int(m_view.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString path() const { return m_path; }
    QString displayPath() const;
    QVariantList crumbs() const;
    bool canBack() const { return !m_back.isEmpty(); }
    bool canForward() const { return !m_forward.isEmpty(); }
    QString filter() const { return m_filter; }
    void setFilter(const QString &f);
    int sort() const { return m_sort; }
    void setSort(int s);
    bool loading() const { return m_loading; }
    int herePictures() const { return m_here.pictures; }
    QString hereName() const { return m_here.name; }
    QVariantList places() const;
    QVariantList drives() const;

    Q_INVOKABLE void start(const QString &preferred);
    Q_INVOKABLE bool open(const QString &pathOrUrl);   // false — такой папки нет
    Q_INVOKABLE void openRecent();
    Q_INVOKABLE void back();
    Q_INVOKABLE void forward();
    Q_INVOKABLE QString picturesText(int n) const { return FolderScan::picturesText(n); }

signals:
    void pathChanged();
    void filterChanged();
    void sortChanged();
    void loadingChanged();
    void modeChanged();

private:
    void go(const QString &path, bool remember);
    void rebuild();
    QString m_path = QStringLiteral("?");
    QStringList m_back, m_forward;
    QString m_filter;
    int m_sort = 0;
    bool m_chapters = true;
    QStringList m_exts;
    bool m_loading = false;
    quint64 m_scan = 0;
    FolderInfo m_here;
    QList<FolderInfo> m_all, m_view;
};
