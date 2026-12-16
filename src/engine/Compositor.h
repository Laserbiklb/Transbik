#pragma once
#include "Layer.h"
#include <QColor>
#include <QSize>

// Складывает слои страницы в готовую картинку. Это эталон: по нему пишутся готовые файлы
// и с ним сверяется показ на видеокарте. Считает в дробных числах (без потерь на каждом слое), по строкам в несколько потоков.
namespace Compositor {

// layers — снизу вверх. Результат — RGBA 8 бит без умножения на прозрачность, размером со страницу.
// background — чем залита страница под слоями (по умолчанию прозрачно).
// Число, от которого зависит узор «Растворения» у слоя. Одно и то же на любом компьютере и в любой версии программы.
quint32 seedOf(const Layer &layer);

QImage flatten(const std::vector<Layer> &layers, QSize page, QColor background = Qt::transparent, int threads = 0);

}
