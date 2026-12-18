#pragma once
#include <QColor>
#include <QHash>
#include <QImage>
#include <QRect>
#include <QString>
#include <memory>

// Шрифт для вёрстки: ширина строки и рамка букв. Меряет через FreeType тем же способом, что старый Transbik
// (Pillow, раскладка «basic»): так переносы строк и размер букв выходят как в старой программе.
class FontFace {
public:
    // size — размер в точках экрана (целое), как ImageFont.truetype(path, size)
    static std::shared_ptr<FontFace> load(const QString &path, int size, QString *error = nullptr);
    ~FontFace();
    int size() const { return m_size; }
    QString path() const { return m_path; }
    // Ширина строки в точках (дробная) — как font.getlength(text)
    double length(const QString &text) const;
    // Рамка текста от базовой линии — как font.getbbox(text, anchor="ls"): слева, сверху, справа, снизу
    QRect bbox(const QString &text) const;
    // Маска букв (серая картинка: насколько закрашена каждая точка) и её место относительно точки привязки —
    // как font.getmask2 в Pillow. stroke — толщина обводки (буквы «раздуваются» наружу), anchor — привязка
    // ("ls" — слева на базовой линии, "ms" — по центру, "rs" — справа), startX/startY — дробная часть места.
    struct TextMask { QImage image; int offsetX = 0, offsetY = 0; };
    TextMask mask(const QString &text, double stroke = 0, const QString &anchor = QStringLiteral("ls"), double startX = 0, double startY = 0) const;
    // То же без запоминания букв — каждая буква загружается и строится заново (для автотеста запоминания)
    TextMask maskExact(const QString &text, double stroke = 0, const QString &anchor = QStringLiteral("ls"), double startX = 0, double startY = 0) const;
    // Маска строки, нарисованной сразу под углом (градусы, против часовой стрелки): каждая буква строится из своего
    // контура уже повёрнутой, поэтому края чёткие (поворот готовой картинки их размывает). Привязка — начало базовой линии.
    // shear — наклон букв вправо (доля высоты), для курсива, когда наклонного файла шрифта нет
    // grow — сдвиг края букв наружу (внутрь — меньше нуля), точки; soft — лёгкое размытие края, точки: из них складываются
    // виды сглаживания букв. С ними буквы всегда строятся из контуров, без подгонки под точки экрана.
    TextMask maskRotated(const QString &text, double angle, double stroke = 0, double startX = 0, double startY = 0, double shear = 0,
                         double grow = 0, double soft = 0, bool outline = false) const;
    bool hasGlyph(char32_t ch) const;
    // Нарисуется ли знак этим шрифтом — как has_glyph у старого кода (пробел считается нарисованным)
    bool draws(char32_t ch) const;

    struct Impl; // внутренности FreeType (открыто только для помощников в Font.cpp)

private:
    FontFace() = default;
    std::unique_ptr<Impl> d;
    QString m_path;
    int m_size = 0;
    mutable QHash<QString, double> m_lengths; // одни и те же куски меряются тысячи раз
    mutable QHash<QString, QRect> m_boxes;    // и рамки тоже
};

// Нарисовать текст на картинке RGBA (без умножения на прозрачность) — как ImageDraw.text в Pillow:
// stroke > 0 — буквы вместе с обводкой одним цветом (проход обводки)
// angle ≠ 0 — строка идёт под углом (градусы, против часовой стрелки) от точки at — начала базовой линии; anchor тогда не используется
// Сглаживание букв — названия как в Photoshop. Числа подобраны по образцам из Photoshop 2020 (Comic Sans, 20–48 точек):
//   Резкий  — буквы подогнаны под точки экрана (как рисует сам шрифт): самые чёткие горизонтали;
//   Чёткий  — без подгонки, край чуть уже и слегка смягчён;
//   Жирный  — без подгонки, край чуть шире: буквы плотнее;
//   Плавный — без подгонки, край чуть уже и едва смягчён: самые гладкие кривые.
enum class Smoothing { Sharp, Crisp, Strong, Smooth };
void drawText(QImage &rgba, QPointF at, const QString &text, const FontFace &font, QColor ink, const QString &anchor, int stroke = 0, double angle = 0, double shear = 0,
              Smoothing smoothing = Smoothing::Sharp);

// Шрифты по пути и размеру (как lru_cache у старого кода)
std::shared_ptr<FontFace> fontAt(const QString &path, int size);
// Что за шрифт в файле: семья («Comic Sans MS»), жирный ли, наклонный ли (по данным самого шрифта)
struct FaceInfo { QString family; bool bold = false, italic = false; int weight = 400; bool ok = false; };
FaceInfo faceInfo(const QString &path);
// Файл той же семьи с нужным начертанием из той же папки (comic.ttf → comicbd.ttf). Пусто — такого файла нет
// (или сам шрифт уже такой). Папка просматривается один раз и запоминается.
QString styleSibling(const QString &path, bool bold, bool italic);

// Высота прописной буквы в долях размера шрифта (по «Н», «H», «П», «A» на размере 200) — как cap_ratio
double capRatio(const QString &path);
// В шрифте нет строчных букв: «а» такой же высоты, как «А» (обычное дело у комиксных шрифтов) — как caps_only
bool capsOnly(const QString &path);
