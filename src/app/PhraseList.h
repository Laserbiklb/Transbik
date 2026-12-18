#pragma once
#include "core/Project.h"
#include <QAbstractListModel>
#include <QHash>
#include <QQmlEngine>
#include <QSet>
#include <functional>

// Фразы — для списка справа и рамок на странице (в порядке чтения), а на шаге «Перевод» ещё и для таблицы всей главы.
// Фильтр «Без перевода»: показаны фразы, которым нужен перевод, а его нет. Фраза, переведённая в самом списке,
// не исчезает сразу (иначе строки прыгали бы под руками) — список пересобирается при смене страницы, фильтра
// или после вставки.
class PhraseList : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("фразы страницы даёт Chapter")
    Q_PROPERTY(int count READ count NOTIFY countChanged)                    // показано сейчас
    Q_PROPERTY(int total READ total NOTIFY countsChanged)                   // всего фраз
    Q_PROPERTY(int missing READ missing NOTIFY countsChanged)               // нужен перевод, а его нет
    Q_PROPERTY(bool missingOnly READ missingOnly WRITE setMissingOnly NOTIFY missingOnlyChanged)
public:
    enum Role { NRole = Qt::UserRole + 1, KindRole, TextRole, ScoreRole, XRole, YRole, WRole, HRole, ClsRole, ManualRole, ReadingRole, FreshRole,
                RuRole, NeedsRole, PageRole, ErrorsRole, WorkingRole, ResultRole };
    explicit PhraseList(QObject *parent = nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex & = {}) const override { return int(m_items.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return int(m_items.size()); }
    int total() const { return int(m_all.size()); }
    int missing() const;
    bool missingOnly() const { return m_missingOnly; }
    void setMissingOnly(bool on);
    // Новый список: тот же состав (те же номера) — меняются только поля, рамки на странице не мигают.
    // reading — номера фраз, где сейчас перечитывается текст; fresh — из них только что добавленные (текста ещё нет).
    // refilter — заново решить, какие фразы видны при «Без перевода» (иначе видимые остаются видимыми).
    void set(const QList<Project::Phrase> &items, const QSet<int> &reading = {}, const QSet<int> &fresh = {}, bool refilter = false);
    // Нужен ли перевод звукам (звуки главы «переводить») и номера страниц (pid → номер с 1) — для ролей needs и page
    void setContext(bool sfxTranslate, const QHash<QString, int> &pages);
    // Ошибки в переводе фразы (роль errors: [{o, l, kind, what, fix}]); refreshErrors — проверка что-то нашла
    void setErrorsSource(std::function<QVariantList(const Project::Phrase &)> f) { m_errors = std::move(f); }
    void refreshErrors();
    // Как фраза прошла «Старт» (роль result: {how, state, warn}) — см. Chapter::phraseResult
    void setResultSource(std::function<QVariantMap(const Project::Phrase &)> f) { m_result = std::move(f); }
    void refreshResult();
    // Фразы, которые сейчас переводит модель (роль working — «переводится…»)
    void setWorking(const QSet<int> &numbers);
    Q_INVOKABLE int indexOf(int n) const;
    Q_INVOKABLE QVariantMap get(int row) const;

signals:
    void countChanged();
    void countsChanged();
    void missingOnlyChanged();

private:
    bool needs(const Project::Phrase &p) const;
    bool isMissing(const Project::Phrase &p) const { return needs(p) && p.ru.isEmpty(); }
    QList<Project::Phrase> visible(const QList<Project::Phrase> &all, bool refilter) const;
    void apply(const QList<Project::Phrase> &items);
    QList<Project::Phrase> m_all, m_items;
    QSet<int> m_reading, m_fresh;
    bool m_missingOnly = false, m_sfxTranslate = true;
    QHash<QString, int> m_pages;
    std::function<QVariantList(const Project::Phrase &)> m_errors;
    std::function<QVariantMap(const Project::Phrase &)> m_result;
    QSet<int> m_working;
};
