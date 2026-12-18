#pragma once
#include "CvLike.h"
#include <QList>
#include <QRect>
#include <optional>

// Куски страницы для Qwen и общие листы (clean.qwen_res, qwen_crops, pack_sheets старого Transbik).
// Qwen видит не всю страницу, а куски вокруг фраз (с запасом, чтобы видел рисунок); выгодные куски сливаются; если
// куски вместе стоят не меньше 90% целой страницы — страница стирается целиком. Мелкие куски с разных страниц
// складываются полками в общие листы — так не платим ~25 с за запуск на каждый кусок.
// Время считается по прикидке: 25 с на запуск + 195 с на мегапиксель.
namespace QwenPlan {
using CvLike::Rgb;

constexpr double kRunSec = 25.0;        // примерно: сколько Qwen тратит на любой запуск сверх самой картинки
constexpr double kSecPerMp = 195.0;     // примерно: секунд на мегапиксель
constexpr int kSheetGap = 24;           // промежуток между кусками в листе

// resolution для куска w × h: собственный размер (кратно 32), но не меньше 512 и не больше full (целая страница)
int res(int w, int h, int full);
// Куски страницы W × H для Qwen вокруг рамок фраз; пусто (nullopt) — дешевле стереть страницу целиком
std::optional<QList<QRect>> crops(const QList<QRect> &boxes, int W, int H, int full);

struct Size { int w, h, r; };            // кусок и его resolution
struct Item { int k, x, y, w, h; };      // кусок k в листе: место и размер, к которому он приведён
struct Sheet { int W, H, r; QList<Item> items; };
// Сложить куски в общие листы (лист не больше целой страницы; кусок — в лист, только если так быстрее)
QList<Sheet> packSheets(const QList<Size> &sizes, int full);

// Image.resize(…, LANCZOS) из PIL (Pillow): так старый Transbik приводит кусок к размеру в листе и обратно
Rgb resizeLanczos(const Rgb &src, int w, int h);
}
