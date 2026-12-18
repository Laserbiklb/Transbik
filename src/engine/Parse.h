#pragma once
#include "Analyze.h"
#include <QPointF>
#include <QRect>
#include <QSet>

// Разбор фразы перед вёрсткой: где стояли буквы, их размер, наклон, цвета, обводка, переход цвета, свободное место
// пузыря и сколько места можно занять поверх рисунка. Перенос Project._typeset_item (до вёрстки)
// и Project._mark_bold_auto старого Transbik — те же шаги, числа и порядок.
namespace Parse {
using CvLike::Gray;
using CvLike::Rgb;

// Фраза страницы — то, что разбору нужно о ней знать
struct Item {
    int n = 0;
    QRect bbox;                    // рамка, найденная «Найти текст» (или поправленная)
    std::optional<QRect> ebox;     // рамка всего стёртого текста, если она больше bbox
    QString cleaned;               // чем стёрта: fast — заливкой, qwen — нейросетью; пусто — не стёрта
    QString cls, kind, orient;     // text_bubble / text_free; dialog / sfx / skip; h / stack / ccw / cw
    QString en, ru;
};
// Фраза участвует в вёрстке: не пропущена и переведена (Project._active)
bool active(const Item &it);

struct Result {
    int x0 = 0, y0 = 0;                          // где на странице кусок, в координатах которого всё ниже
    Analyze::Geom geom;
    bool guessed = false;                        // оригинал не стёрся — место и размер взяты по рамке
    Analyze::Style st;
    std::optional<Analyze::Gradient> grad;       // переход цвета (st.fill тогда — его середина)
    std::optional<Gray> free;                    // свободное место пузыря (в куске)
    bool shared = false;                         // в пузыре несколько фраз
    std::optional<Gray> freeAll;                 // общий пузырь: всё место до дележа (как у старого Transbik — free)
    std::optional<QList<QPointF>> centers;       // возможные центры текста в своей части общего пузыря
    QString warn;                                // что показать человеку («проверь эту фразу»)
};
// Разобрать фразу items[idx]. orig и clean — страница до и после чистки; taken — где уже стоит перевод
// других фраз; rng — генератор для деления цветов (один на страницу, по порядку фраз — как cv::theRNG)
Result phrase(const Rgb &orig, const Rgb &clean, const QList<Item> &items, int idx, const Gray &taken, CvLike::Rng &rng);
// Отметить занятое переводом место (с запасом g) — Project._taken_mark
void markTaken(Gray &taken, const QRect &r, int g = 6);
// Жирные реплики оригинала: штрихи заметно толще, чем обычно на странице (номера фраз)
QSet<int> boldAuto(const Rgb &orig, const Rgb &clean, const QList<Item> &items);
// Регистр перевода: заглавные ли буквы у оригинала (решает большинство)
bool upperCase(const Item &it, const QList<Item> &items);
// Поправки места и размера перед вёрсткой: у звука — ширина самих букв, у строчного оригинала при шрифте
// только из заглавных — буквы ниже
Analyze::Geom layoutGeom(const Item &it, const Result &r, bool upper, bool capsOnlyFont);

}
