#pragma once
#include "Parse.h"
#include <QImage>
#include <QJsonObject>
#include <QMap>

// «Старт» на одной странице: стереть английский и вставить перевод.
// Чистка — простые пузыри заливкой цветом фона (Clean); текст поверх рисунка и непростые пузыри ждут нейросети
// (Qwen, LaMa — следующие части) и пока не стираются. Вставка — разбор оригинала (Parse) и новая раскладка (Typeset).
namespace Insert {
using CvLike::Rgb;

// Шрифты комикса: реплики и звуки
struct Fonts { QString dialog, sfx; };
// Стандартные шрифты программы, как в старом Transbik: реплики — Comic Sans жирный (иначе Comic Sans, Arial жирный),
// звуки — Impact (иначе Arial Black, Arial жирный). Ищутся среди шрифтов Windows; на Linux (проверки) — DejaVu Sans жирный.
Fonts defaultFonts();

// Фраза страницы и что с ней делает «Старт»
struct Phrase {
    Parse::Item item;          // для разбора: рамка, тип, оригинал, перевод; cleaned и ebox заполняет чистка
    bool erase = false;        // стереть оригинал
    bool insert = false;       // вставить перевод (только там, где оригинал стёрт)
    bool trust = false;        // рамку ставил или правил человек
};

// Чистка страницы. items — все фразы страницы (у стёртых заливкой появляются cleaned = fast и ebox).
// fast — «Простые пузыри чистить сразу». waiting — номера фраз, которые ждут чистки нейросетью.
struct Cleaned { Rgb clean; QList<int> waiting; };
Cleaned clean(const Rgb &orig, QList<Phrase> &items, bool fast);

// Готовый перевод одной фразы
struct Placed {
    int n = 0;
    QImage image;              // RGBA без умножения на прозрачность
    QPoint pos;                // место картинки на странице
    QRect box;                 // где на странице стоят буквы (пусто — ничего не нарисовано)
    int size = 0;              // размер шрифта
    QStringList lines;         // как фраза разбита на строки
    bool fits = true;          // поместилась по правилам раскладки
    QString warn;              // предупреждение («проверь эту фразу», нет символов в шрифте)
    QString fill, stroke;      // цвет букв (у перехода цвета — середина) и обводки (пусто — нет)
    double strokeW = 0;
};
// Вставить перевод: фразы с insert, у которых оригинал стёрт, по порядку страницы. clean — после чистки.
QList<Placed> place(const Rgb &orig, const Rgb &clean, const QList<Phrase> &items, const Fonts &fonts);

}
