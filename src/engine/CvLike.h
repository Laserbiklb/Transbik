#pragma once
#include <QImage>
#include <QRect>
#include <cstdint>
#include <vector>

// Операции над масками и картинками — точь-в-точь как в OpenCV 4 (cv2), на которых написаны разбор и чистка
// старого Transbik (old/app/core/analyze.py, clean.py). Программе OpenCV не нужен; совпадение с cv2 проверяют
// автотесты (эталоны из старого кода).
namespace CvLike {

// Маска или полутоновая картинка: байт на точку, строка за строкой
struct Gray {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    Gray() = default;
    Gray(int w_, int h_, uint8_t v = 0) : w(w_), h(h_), px(size_t(w_) * size_t(h_), v) {}
    uint8_t &at(int x, int y) { return px[size_t(y) * w + x]; }
    uint8_t at(int x, int y) const { return px[size_t(y) * w + x]; }
    bool empty() const { return w == 0 || h == 0; }
    bool any() const;
    size_t count() const;          // ненулевых точек
    Gray crop(int x, int y, int cw, int ch) const;
};
struct Floats {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(y) * w + x]; }
};

// Связные области ненулевых точек (connectivity 4 или 8). Номера — с 1, по порядку первой точки при обходе
// строк сверху вниз, слева направо (как cv2.connectedComponents); 0 — фон. Возвращает число номеров с фоном.
struct Stat { int left = 0, top = 0, width = 0, height = 0, area = 0; };
int connectedComponents(const Gray &m, int connectivity, std::vector<int> &labels, std::vector<Stat> *stats = nullptr);

// Расстояние до ближайшей нулевой точки: cv2.distanceTransform(m, DIST_L2, 3 или 5) — приближённая маска OpenCV
Floats distanceL2(const Gray &m, int maskSize);

// Окно для расширения и сжатия: прямоугольник или эллипс (cv2.getStructuringElement), якорь — середина (w/2, h/2)
struct Kernel { int w = 3, h = 3; std::vector<uint8_t> on; int ax = 1, ay = 1; };
Kernel rect(int w, int h);
Kernel ellipse(int w, int h);
Gray dilate(const Gray &m, const Kernel &k);
Gray erode(const Gray &m, const Kernel &k);
Gray open(const Gray &m, const Kernel &k);    // cv2.MORPH_OPEN: сжать, потом расширить
Gray close(const Gray &m, const Kernel &k);   // cv2.MORPH_CLOSE: расширить, потом сжать

// Всё, что целиком окружено ненулевыми точками (заливка снаружи, connectivity 4) — clean._enclosed
Gray enclosed(const Gray &m);

// np.round — округление половин к чётному
inline double roundEven(double v) { return std::nearbyint(v); }

// cv2.cvtColor(RGB2GRAY) для одной точки: целочисленная формула OpenCV 4 (веса 0,299 / 0,587 / 0,114, сдвиг 15 — подобрано и сверено)
inline uint8_t gray(const uint8_t *rgb) { return uint8_t((rgb[0] * 9798 + rgb[1] * 19235 + rgb[2] * 3735 + 16384) >> 15); }
// Порог Оцу (cv2.threshold(..., THRESH_OTSU)) по полутоновой картинке
int otsu(const Gray &g);
// cv2.resize: INTER_AREA (уменьшение) и INTER_NEAREST
Gray resizeArea(const Gray &m, int w, int h);
Gray resizeNearest(const Gray &m, int w, int h);
// cv2.getRotationMatrix2D и cv2.warpAffine(..., INTER_NEAREST), за краем — 0
void rotationMatrix(double cx, double cy, double angleDeg, double scale, double m[6]);
Gray warpAffineNearest(const Gray &m, const double M[6], int w, int h);

// Генератор случайных чисел OpenCV (cv::RNG): нужен, чтобы cv2.kmeans давал те же центры
struct Rng {
    uint64_t state = 0xffffffffu;
    explicit Rng(uint64_t s = 0xffffffffu) : state(s ? s : 0xffffffffu) {}
    unsigned next() { state = uint64_t(unsigned(state)) * 4164903690u + unsigned(state >> 32); return unsigned(state); }
    double uniform01() { const unsigned t = next(); return double((uint64_t(t) << 32) | next()) * 5.4210108624275221700372640043497e-20; }
};
// cv2.kmeans(data, K, None, (EPS + MAX_ITER, maxCount, eps), attempts, KMEANS_PP_CENTERS):
// data — N точек по dims чисел; labels — номер группы каждой точки; centers — K × dims
double kmeans(const std::vector<float> &data, int dims, int K, int maxCount, double eps, int attempts, Rng &rng,
              std::vector<int> &labels, std::vector<float> &centers);

// Картинка RGB одним куском (без отступов строк): из QImage любого формата
struct Rgb {
    int w = 0, h = 0;
    std::vector<uint8_t> px;     // r, g, b подряд
    static Rgb from(const QImage &img);
    QImage toImage() const;
    const uint8_t *at(int x, int y) const { return &px[(size_t(y) * w + x) * 3]; }
    uint8_t *at(int x, int y) { return &px[(size_t(y) * w + x) * 3]; }
};

// cv2.inpaint(src, mask, radius, INPAINT_TELEA): заполнить точки маски по соседним (метод Telea, «быстрый марш»).
// Перенос OpenCV 4 (modules/photo/src/inpaint.cpp) точь-в-точь, с его особенностями (удвоенная разность в градиенте,
// +0,5 перед округлением, цвет соседа — со сдвигом на точку у края)
Rgb inpaintTelea(const Rgb &src, const Gray &mask, double radius);

}
