#pragma once
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

// Проверка ошибок в переводе: орфография, грамматика, запятые.
// С интернетом — LanguageTool (текст перевода уходит на его сервер). Без интернета — Hunspell и русский словарь
// LibreOffice: только ошибки в словах; интернет пробуется снова раз в 5 минут. Каждый текст проверяется один раз:
// результат запоминается по самому тексту, в том числе между запусками (data/spell_cache.json).
namespace Spell {

struct Error {
    int o = 0, l = 0;       // где в тексте (в знаках QString)
    QString kind;           // spell — красная волна; grammar — оранжевая (грамматика, запятые, стиль…)
    QString what;           // «орфография», «запятая», «грамматика»… — подпись в списке и в меню
    QString msg;            // объяснение сервиса
    QStringList fix;        // варианты исправления (до 6)
    bool operator==(const Error &) const = default;
};

// Текст без пометок оформления и карта «знак чистого текста → знак исходного» (последний элемент — длина исходного)
QString cleanMarks(const QString &text, QList<int> *pos = nullptr);
// Растянутое или заикающееся слово, как пишут в комиксах: «ОГО-О-О», «П-привет», «НЕЕЕТ» — не ошибка
bool stretched(const QString &word);
// Всё слово вокруг ошибки вместе с дефисами («ОГО-О-О», а не «ОГО»)
QString token(const QString &text, int o, int l);
// Всё заглавными (как пишут в комиксах)
bool isUpper(const QString &text);
// Ответ LanguageTool → ошибки (позиции в отправленном тексте). upperSource — исходный текст был заглавными
QList<Error> parseLanguageTool(const QByteArray &json, bool upperSource, bool *ok = nullptr);
// Несколько текстов одним запросом: склеиваются через пустую строку (до 15 000 знаков), заглавные — строчными
struct Batch { QString joined; QList<int> items, starts; };
QList<Batch> batches(const QStringList &cleans);
// Ошибки склеенного текста → по своим текстам (позиции в тексте); «с большой буквы» у заглавного текста — не ошибка
QList<QList<Error>> splitBack(const Batch &b, const QStringList &cleans, const QList<Error> &errors);

}

class Hunspell;

class SpellChecker : public QObject {
    Q_OBJECT
public:
    static SpellChecker *instance();
    explicit SpellChecker(QObject *parent = nullptr);
    ~SpellChecker() override;

    // cacheFile — где хранить проверенные тексты; dictDir — куда выложить словарь Hunspell
    void init(const QString &cacheFile, const QString &dictDir);
    void setUrl(const QString &url) { m_url = url; }             // для проверок: свой «LanguageTool»
    void setOnlineAllowed(bool on) { m_onlineAllowed = on; }    // для проверок: только словарь
    void setWords(const QStringList &words);                    // свой словарь: слова, которые не ошибка
    QStringList words() const;

    // Проверить тексты; что уже проверено — сразу, остальное в фоне, по готовности — changed()
    void check(const QStringList &texts);
    bool known(const QString &text) const;
    // Ошибки текста без своего словаря и растянутых слов (пусто, если ещё не проверен)
    QList<Spell::Error> errors(const QString &text) const;
    bool busy() const { return m_busy; }
    bool lastOnline() const { return m_lastOnline; }            // последняя проверка шла через LanguageTool
    // Слова без интернета — для проверок
    QList<Spell::Error> offline(const QString &clean);
    void flush();                                               // записать кэш сейчас

signals:
    void changed();
    void wordsChanged();

private:
    struct Entry { bool online = false; QList<Spell::Error> errors; };
    void run();
    void finishOnline(QNetworkReply *reply);
    void runOffline(const QStringList &texts);
    void store(const QStringList &texts, const QList<QList<Spell::Error>> &errs, bool online);
    bool loadDict();
    void load();
    void save();

    QString m_cacheFile, m_dictDir;
    QString m_url = QStringLiteral("https://api.languagetool.org/v2/check");
    bool m_onlineAllowed = true;
    QHash<QString, Entry> m_cache;
    QStringList m_order;                    // порядок добавления — храним не больше 5000 текстов
    QSet<QString> m_words;
    QStringList m_queue;                    // ждут проверки
    QSet<QString> m_queued;
    bool m_busy = false, m_lastOnline = false;
    qint64 m_offlineAt = 0;                 // когда интернет не ответил (мс)
    QNetworkAccessManager *m_net = nullptr;
    // текущий запрос к LanguageTool
    QStringList m_job;                      // исходные тексты
    QStringList m_jobClean;
    QList<QList<int>> m_jobPos;
    QList<Spell::Batch> m_batches;
    int m_batch = 0;
    QList<QList<Spell::Error>> m_jobErrs;
    std::unique_ptr<Hunspell> m_hun;
    bool m_dictTried = false;
    QTimer m_saveTimer;
};
