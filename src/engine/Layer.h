#pragma once
#include "Adjust.h"
#include "Blend.h"
#include "EffectStyle.h"
#include "Transform.h"
#include <QImage>
#include <QPoint>
#include <QString>
#include <vector>

// Слой страницы. Страница — стопка слоёв снизу вверх (как в Photoshop): «Оригинал», «Чистка», картинки,
// слои кистей, фразы, группы. Здесь — только то, что нужно, чтобы сложить слои в готовую картинку.
struct Layer {
    enum class Kind { Raster, Group, Adjustment };

    Kind kind = Kind::Raster;
    QString id;
    QString name;
    // Что это за слой: original — оригинал страницы (картинка берётся из папки главы, в проекте не хранится),
    // clean — чистая страница, image — вставленная картинка, paint — слой кистей, phrase — перевод фразы, group — группа
    QString role;
    int phrase = 0;                             // слой «Фраза»: сквозной номер фразы главы (0 — не фраза)
    bool visible = true;
    float opacity = 1.0f;                       // 0…1
    Blend::Mode blend = Blend::Mode::Normal;
    bool clip = false;                          // обтравка по нижнему слою

    // Картинка слоя (RGBA 8 бит, без умножения на прозрачность) и её место на странице.
    // Вне картинки слой прозрачен.
    QImage image;
    QPoint pos;
    // Трансформация (масштаб, поворот, наклон, четыре угла, сетка). Тогда image — исходная картинка, pos — её место
    // до трансформации; готовую картинку из них делает LayerTransform. Маска с картинкой не трансформируется.
    Transform::Params transform;

    // Маска: белое показывает, чёрное прячет. Вне картинки маски действует maskOutside.
    QImage mask;                                // Grayscale8; пустая — маски нет
    QPoint maskPos;
    quint8 maskOutside = 255;
    bool maskEnabled = true;

    // Группа: слои внутри, снизу вверх. passThrough — слои группы накладываются прямо на то, что под группой
    // (так по умолчанию в Photoshop); иначе группа сначала складывается сама, как одна картинка.
    std::vector<Layer> children;
    bool passThrough = true;

    // Корректирующий слой (kind == Adjustment): меняет цвет всего, что ниже него в его группе; с обтравкой — одного слоя
    // под собой. Своей картинки у него нет; маска, непрозрачность и наложение действуют как у обычного слоя.
    Adjust::Params adjust;

    // Эффекты слоя (обводка, тень и остальное) и «Заливка». Считаются от формы слоя с учётом маски.
    Effects::Style effects;

    bool hasMask() const { return maskEnabled && !mask.isNull(); }
};
