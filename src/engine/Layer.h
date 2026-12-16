#pragma once
#include "Blend.h"
#include <QImage>
#include <QPoint>
#include <QString>
#include <vector>

// Слой страницы. Страница — стопка слоёв снизу вверх (как в Photoshop): «Оригинал», «Чистка», картинки,
// слои кистей, фразы, группы. Здесь — только то, что нужно, чтобы сложить слои в готовую картинку.
struct Layer {
    enum class Kind { Raster, Group };

    Kind kind = Kind::Raster;
    QString id;
    QString name;
    bool visible = true;
    float opacity = 1.0f;                       // 0…1
    Blend::Mode blend = Blend::Mode::Normal;
    bool clip = false;                          // обтравка по нижнему слою

    // Картинка слоя (RGBA 8 бит, без умножения на прозрачность) и её место на странице.
    // Вне картинки слой прозрачен.
    QImage image;
    QPoint pos;

    // Маска: белое показывает, чёрное прячет. Вне картинки маски действует maskOutside.
    QImage mask;                                // Grayscale8; пустая — маски нет
    QPoint maskPos;
    quint8 maskOutside = 255;
    bool maskEnabled = true;

    // Группа: слои внутри, снизу вверх. passThrough — слои группы накладываются прямо на то, что под группой
    // (так по умолчанию в Photoshop); иначе группа сначала складывается сама, как одна картинка.
    std::vector<Layer> children;
    bool passThrough = true;

    bool hasMask() const { return maskEnabled && !mask.isNull(); }
};
