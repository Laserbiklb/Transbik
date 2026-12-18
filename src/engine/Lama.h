#pragma once
#include "CvLike.h"
#include <QString>

// Умная заливка LaMa: нейросеть дорисовывает рисунок на месте стёртого. Быстрее Qwen и без ComfyUI — для текста
// поверх рисунка и для кисти «Стереть». Перенос lama.py старого Transbik: та же модель (Carve/LaMa-ONNX,
// lama_fp32.onnx, вход 512 × 512), те же куски, контекст вокруг дыры, подгонка оттенка к краям.
// Считает там же, где остальные нейросети (Ml: CUDA, видеокарта или процессор).
namespace Lama {
using CvLike::Gray;
using CvLike::Rgb;

constexpr int kNet = 512;          // сеть принимает картинку только такого размера
QString modelRel();                // «lama/lama_fp32.onnx» — путь в папке моделей

// Дорисовать img там, где hole не 0. Возвращает новую картинку того же размера; пустая — ошибка (error).
// Модель загружается при первом вызове и остаётся в памяти (unload — выгрузить).
Rgb fill(const QString &modelPath, const Rgb &img, const Gray &hole, QString *error = nullptr);
void unload();
QString deviceName();              // где считает: «видеокарта», «процессор» или пусто — ещё не загружена

// Кирпичики (открыты для автотестов): как в OpenCV
Rgb resizeRgb(const Rgb &src, int w, int h, bool area);           // INTER_AREA (area) или INTER_CUBIC
Gray resizeLinear(const Gray &src, int w, int h);                  // INTER_LINEAR
// GaussianBlur(sigma) для числа на точку, ядро как у OpenCV для float, край BORDER_REFLECT_101
std::vector<float> gaussian(const std::vector<float> &v, int w, int h, double sigma);
}
