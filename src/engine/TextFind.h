#pragma once
#include <QImage>
#include <QString>
#include <QStringList>
#include <memory>
#include <optional>
#include <vector>

namespace Ml {
class Model;
}

// Шаг 1 «Найти текст»: блоки текста на странице (детектор comic-text-and-bubble-detector), порядок чтения,
// распознавание (PP-OCRv6) по строкам с выбором направления, «простой» ли пузырь, звук или реплика.
// Картинки — QImage RGB888 (страница как есть, без прозрачности).
namespace TextFind {

struct Box {
    double x = 0, y = 0, w = 0, h = 0;
    QString cls;      // "text_bubble" — текст в пузыре, "text_free" — текст поверх рисунка
    double score = 0;
};

struct Read {
    QString text;
    QStringList lines;
    QString orient = QStringLiteral("h"); // h — обычный, stack — буквы столбиком, ccw / cw — текст лежит на боку
    double score = 0;
};

struct Phrase {
    int x = 0, y = 0, w = 0, h = 0;
    QString cls;
    double score = 0;     // уверенность детектора
    Read read;
    bool simple = false;  // ровный одноцветный фон — чистится без нейросети
    bool sfx = false;     // звук (иначе реплика)
};

class Finder {
public:
    // modelsDir — папка моделей программы (detector.onnx, ppocrv6/inference.onnx и inference.yml)
    // readOnly — без модели поиска блоков: только чтение текста в рамке (перечитать поправленную или новую рамку)
    explicit Finder(const QString &modelsDir, bool readOnly = false);
    ~Finder();
    bool ok() const;
    QString error() const;
    // Блоки текста (порог 0,3; у текста поверх рисунка — 0,3 × 0,65); длинные страницы режутся на куски
    std::vector<Box> detect(const QImage &page, double thr = 0.3);
    Read recognize(const QImage &crop);
    // Текст в рамке, которую поставил человек (как в старом Transbik: рамка без запаса по краям).
    // Пусто, если в рамке нет ни одной буквы или цифры.
    Read readBox(const QImage &page, int x, int y, int w, int h);
    // Вся страница: блоки в порядке чтения, распознанные; блоки без букв и цифр выброшены.
    // noSfx — звуки не добавлять («Звуки: не трогать»)
    std::vector<Phrase> findPage(const QImage &page, bool noSfx = false);
    Ml::Model *detector();
    Ml::Model *recognizer();
    const QStringList &chars() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Ряды по высоте (центр блока в ряду, ряд не выше 60% ширины страницы), ряды сверху вниз, в ряду слева направо
std::vector<Box> readingOrder(std::vector<Box> boxes, int pageW, int pageH);
// Повторы: из пересекающихся (общее > 45% или меньший накрыт на 80%) остаётся самый уверенный
std::vector<Box> suppress(std::vector<Box> boxes);
// Текст лежит на ровном одноцветном фоне (пузырь, плашка) и буквы отделимы от рисунка
bool isSimple(const QImage &page, const Box &box);
// Справочник букв распознавания из inference.yml (PostProcess → character_dict), с «blank» в начале и пробелом в конце
QStringList readCharDict(const QString &ymlPath, QString *error = nullptr);

// Помощники (открыты для автотестов)
namespace detail {
// Уменьшение / увеличение «по-двулинейному», как cv2.resize INTER_LINEAR (центры точек, края повторяются)
QImage resizeLinear(const QImage &rgb, int w, int h);
// Серое по формуле cv2 (RGB → Y в целых числах) и порог Оцу
std::vector<uint8_t> gray(const QImage &rgb);
int otsu(const std::vector<uint8_t> &g);
// Маска букв по самой картинке (до чистки) и строки текста (y0, y1, x0, x1)
std::vector<uint8_t> roughTextMask(const QImage &crop);
struct Line { int y0, y1, x0, x1; };
std::vector<Line> splitLines(const std::vector<uint8_t> &mask, int w, int h);
}

}
