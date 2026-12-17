#pragma once
#include "Project.h"
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

// Шаг «Перевод» без окна: части главы для ChatGPT, текст с инструкцией, разбор ответа и итог вставки.
// Перевод фразы (Phrase::ru): пусто — перевода нет; «-» — оставить как в оригинале.
namespace Translation {

// Инструкция для ChatGPT по умолчанию — дословно из старого Transbik
QString defaultPrompt();

// Нужен ли фразе перевод: «не трогать» — нет; звук — только если звуки главы переводятся
bool needs(const Project::Phrase &p, bool sfxTranslate);
inline bool translated(const Project::Phrase &p) { return !p.ru.isEmpty(); }

// «1 фраза», «3 фразы», «5 фраз»
QString plural(int n, const QString &one, const QString &few, const QString &many);
// Номера коротко, без пропусков: «37–52, 480»
QString ranges(QList<int> nums);

// Страница главы для текста: номер (с 1), имя картинки «С номерами» и фразы в порядке чтения
struct Page {
    int number = 0;
    QString image;                     // «05.jpg»
    QList<Project::Phrase> phrases;
};

// Части по perPart страниц: в части только страницы, где есть фразы для перевода (индексы в pages)
QList<QList<int>> parts(const QList<Page> &pages, int perPart, bool sfxTranslate);

struct Copy {
    QString text;
    int count = 0;                     // сколько фраз в тексте
    QList<int> numbers;                // их номера
    QList<int> pages;                  // номера страниц (с 1)
};
// Текст для ChatGPT: инструкция, «В этом сообщении N фраз с номерами…», затем по страницам
// «=== Страница 5 (картинка 05.jpg) ===» и строки «12. [ЗВУК] BOOM».
// onlyMissing — только фразы без перевода; prompt пусто — инструкция по умолчанию.
Copy copyText(const QList<Page> &pages, const QList<int> &part, bool onlyMissing, bool sfxTranslate, const QString &prompt = {});

// Ответ ChatGPT → {номер: строка}. Понимает «12. », «12) », «12: », номер в звёздочках; строки с маркером
// «*», «•», «-» без номера (ChatGPT теряет номера при копировании) идут по порядку за последним номером;
// строка без маркера приклеивается к предыдущему переводу; «===» и «```» пропускаются;
// два пустых пункта подряд — один. expected — номера фраз главы, которые ждут перевода.
QMap<int, QString> parseAnswer(const QString &text, QList<int> expected);
// Строка ответа → перевод: без «[ЗВУК]», звёздочек и одиночных кавычек вокруг;
// «-», пусто, «ПРОПУСК», текст в скобках — «-» (как в оригинале)
QString clean(const QString &line);

// Итог вставки
struct Pasted {
    int got = 0;                       // строк с номером в ответе
    int matched = 0;                   // фраз получили перевод
    QList<int> missing;                // фразы главы, которым перевод нужен, но его нет
    QList<int> replaced;               // у них был готовый перевод, и он заменён другим
    int odd = 0, compared = 0;         // у скольких реплик длина не похожа на оригинал (из сравнённых)
    bool suspicious = false;           // «ПОХОЖЕ, ПЕРЕВОД НЕ СОВПАДАЕТ С НОМЕРАМИ»
    QList<int> unknown;                // номера, которых в главе нет
    QList<int> foreign;                // получили строки, хотя их не было в скопированном тексте
    QMap<int, QString> before;         // прежний перевод изменённых фраз — для «Отменить вставку»
};
// Разложить ответ по фразам (меняет ru в phrases). copied — номера последнего скопированного текста
// (пусто — неизвестно, foreign не считается).
Pasted paste(QList<Project::Phrase> &phrases, const QString &answer, bool sfxTranslate, const QSet<int> &copied = {});

// «Найти и заменить»: совпадения по порядку фраз (в переводе — кроме пустого и «-»; в оригинале — только искать).
// Целое слово — не внутри слова (буквы и цифры любых языков).
struct Match { int n = 0; int o = 0, l = 0; bool operator==(const Match &) const = default; };
QList<Match> find(const QList<Project::Phrase> &phrases, const QString &query, bool original, bool matchCase, bool wholeWord);
// Заменить найденное в переводе (позиции — в текущем переводе фраз): сколько заменено
int replace(QList<Project::Phrase> &phrases, const QList<Match> &matches, const QString &with);

} // namespace Translation
