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
// Правка отдельных букв: размер в процентах (растёт от базовой линии), поворот каждой буквы вокруг своей середины (angle),
// смещение базовой линии в точках (плюс — вверх, как в Photoshop) и поворот всего куска целиком (turn); углы — против часовой стрелки
struct LetterFix { double sizePercent = 100, angle = 0, shiftPx = 0, turn = 0; bool operator==(const LetterFix &) const = default; };
struct Marked { QString text; QStringList colors; QList<LetterFix> letters; };
// **жирный**, //курсив//, __подчёркнутый__, {s}зачёркнутый{/s}, {#ff3300}цвет{/}, {=120%,-8°,4px}буквы{/=} → служебные метки;
// четвёртое число в правке букв — поворот всего куска: {=120%,-8°,4px,15°}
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
    QStringList wordColors;     // свои цвета слов (из markStyles)
    QList<LetterFix> letterAdj; // правки отдельных букв (из markStyles)
    Smoothing smoothing = Smoothing::Sharp; // сглаживание букв (новый рисовальщик)
    // Переход цвета в буквах, как в оригинале (находит разбор страницы): цвета равномерно от первого к последнему —
    // сверху вниз внутри каждой строки (по высоте прописной буквы; значки над буквами — цвета верха своей строки)
    // или слева направо по всему блоку. Пусто (меньше двух цветов) — буквы цвета fill. Слова со своим цветом
    // (wordColors) остаются своего цвета, обводка — своего.
    QStringList lineGradient;
    bool lineGradientAcross = false; // слева направо по блоку (иначе сверху вниз в каждой строке)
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
// ---- Новая раскладка в пузыре (своя, не из старого Transbik) ----
// Правила, от важного к менее важному: текст внутри пузыря с воздухом до края не меньше ширины буквы; буквы как можно
// крупнее; блок по центру тела пузыря (хвостик не в счёт); строки повторяют форму пузыря; слова не рвутся без нужды;
// нет одиноких коротких слов на строке и предлогов в конце строки; знаки препинания остаются в конце строки;
// одна и та же фраза всегда ложится одинаково.
struct BubbleOptions {
    double spacing = 1.25;      // шаг строк в высотах прописной буквы
    double stroke = 0;          // толщина обводки букв, точки (занимает место)
    double minAir = 1.0;        // воздух до края пузыря, в ширинах буквы (от 1 до 1,5)
    int maxSize = 400;
    // где стоял текст оригинала: в сдвоенном пузыре фраза ляжет в ту половинку, где эта точка (или ближайшую)
    std::optional<QPointF> anchor;
    bool boldAll = false;       // вся фраза жирная
    double angle = 0;           // наклон текста, градусы против часовой стрелки: строки идут вдоль наклона
    bool waveAlways = false;    // рисовать «~» линией-волной, даже если знак есть в шрифте (для проверок)
    QList<LetterFix> letterAdj; // правки отдельных букв (из markStyles): увеличенные буквы шире и выше — раскладка это учитывает
    // Буквы столбиком: каждая буква — своя строка, по центру столбика, пробелов нет, между словами — промежуток
    // в половину высоты буквы. Так в оригинале бывают звуки и надписи на вывесках.
    bool vertical = false;
    // Размер шрифта, для которого задана толщина обводки (размер букв оригинала). Буквы вышли мельче — обводка
    // тоньше в той же доле, как в старом Transbik (иначе у мелких букв обводка закрывает буквы). 0 — обводка
    // не меняется (её задал человек вручную).
    double strokeForSize = 0;
};
struct BubbleLayout {
    Layout layout;              // шрифт, строки, шаг, высота букв, центр
    double air = 0;             // получившийся наименьший воздух до края, в точках
    double letter = 0;          // ширина буквы этого размера, в точках
    double penalty = 0;         // сумма штрафов разбиения (0 — идеально)
    bool fits = true;           // false — фраза не помещается в пузырь по правилам (воздух уменьшен или текст выходит за край)
    // строки по кускам одного оформления (жирный и т. д.); у строки без оформления — один кусок
    struct Run { QString text; quint8 style = 0; qint16 color = -1; /* номер своего цвета слов (Style::wordColors), −1 — обычный */
                 qint16 fix = -1; /* номер правки букв (letterAdj), −1 — нет */ };
    QList<LetterFix> letterAdj; // правки букв, на которые ссылаются куски
    QList<double> tops;         // верх каждой строки от верха блока (шаг строк может быть разным); пусто — шаг layout.pitch
    QList<QList<Run>> runs;
    QString boldPath;           // жирный файл той же семьи шрифта; пусто — жирный рисуется утолщением букв
    double angle = 0;           // наклон текста (как в BubbleOptions)
    int align = 0;              // строки в блоке: 0 — по центру, −1 — по левому краю, 1 — по правому
    double strokeW = -1;        // толщина обводки, под которую разложены строки (утончённая под мелкие буквы); −1 — из Style
};
// Оформление куска текста (биты)
constexpr quint8 kStyleBold = 1, kStyleItalic = 2, kStyleUnder = 4, kStyleStrike = 8;
// кусок из знаков «~», которых нет в шрифте: рисуется линией-волной
constexpr quint8 kStyleWave = 16;
// Текст с пометками → чистый текст и оформление каждого знака; и обратно
struct StyledText { QString text; QList<quint8> style; QList<qint16> color; /* номер своего цвета у каждого знака, −1 — нет */
                    QList<qint16> fix; /* номер правки букв у каждого знака, −1 — нет */ };
StyledText decodeStyled(const QString &marked, bool boldAll = false);
QString encodeStyled(const QString &text, const QList<quint8> &style, const QList<qint16> &color = {}, const QList<qint16> &fix = {});
// Надпись поверх рисунка (без пузыря): «край» — рамка, которую занимал текст оригинала, перевод не закрывает рисунок
// больше оригинала. center — середина рамки на странице, size — её ширина и высота (вдоль и поперёк строк),
// angle — наклон текста, align — выравнивание строк, как в оригинале. Буквы — как можно крупнее внутри рамки.
std::optional<BubbleLayout> layoutFrame(const QString &text, const QString &fontPath, QPointF center, QSizeF size, int align = 0,
                                        const BubbleOptions &options = {});
// Нарисовать фразу по новой раскладке: жирные куски — жирным файлом шрифта (если он есть), иначе утолщением
Rendered renderBubble(const BubbleLayout &layout, const QString &fontPath, const Style &style, QPoint origin = QPoint(0, 0));
std::optional<BubbleLayout> layoutBubble(const QString &text, const QString &fontPath, const Mask &bubble, const BubbleOptions &options = {});
// Сдвоенный (строенный) пузырь: «половинки», соединённые узкой перемычкой. Один обычный пузырь — одна часть.
// Части идут в порядке чтения (сверху вниз, слева направо); каждая — маска размером со входную.
std::vector<Mask> splitLobes(const Mask &bubble);
// Фраза в пузыре из нескольких половинок: текст делится между ними по порядку чтения (сначала по концу предложения,
// потом по запятой, иначе по вместимости), размер букв во всех половинках одинаковый. В обычном пузыре — одна часть.
struct BubblePart { QString text; BubbleLayout layout; };
QList<BubblePart> layoutBubbleParts(const QString &text, const QString &fontPath, const Mask &bubble, const BubbleOptions &options = {});
// Точное расстояние от каждой свободной точки до края свободного места (за границей маски — занято)
std::vector<float> edgeDistance(const Mask &free);
namespace detail {
// Тот же расчёт всегда общим способом (для автотеста быстрого пути)
std::vector<float> edgeDistanceExact(const Mask &free);
}

// Нарисовать перевод — как render() старого Transbik без ручных правок и эффектов.
// text — после prepareText и markStyles; origin — левый верхний угол куска страницы, в чьих координатах geom и free.
Rendered render(const QString &text, const QString &fontPath, const Geom &geom, const Style &style, QPoint origin,
                const Mask *free = nullptr, bool bubble = false, bool shared = false, const QList<QPointF> &centers = {}, bool boldAll = false,
                const Layout *preset = nullptr /* готовая раскладка (новая) вместо расчёта по-старому */);
// Поворот картинки RGBA на угол (градусы против часовой) с расширением холста — как Image.rotate(BICUBIC, expand=True) в Pillow
QImage rotateLikePillow(const QImage &rgba, double angle);
// Кирпичики рисования, повторяющие Pillow (открыты для автотестов):
// картинка RGBA через матрицу (x_исх = a·x + b·y + c, y_исх = d·x + e·y + f) с бикубическим сглаживанием
QImage affineLikePillow(const QImage &rgba, QSize outSize, const double m[6]);
// положить src поверх dst (как Image.alpha_composite), src целиком внутри dst по месту at
void alphaCompositeLikePillow(QImage &dst, const QImage &src, QPoint at);

// Кирпичики (открыты для автотестов)
QList<int> hyphenPoints(const QString &word);
struct Piece { QString text; bool space = false; bool soft = false; };
// dictionary — места переноса по словарным правилам (hyphenPointsDict), иначе по слогам, как в старом Transbik
QList<Piece> makePieces(const QString &text, bool hyphenate, const QSet<QString> *only = nullptr, bool dictionary = false);
// Места переноса русского слова по словарным правилам (набор hyph-ru, как в издательских программах): учитывает приставки
// и корни. На строке остаётся не меньше двух букв, переносится не меньше трёх. Для нерусских слов — пусто (не рвём).
QList<int> hyphenPointsDict(const QString &word);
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
