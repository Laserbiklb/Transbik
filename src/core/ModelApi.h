#pragma once
#include "Project.h"
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;

// Перевод моделью по адресу: LM Studio, Ollama, OpenRouter и любой сервис с OpenAI-совместимым доступом.
// Модели уходит только распознанный текст, без картинок; ответ — список «номер. перевод».
namespace ModelApi {

inline constexpr const char *kDefaultUrl = "http://127.0.0.1:1234/v1";   // LM Studio: Developer → Start server

QString systemPrompt();                      // инструкция модели по умолчанию — дословно из старого Transbik
QString base(const QString &url);            // адрес к нужному виду: http://, хвост /v1, без /chat/completions
QString serviceName(const QString &url);     // «LM Studio», «Ollama», «OpenRouter» или имя сервера
QString stripThink(const QString &text);     // рассуждения «думающих» моделей (<think>…</think>) вырезаются
// Строки «номер. перевод» из ответа — только для номеров, которые спрашивали
QHash<int, QString> numbered(const QString &text, const QSet<int> &want);
QString clean(const QString &t);             // [ЗВУК], звёздочки, кавычки вокруг; «-», пусто — как в оригинале

// Пачки около 30 фраз; фразы одной страницы всегда в одной пачке
struct Page { int number = 0; QList<Project::Phrase> phrases; };
QList<QList<Page>> batches(const QList<Page> &pages, int size = 30);
QString userText(const QList<Page> &batch);  // «=== Страница N ===» и строки «12. [ЗВУК] BOOM»
int maxTokens(int lines);                    // 2500 + 120 на фразу, не больше 12 000
// Модель ходит по кругу: последние 200 знаков ответа (с рассуждениями) встречаются в нём уже 3 раза
// («думающая» модель повторяет одни и те же абзацы, пока не кончится предел ответа)
bool looping(const QString &text);

struct Config { QString url, model, key, system; };

// Перед Qwen: выгрузить из LM Studio (0.4 и новее: GET /api/v1/models, POST /api/v1/models/unload) загруженные модели,
// чтобы память видеокарты досталась Qwen. Ждёт ответа (звать в фоне). Возвращает, какие выгружены; пусто — нечего
// выгружать, по адресу не LM Studio (или старый) или не вышло
QStringList unloadLmStudio(const Config &cfg);

}

// Запросы к модели (по одному). Ответы — сигналами; stop() обрывает текущий запрос.
class ModelClient : public QObject {
    Q_OBJECT
public:
    explicit ModelClient(QObject *parent = nullptr);
    // Связь: модели по адресу; у LM Studio — ещё и какие загружены
    void check(const ModelApi::Config &cfg);
    // Перевод: ответ модели без рассуждений
    void ask(const ModelApi::Config &cfg, const QString &user, int lines);
    void stop();
    bool busy() const { return !m_reply.isNull(); }
    void setTimeoutMs(int ms) { m_timeoutMs = ms; }   // для проверок

signals:
    // ok; модели по адресу; загруженные (LM Studio); это LM Studio (ответил на свой запрос); ошибка понятными словами
    void checked(bool ok, const QStringList &models, const QStringList &loaded, bool lmStudio, const QString &error);
    void answered(bool ok, const QString &text, const QString &error);

private:
    QNetworkReply *send(const ModelApi::Config &cfg, const QString &path, const QByteArray *body, int timeoutMs);
    QString errorText(QNetworkReply *r, const ModelApi::Config &cfg, const QByteArray &data) const;
    QNetworkAccessManager *m_net = nullptr;
    QPointer<QNetworkReply> m_reply;
    int m_timeoutMs = 3600 * 1000;   // локальная модель на процессоре отвечает долго, первый запрос ещё и загружает её
};

// Ключ сервиса в настройках: на Windows шифруется для этой учётной записи (DPAPI) — из файла его не прочитать
namespace Secret {
QString protect(const QString &plain);
QString unprotect(const QString &stored);
}
