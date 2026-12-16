#pragma once
#include "Blend.h"
#include "EffectStyle.h"
#include "Layer.h"
#include <QByteArray>
#include <QHash>
#include <memory>
#include <vector>
#include <QColor>
#include <QImage>
#include <QList>
#include <QPoint>

// Эффекты слоя — одни и те же для фраз, картинок и слоёв кистей. Считаются от формы слоя (его непрозрачности):
// обводка, тень, свечение и остальное. Живой показ и готовый файл считаются этим же кодом.
// Там, где эффект есть в Photoshop, он устроен так же, как там.
namespace Effects {

// Кусок готовой картинки: слой и то, как он кладётся на страницу
struct Piece {
    QImage image;                   // RGBA 8 бит без умножения на прозрачность
    QPoint pos;
    Blend::Mode blend = Blend::Mode::Normal;
    double opacity = 1.0;
    QString what;                   // что это: "fill" — сами буквы, иначе имя эффекта
};

// Разложить слой с эффектами на куски, снизу вверх. image — картинка слоя (RGBA 8 бит без умножения), pos — её место.
QList<Piece> render(const QImage &image, QPoint pos, const Style &style);

// Память готовых эффектов: пока картинка слоя, его маска и настройки эффектов те же, эффекты заново не считаются
// (и картинки кусков остаются теми же — видеокарте не нужно загружать их снова).
class Cache {
public:
    // начать новую сборку страницы; то, что не понадобилось 30 сборок подряд, забывается
    void nextRound();
    int size() const { return int(m_items.size()); }
    int computed() const { return m_computed; } // сколько раз эффекты считались заново (для проверок)
    int fieldsComputed() const { return m_fieldsComputed; } // сколько раз считались расстояния до края формы
    // для самого расчёта эффектов: расстояния до края формы слоя (не зависят от настроек эффектов)
    std::shared_ptr<void> field(const QByteArray &key);
    void keepField(const QByteArray &key, std::shared_ptr<void> data, bool isField = true);
private:
    friend Layer expand(const Layer &, const Style &, Cache *);
    struct Item { QList<Piece> pieces; quint64 used = 0; };
    QHash<QByteArray, Item> m_items;
    struct FieldItem { std::shared_ptr<void> data; quint64 used = 0; };
    QHash<QByteArray, FieldItem> m_fields;
    int m_fieldsComputed = 0;
    quint64 m_round = 0;
    int m_computed = 0;
};

// Слой с эффектами → группа обычных слоёв, которую складывает общий сборщик страницы (и показывает видеокарта).
// Прозрачность слоя действует на всё вместе, наложение слоя — на сами буквы, у эффектов наложение своё.
Layer expand(const Layer &layer, const Style &style, Cache *cache = nullptr);

// Есть ли в стопке (и в группах) слои с включёнными эффектами
bool anyEffects(const std::vector<Layer> &layers);
// Вся стопка: каждый слой с эффектами (Layer::effects) заменён группой обычных слоёв. Слои с обтравкой по слою
// с эффектами ложатся на сами буквы — под обводкой, над тенью. Так стопку видят сборщик страницы, видеокарта и PSD.
std::vector<Layer> expandAll(const std::vector<Layer> &layers, Cache *cache = nullptr);

// Только для проверок: считать расстояния до края плитками такого размера (0 — как обычно: плитками только большие картинки)
void setFieldTileForTests(int tile);

// Отпечаток настроек эффектов: одинаковые настройки — одинаковый отпечаток
QByteArray fingerprint(const Style &style);

// Расстояние от каждой точки до края формы, со знаком: внутри — меньше нуля, снаружи — больше. Точность — около трети точки.
// alpha — непрозрачность 0…1, w × h. Нужна для проверок.
std::vector<float> signedDistance(const std::vector<float> &alpha, int w, int h);

}
