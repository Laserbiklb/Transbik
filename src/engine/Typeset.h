#pragma once
#include "Font.h"
#include <QImage>
#include <QPointF>
#include <QStringList>
#include <memory>
#include <optional>
#include <vector>

// Вёрстка текста: как фраза ложится в рамку или в пузырь. Перенос алгоритмов старого Transbik (typeset.py)
// один в один — те же шаги, числа и порядок сравнений, чтобы строки и размер выходили такими же.
namespace Typeset {
// Что известно о месте оригинального текста (числа разбора)
struct Geom {
    double cx = 0, cy = 0;      // центр блока
    double w = 0, h = 0;        // размер блока
    double cap = 0;             // высота прописной буквы
    double spacing = 1.25;      // шаг строк в высотах букв
    bool hasSpacing = false;    // spacing задан (иначе в каждом месте своё значение по умолчанию)
    QString align = QStringLiteral("center");
    int nLines = 0;
    bool vertical = false;
    double maxW = 0, maxH = 0;  // сколько места вокруг (0 — неизвестно)
    double angle = 0;           // наклон оригинала, градусы против часовой стрелки
    bool flatMarks = false;     // в оригинале в рамку входила волнистая черта
};

// Свободное место: true — можно ставить текст
struct Mask {
    int w = 0, h = 0;
    std::vector<quint8> bits; // по байту на точку
    bool at(int x, int y) const { return bits[size_t(y) * w + x] != 0; }
    bool empty() const { return w == 0 || h == 0; }
};

struct Layout {
    std::shared_ptr<FontFace> font;
    QStringList lines;
    double pitch = 0, cap = 0, shrink = 0;
    int hyph = 0, orph = 0, nat = 0;
    std::optional<QPointF> center;
};

// ---- Текст перевода: пометки оформления и подготовка под шрифт ----
// Служебные метки (в текст на странице не попадают): начало и конец жирного, курсива, подчёркнутого, зачёркнутого;
// конец своего цвета (начало — 0xE100 + номер цвета), конец правки букв (начало — 0xE200 + номер правки)
constexpr char16_t kBoldOn = 0xE000, kBoldOff = 0xE001, kItalicOn = 0xE002, kItalicOff = 0xE003, kUnderOn = 0xE004, kUnderOff = 0xE005,
                   kStrikeOn = 0xE006, kStrikeOff = 0xE007, kColorOff = 0xE0FF, kLetterOff = 0xE0FE;
bool isMark(QChar ch);
// Текст без пометок пользователя — каким он будет на странице
QString plain(const QString &text);
struct LetterFix { double sizePercent = 100, angle = 0, shiftPx = 0; bool operator==(const LetterFix &) const = default; };
struct Marked { QString text; QStringList colors; QList<LetterFix> letters; };
// **жирный**, //курсив//, __подчёркнутый__, {s}зачёркнутый{/s}, {#ff3300}цвет{/}, {=120%,-8°,4px}буквы{/=} → служебные метки
Marked markStyles(const QString &text);
struct Prepared { QString text; QStringList missing; };
// Подогнать текст под шрифт: регистр, замена знаков, которых нет в шрифте; переносы по Enter сохраняются
Prepared prepareText(const QString &text, const QString &fontPath, bool upper);

// ---- Готовый слой фразы ----
struct Style {
    QString fill = QStringLiteral("#000000");
    QString stroke;             // пусто — обводки нет
    double strokeW = 0;
    bool strokeManual = false;  // толщина обводки задана вручную, в точках
};
struct Rendered {
    QImage layer;               // RGBA без умножения на прозрачность
    int left = 0, top = 0;      // место слоя на странице
    int size = 0;               // размер шрифта
    double shrink = 0;
    QStringList lines;
    int strokeW = 0;
    bool approx = false;        // было то, что рисуется не точка в точку со старой программой (волнистая черта линией)
    bool unsupported = false;   // в тексте есть оформление, которое рисуется на следующих шагах (курсив, цвет слов, правка букв)
};
// Нарисовать перевод — как render() старого Transbik без ручных правок и эффектов.
// text — после prepareText и markStyles; origin — левый верхний угол куска страницы, в чьих координатах geom и free.
Rendered render(const QString &text, const QString &fontPath, const Geom &geom, const Style &style, QPoint origin,
                const Mask *free = nullptr, bool bubble = false, bool shared = false, const QList<QPointF> &centers = {}, bool boldAll = false);
// Поворот картинки RGBA на угол (градусы против часовой) с расширением холста — как Image.rotate(BICUBIC, expand=True) в Pillow
QImage rotateLikePillow(const QImage &rgba, double angle);

// Кирпичики (открыты для автотестов)
QList<int> hyphenPoints(const QString &word);
struct Piece { QString text; bool space = false; bool soft = false; };
QList<Piece> makePieces(const QString &text, bool hyphenate, const QSet<QString> *only = nullptr);
QList<Piece> pieces(const QString &text);
std::optional<QStringList> wrap(const QString &text, const FontFace &font, double maxw);
double lineWidth(const QString &line, const FontFace &font, double cap);
// Расстояние до края свободного места — как cv2.distanceTransform(DIST_L2, 5) по маске с рамкой в одну точку
std::vector<float> distance(const Mask &free);

// Текст в рамке оригинала (поверх рисунка) — как layout()
Layout layoutBox(const QString &text, const QString &fontPath, const Geom &geom, double scale = 1.0, double stroke = 0.0, bool manual = false);
// Строки расставлены вручную — как layout_fixed(); center — место из обычной раскладки (если есть)
Layout layoutFixed(const QStringList &lines, const QString &fontPath, const Geom &geom, std::optional<QPointF> center, const Mask *free,
                   double stroke = 0.0, bool manual = false);
// Текст по свободному месту (пузырь) — как layout_shape(); пусто — не поместился
std::optional<Layout> layoutShape(const QString &text, const QString &fontPath, const Geom &geom, const Mask &free, bool bubble,
                                  bool shared = false, double stroke = 0.0, bool manual = false, const QList<QPointF> &centers = {});
}
