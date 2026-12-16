#pragma once
#include <QHash>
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
    bool hasGlyph(char32_t ch) const;
    // Нарисуется ли знак этим шрифтом — как has_glyph у старого кода (пробел считается нарисованным)
    bool draws(char32_t ch) const;

private:
    FontFace() = default;
    struct Impl;
    std::unique_ptr<Impl> d;
    QString m_path;
    int m_size = 0;
    mutable QHash<QString, double> m_lengths; // одни и те же куски меряются тысячи раз
};

// Шрифты по пути и размеру (как lru_cache у старого кода)
std::shared_ptr<FontFace> fontAt(const QString &path, int size);
// Высота прописной буквы в долях размера шрифта (по «Н», «H», «П», «A» на размере 200) — как cap_ratio
double capRatio(const QString &path);
