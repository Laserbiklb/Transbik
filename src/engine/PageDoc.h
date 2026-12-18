#pragma once
#include "Layer.h"
#include <QByteArray>
#include <QJsonObject>
#include <QSet>
#include <QSize>
#include <functional>

class Project;

// Страница как документ: стопка слоёв. Хранится в проекте главы: описание слоёв — текстом (JSON),
// картинки слоёв и масок — отдельно, по отпечатку содержимого (одинаковое не пишется дважды,
// не изменившийся слой при сохранении не переписывается).
namespace PageDoc {

struct Doc {
    QSize size;                   // размер страницы в точках
    std::vector<Layer> layers;    // снизу вверх
    QJsonObject info;             // что знает «Старт» о странице: отпечатки чистки и вставки, фразы, предупреждения
};

// Записать документ страницы pid. used (если дан) пополняется ключами картинок, на которые он ссылается.
bool save(Project &project, const QString &pid, const Doc &doc, QSet<QByteArray> *used = nullptr);
// Прочитать. false — документа нет или он испорчен (error говорит, что именно).
bool load(const Project &project, const QString &pid, Doc &doc, QString *error = nullptr);
// Прочитать документ из готового текста JSON; картинки — через blob (ключ → запись). Годится для рабочих потоков:
// базу проекта читает только главный поток, а здесь картинки могут браться из заранее прочитанных записей.
using Blobs = std::function<QByteArray(const QByteArray &key)>;
bool parse(const QByteArray &json, const Blobs &blob, Doc &doc, QString *error = nullptr);
// Ключи картинок, на которые ссылается записанный документ (для уборки лишнего)
QSet<QByteArray> usedBlobs(const Project &project, const QString &pid);

// Картинка ↔ запись в проекте (сжатие без потерь)
QByteArray packImage(const QImage &image, QByteArray *key = nullptr);
QImage unpackImage(const QByteArray &data);

}
