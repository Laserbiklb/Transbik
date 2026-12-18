#pragma once
#include "CvLike.h"
#include <QList>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QRectF>
#include <QString>
#include <optional>

// Чистка текста: ровные пузыри и плашки — заливкой цветом фона, сразу, без нейросети (перенос clean.py старого
// Transbik: _plan, fast_fill, fast_missed, cell_mask — те же шаги и числа).
namespace Clean {

// Рамка фразы и что нужно о ней знать
struct Box {
    int x = 0, y = 0, w = 0, h = 0;
    bool bubble = false;          // cls == text_bubble
    QList<QRect> others;          // рамки остальных фраз страницы (их место и их половину пузыря не трогаем)
    bool trust = false;           // рамку ставил или правил человек — в ней точно только текст
};

// Что знает чистка о ровном фоне вокруг букв
struct Plan {
    float bg[3] = {0, 0, 0};      // цвет фона
    CvLike::Gray core;            // буквы (в куске)
    int x0 = 0, y0 = 0;           // где кусок на странице
    CvLike::Floats dist;          // отличие каждой точки куска от фона
    CvLike::Gray keepArt;         // рисунок и контур, которые не трогаем
    CvLike::Gray enclosed;        // всё окружённое фоном пузыря
};

// Текст лежит на ровном одноцветном фоне (пузырь, плашка) — и где буквы; иначе — нет
std::optional<Plan> plan(const CvLike::Rgb &page, const Box &b);
inline bool isSimple(const CvLike::Rgb &page, const Box &b) { return plan(page, b).has_value(); }
// Закрасить буквы цветом фона: page — оригинал, out — куда писать. ebox — рамка всего стёртого текста
// (бывает больше найденной). false — фраза не для заливки.
bool fastFill(const CvLike::Rgb &page, CvLike::Rgb &out, const Box &b, QRect *ebox = nullptr);
// После заливки в рамке остались буквы того же цвета (строка на контуре пузыря или за ним) — фразу стирает нейросеть
bool fastMissed(const CvLike::Rgb &orig, const CvLike::Rgb &out, const Box &b);

// «Своя территория» фразы в куске (x0, y0, w × h): точки ближе к её рамке, чем к рамке любой другой
// (в сдвоенном пузыре каждому тексту — своя половина)
CvLike::Gray cellMask(int w, int h, int x0, int y0, const QRect &own, const QList<QRect> &others);

// Свободное место для перевода (clean.py: bubble_window, free_map, split_shared)
// Кусок страницы (x0, y0, x1, y1 — QRect от x0, y0), в который пузырь попадает целиком; не замкнут — рамка с запасом pad
QRect bubbleWindow(const CvLike::Rgb &cleaned, const QRect &b, int pad);
// Свободное место пузыря в куске: связная область цвета фона вокруг блока текста (cx, cy, w, h — в куске).
// textMask — где стояли буквы (там место свободно по определению). Нет места — пусто.
std::optional<CvLike::Gray> freeMap(const CvLike::Rgb &crop, double cx, double cy, double w, double h, const CvLike::Gray *textMask);
// Общий пузырь на несколько фраз: своя часть (mine) и возможные центры текста (в куске)
struct Shared { CvLike::Gray mine; QList<QPointF> centers; };
std::optional<Shared> splitShared(const CvLike::Gray &free, int x0, int y0, const QRect &own, const QList<QRect> &others);
// Тело пузыря: то, что программа узнаёт как пузырь по форме. Свободное место — связная область цвета фона, и к пузырю
// может прилипнуть всё того же цвета: поле страницы, белое небо, хвостик, соседняя плашка. Тело — часть места, где
// стоит текст и куда вписывается круг не меньше половины самого большого круга у текста; всё заметно тоньше тела
// (полосы, перешейки, хвостик) отрезается, края тела остаются на месте. cx, cy, tw, th — блок текста оригинала в куске.
// Пусто — тело не найдено или выходит слишком маленьким (тогда место остаётся как было).
// offset и full — где этот кусок лежит в настоящем окне и его размер (лента «уходит за край» — за край окна, а не куска)
std::optional<CvLike::Gray> bubbleBody(const CvLike::Gray &free, double cx, double cy, double tw, double th, QPoint offset = {}, QSize full = {});
// Только точки цвета самого пузыря: место ищется с допуском 40 (как у старого Transbik), и к белому пузырю прилипает
// светлый фон похожего цвета (кремовое небо, бумага). Цвет пузыря — середина цвета чистой страницы в блоке текста,
// допуск — tol. crop — чистая страница в тех же координатах, что place.
CvLike::Gray sameColor(const CvLike::Rgb &crop, const CvLike::Gray &place, const QRectF &text, float tol);
// ---- Чистка нейросетью (LaMa, Qwen) ----
// Фраза, которую стирает нейросеть: рамка; grow — надпись поверх рисунка или звук (стёртое может выйти за рамку);
// trust — рамку ставил или правил человек (за неё почти не выходим)
struct HardBox { QRect r; bool grow = true; bool trust = false; };
// Что стирать LaMa на странице (Project._lama_page): буквы часто выходят за рамку — смотрим шире и берём пятна букв,
// заходящие в рамку (целиком, с обводкой и краем); огромные пятна (контур пузыря, рисунок) не берём; букв не видно
// или они занимают почти всю рамку — заливаем рамку
CvLike::Gray lamaHole(const CvLike::Rgb &orig, const QList<HardBox> &boxes);
// Взять из картинки нейросети только места текста, с мягким краем (clean.paste_regions): значки рядом с текстом
// (сердечки, нотки) и чужие надписи у рамки остаются как были; у надписи поверх рисунка стёртое может выйти за рамку.
// out — чистая страница (сюда вклеивается); others — рамки остальных фраз. Возвращает рамки стёртого по фразам.
QList<QRect> pasteRegions(const CvLike::Rgb &orig, const CvLike::Rgb &net, const QList<HardBox> &boxes, CvLike::Rgb &out,
                          const QList<QRect> &others);
// Вернуть телу мягкий край: точки place не дальше grow от body
CvLike::Gray growWithin(const CvLike::Gray &body, const CvLike::Gray &place, float grow);
// Самый большой прямоугольник свободного места с точкой (px, py) и без точек avoid: x0, y0, x1, y1 (clean._best_rect)
std::optional<QRect> bestRect(const CvLike::Gray &fr, int px, int py, const QList<QPoint> &avoid);

}
