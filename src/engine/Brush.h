#pragma once
#include "CvLike.h"
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QPolygonF>
#include <QRect>
#include <functional>

// Кисти шага «Результат»: правка чистой страницы мазками (clean.apply_brush старого Transbik).
// «Вернуть оригинал» — где провёл, снова исходная картинка (с мягким краем, чтобы не было шва);
// «Стереть» — закрасить остаток текста: умной заливкой (LaMa), без неё — по соседним точкам (cv2.inpaint, Telea).
// Мазки хранятся списком и накладываются на чистую страницу по порядку — поэтому переживают «Стереть заново».
namespace Brush {
using CvLike::Gray;
using CvLike::Rgb;

struct Stroke {
    QString t;                  // orig — вернуть оригинал, erase — стереть
    double r = 12;              // радиус кисти, точки страницы
    QList<QPointF> pts;         // мазок — точки по ходу мыши
    QList<QPolygonF> poly;      // точный контур многоугольниками (вместо мазка)
    Gray obj;                   // «По объекту»: маска, найденная нейросетью (вместо мазка), в рамке objAt
    QPoint objAt;
    int grow = 0;               // контур или маска шире на столько точек (захватить сглаженный край)
    QJsonObject toJson() const;
    static Stroke fromJson(const QJsonObject &o);
};

// Маска мазка на странице W × H (1 — под кистью); box — рамка маски с запасом 16 точек (пусто — мазок мимо)
Gray mask(int W, int H, const Stroke &s, QRect *box);
// Умная заливка: дорисовать bg под маской m в рамке box. false — не вышло (тогда затирается по соседним точкам)
using Fill = std::function<bool(Rgb &bg, const Gray &m, const QRect &box)>;
// Наложить мазок на bg (чистая страница с прошлыми мазками); orig — исходная страница
void apply(Rgb &bg, const Rgb &orig, const Stroke &s, const Fill &smart);
}
