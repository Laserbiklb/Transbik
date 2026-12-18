#pragma once
#include "CvLike.h"
#include <QRect>
#include <QRectF>
#include <QString>

// «По объекту»: нейросеть SAM 2.1 (tiny) по рамке находит точный контур надписи или предмета (перенос sam.py старого
// Transbik). Смотрит не всю страницу (у длинной страницы-ленты она сплющилась бы), а квадратный кусок вокруг рамки:
// сторона — полторы большей стороны рамки + 32. Маска берётся только внутри рамки (с запасом 3 точки), чтобы
// соседние предметы не задевались. Модель — onnx-community/sam2.1-hiera-tiny-ONNX (кодировщик и декодер).
namespace Sam {
using CvLike::Gray;
using CvLike::Rgb;

constexpr int kSide = 1024;            // сеть видит кусок 1024 × 1024
QString encoderRel();                  // «sam2/onnx/vision_encoder.onnx» — в папке моделей
QString decoderRel();

// Маска объекта в рамке box (точки страницы). Возвращает маску в рамке where (на странице); пусто — объекта
// не нашлось (меньше 16 точек), рамка меньше 4 × 4 или ошибка (error не пустой).
Gray segment(const QString &modelsDir, const Rgb &img, const QRectF &box, QRect *where, QString *error = nullptr);
void unload();
QString deviceName();                  // где считает: «видеокарта», «процессор» или пусто — ещё не загружена

// Кирпичики (открыты для автотестов): как cv2.resize(…, INTER_LINEAR) для картинки и для числа на точку
Rgb resizeLinearRgb(const Rgb &src, int w, int h);
std::vector<float> resizeLinearF(const std::vector<float> &src, int sw, int sh, int w, int h);
}
