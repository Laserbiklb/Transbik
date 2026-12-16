#pragma once
#include "Export.h"
#include "Layer.h"
#include <QByteArray>
#include <QSize>
#include <QString>
#include <vector>

// Запись PSD — файла Photoshop со слоями. Слои идут как в панели: имена, режимы наложения, непрозрачность,
// обтравка, маски, группы (сквозные и обычные), скрытые слои, корректирующие слои (настоящими корректирующими
// слоями Photoshop: уровни, кривые, тон / насыщенность, цветовой баланс, чёрно-белое, инверсия, яркость / контраст). Внутри лежит и готовая картинка целиком
// («максимальная совместимость»): её показывают просмотрщики и сам Photoshop до открытия слоёв.
namespace Psd {
constexpr int kMaxSide = 30000; // больше PSD не вмещает (у Photoshop для такого отдельный формат PSB)

// layers — снизу вверх; composite — готовая страница (та же, что уходит в PNG)
QByteArray write(const std::vector<Layer> &layers, QSize page, const QImage &composite, const Export::Meta &meta = {},
                 QString *error = nullptr);
}
