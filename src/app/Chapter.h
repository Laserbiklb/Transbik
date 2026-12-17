#pragma once
#include "core/Project.h"
#include "PhraseList.h"
#include <atomic>
#include <memory>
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
    // ---- Шаг 1 «Найти текст» ----
    Q_PROPERTY(PhraseList *pagePhrases READ pagePhrases CONSTANT)            // фразы открытой страницы
    Q_PROPERTY(int phraseCount READ phraseCount NOTIFY phrasesChanged)       // фраз на главе
    Q_PROPERTY(int searchedPages READ searchedPages NOTIFY phrasesChanged)   // страниц, где уже искали
    Q_PROPERTY(int newPages READ newPages NOTIFY phrasesChanged)             // где ещё не искали или файл изменился
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY selectedChanged) // номер выбранной фразы, 0 — нет
    Q_PROPERTY(QString sfx READ sfx WRITE setSfx NOTIFY sfxChanged)          // звуки: translate | erase | skip
    // ---- Работа (полоса внизу окна) ----
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString busyTitle READ busyTitle NOTIFY busyChanged)          // «Поиск текста · стр. 5 из 12»
    Q_PROPERTY(int busyDone READ busyDone NOTIFY busyChanged)
    Q_PROPERTY(int busyTotal READ busyTotal NOTIFY busyChanged)
    Q_PROPERTY(QString busyEta READ busyEta NOTIFY busyChanged)              // «осталось ≈ 40 с»
    Q_PROPERTY(QString device READ device NOTIFY busyChanged)                // кто считает: «видеокарта», «процессор»
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)          // последнее сообщение внизу слева
    Q_PROPERTY(bool messageOk READ messageOk NOTIFY messageChanged)          // сообщение об успехе (галочка)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
public:
    enum Role { NumberRole = Qt::UserRole + 1, ThumbRole, StateRole };   // state: "" | waiting | working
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

    PhraseList *pagePhrases() { return &m_pagePhrases; }
    int phraseCount() const { return int(m_phrases.size()); }
    int searchedPages() const;
    int newPages() const;
    int selected() const { return m_selected; }
    void setSelected(int n);
    QString sfx() const { return m_sfx; }
    void setSfx(const QString &v);
    bool busy() const { return m_busy; }
    QString busyTitle() const { return m_busyTitle; }
    int busyDone() const { return m_busyDone; }
    int busyTotal() const { return m_busyTotal; }
    QString busyEta() const { return m_busyEta; }
    QString device() const { return m_device; }
    QString message() const { return m_message; }
    bool messageOk() const { return m_messageOk; }
    bool canUndo() const { return !m_undo.isEmpty() && !m_busy; }
    bool canRedo() const { return !m_redo.isEmpty() && !m_busy; }

    // Найти текст: everything — на всех страницах заново (номера с нуля); иначе только там, где ещё не искали
    // или файл изменился (у найденных фраз номера не меняются, новые получают следующие свободные).
    // Пусто — работа началась; иначе — почему нет.
    Q_INVOKABLE QString findText(bool everything);
    Q_INVOKABLE void stop();
    // Ctrl+Z / Ctrl+Shift+Z: поиск — один шаг истории (глава как до поиска, со старыми номерами)
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    // Правка фразы: текст оригинала и тип (dialog | sfx | skip)
    Q_INVOKABLE void setPhraseText(int n, const QString &text);
    Q_INVOKABLE void setPhraseKind(int n, const QString &kind);
    Q_INVOKABLE void selectNext(int step);   // соседняя фраза главы по номеру (переходит на её страницу)

signals:
    void openChanged();
    void pageChanged();
    void stepChanged();
    void saveStateChanged();
    void phrasesChanged();
    void selectedChanged();
    void sfxChanged();
    void busyChanged();
    void messageChanged();
    void historyChanged();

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

    // ---- Фразы ----
    QStringList m_pids;                         // pid каждой страницы, по порядку
    QList<Project::Phrase> m_phrases;           // все фразы главы
    QList<Project::Searched> m_searched;
    PhraseList m_pagePhrases;
    int m_selected = 0;
    QString m_sfx = QStringLiteral("translate");
    void refreshPage();
    void phrasesEdited();                       // фразы поменялись: страница, счётчики, «есть несохранённое»
    QList<Project::Phrase> pagePhraseList(int page) const;
    // История (пока — только фразы)
    struct Snapshot { QList<Project::Phrase> phrases; QList<Project::Searched> searched; QString label; };
    QList<Snapshot> m_undo, m_redo;
    int phraseIndex(int n) const;
    void remember(const QString &label);
    void restore(const Snapshot &s);
    // Работа в фоне
    bool m_busy = false;
    QString m_busyTitle, m_busyEta, m_device, m_message;
    bool m_messageOk = false;
    int m_busyDone = 0, m_busyTotal = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QHash<int, QString> m_pageState;            // номер страницы → waiting | working
    quint64 m_job = 0;
    void setMessage(const QString &text, bool ok = false);
    void setBusy(bool on, const QString &title = {});
    void pageStateChanged(int page);
};
