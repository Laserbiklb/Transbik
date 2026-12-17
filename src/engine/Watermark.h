#pragma once
#include "Layer.h"
#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>
#include <vector>

// Водяной знак на готовых страницах: надпись или логотип в выбранном углу. Настройки общие для всех глав
// (настройки → «Водяной знак»). Ставится при записи готовых файлов; в PSD — отдельный верхний слой «Водяной знак».
namespace Watermark {

enum class Kind { Text, Image };
// Где: справа внизу (по умолчанию), слева внизу, внизу по центру, справа вверху, слева вверху, вверху по центру
enum class Corner { BottomRight, BottomLeft, BottomCenter, TopRight, TopLeft, TopCenter };

struct Settings {
    bool on = false;            // «Ставить водяной знак»
    Kind kind = Kind::Text;     // «Что»
    QString text;               // надпись, можно в несколько строк (берутся первые 8)
    QImage logo;                // логотип (лучше PNG с прозрачностью); пустой — логотипа нет
    Corner corner = Corner::BottomRight;
    int size = 18;              // 3…60: у логотипа — ширина в % страницы, у надписи — высота букв (10 ≈ 2,5% ширины)
    int opacity = 60;           // «Видимость», 5…100 %
    int margin = 2;             // «Отступ от края», 0…15 % меньшей стороны страницы
    int spacing = 20;           // «Между строками», −30…200 % высоты букв
    QString fontPath;           // шрифт надписи, выбранный в настройках знака; пусто — стандартный
    QString defaultFontPath;    // стандартный шрифт программы: им пишется, если свой не выбран или пропал
};

// Числа в допустимых пределах, надпись без пустых строк по краям и не длиннее 8 строк
Settings normalized(const Settings &settings);
// Будет ли знак на странице: включён и есть что ставить
bool active(const Settings &settings);
// Каким шрифтом пишется надпись: выбранным, а если его нет (удалили, не читается) — стандартным. Пусто — никаким.
QString usedFont(const Settings &settings);
// Выбранный шрифт пропал — в настройках пометка «шрифт не найден, стоит стандартный»
bool fontMissing(const Settings &settings);
// Отпечаток знака — для «страницу нужно перезаписать». Пусто — знака нет.
QByteArray fingerprint(const Settings &settings);

// Слой знака для страницы такого размера: «Водяной знак», role "watermark", видимость — непрозрачностью слоя.
// Пустая картинка у слоя — знака нет (выключен, нечего ставить, не читается шрифт).
Layer layer(QSize page, const Settings &settings);
// Стопка слоёв страницы со знаком сверху (если знак есть) — для готовой картинки и для PSD
std::vector<Layer> withWatermark(const std::vector<Layer> &layers, QSize page, const Settings &settings);
// Поставить знак на готовую картинку (страница без текста копируется в «Готово» с ним же)
QImage apply(const QImage &page, const Settings &settings);

// Для окна настроек: вся страница (или серый лист 1000 × 1400; у длинной ленты — верх) со знаком, не шире width
QImage preview(const QImage &page, const Settings &settings, int width = 360);
// Знак крупно: кусок страницы вокруг знака в настоящем размере (если не влезает в box — уменьшается)
QImage previewZoom(const QImage &page, const Settings &settings, QSize box = QSize(460, 200));
}
