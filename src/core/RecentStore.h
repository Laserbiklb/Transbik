#pragma once
#include <QDateTime>
#include <QList>
#include <QString>

// Недавние главы стартового экрана: до 8 штук, последняя открытая наверху (data/recent.json).
struct RecentEntry {
    QString id;            // имя папки проекта в data/Проекты
    QString path;          // папка главы
    QString name;          // имя папки
    QString firstPage;     // первая страница по естественной сортировке — картинка карточки
    qint64 firstPageMtime = 0;
    int pages = 0;
    QDateTime opened;
    // Ход главы — для полоски из трёх отрезков и подписи состояния
    int phrases = 0;       // найдено фраз
    int translated = 0;    // переведено фраз
    int textPages = 0;     // страниц с переведёнными фразами
    int insertedPages = 0; // страниц, где перевод вставлен
    bool found = false;    // поиск текста сделан

    double foundPart() const;      // 0, 0.5 (частично) или 1
    double translatedPart() const;
    double insertedPart() const;
    QString statusText() const;
};

class RecentStore {
public:
    static constexpr int kMax = 8;

    explicit RecentStore(const QString &file) : m_file(file) {}
    bool load();
    bool save() const;

    const QList<RecentEntry> &entries() const { return m_items; }
    int indexOfPath(const QString &folder) const;
    int indexOfId(const QString &id) const;

    // Открыли папку главы: запись встаёт наверх (новая или уже бывшая). Возвращает id.
    QString touch(const QString &folder, int pages, const QString &firstPage, const QDateTime &now, const QString &knownId = {});  // knownId — проект этой главы уже есть, хотя в списке её нет
    void update(int row, const RecentEntry &e);

    // Крестик — убрать из списка, папка остаётся; возврат ставит главу на прежнее место.
    void remove(int row);
    bool canUndo() const { return m_hasRemoved; }
    QString removedName() const { return m_removed.name; }
    int undoRemove();   // строка, куда вернулась глава, или -1
    void forgetUndo();

    // «сегодня, 14:32», «вчера, 09:10», «3 дек», для прошлых лет — «3 дек 2025»
    static QString openedText(const QDateTime &when, const QDateTime &now);

private:
    QString m_file;
    QList<RecentEntry> m_items;
    RecentEntry m_removed;
    int m_removedRow = -1;
    bool m_hasRemoved = false;
};
