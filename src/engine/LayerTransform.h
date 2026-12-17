#pragma once
#include "Layer.h"
#include "Transform.h"
#include <QByteArray>
#include <QHash>
#include <vector>

// Трансформация у слоёв страницы. У слоя-картинки хранятся исходная картинка и настройки трансформации
// (Layer::transform): сколько её ни правь, счёт идёт от исходника, качество не падает, и всегда можно вернуть как было.
// Сборщик страницы, видеокарта и PSD видят такой слой уже трансформированным — обычным слоем с готовой картинкой.
// Маска слоя лежит на странице и с картинкой не трансформируется; эффекты считаются от уже трансформированной формы.
namespace Transform {

// Отпечаток настроек: одинаковые настройки — одинаковый отпечаток
QByteArray fingerprint(const Params &params);

// Память готовых трансформаций: пока исходная картинка слоя и настройки те же, заново не считается
// (и готовая картинка остаётся той же — видеокарте не нужно загружать её снова).
class Cache {
public:
    void nextRound(); // начать новую сборку страницы; то, что не понадобилось 30 сборок подряд, забывается
    int size() const { return int(m_items.size()); }
    int computed() const { return m_computed; } // сколько раз трансформация считалась заново (для проверок)
    Result get(const QImage &image, const Params &params);
private:
    struct Item { Result result; quint64 used = 0; };
    QHash<QByteArray, Item> m_items;
    quint64 m_round = 0;
    int m_computed = 0;
};

// Есть ли в стопке (и в группах) слои с трансформацией
bool anyTransforms(const std::vector<Layer> &layers);
// Слой с трансформацией → обычный слой с готовой картинкой на своём месте (настройки трансформации сброшены).
// Если трансформация невозможна (см. isValid) — слой остаётся с исходной картинкой, как будто трансформации нет.
Layer resolved(const Layer &layer, Cache *cache = nullptr);
// Вся стопка, включая группы
std::vector<Layer> resolveAll(const std::vector<Layer> &layers, Cache *cache = nullptr);
// «Готово» у слоя кистей: трансформация запекается в картинку слоя насовсем (дальше по нему можно рисовать).
// То же, что resolved, названо отдельно, чтобы в коде было видно намерение.
inline Layer baked(const Layer &layer) { return resolved(layer); }

}
