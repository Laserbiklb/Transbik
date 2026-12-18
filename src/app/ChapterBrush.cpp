// Кисти шага «Результат»: «Вернуть оригинал» и «Стереть» правят чистую страницу.
// Мазки — список в документе страницы (info.brush); слой «Кисти» над чистой страницей — их итог.
// «Стереть заново» чистит страницу заново и накладывает те же мазки (поэтому они его переживают).
// Каждый мазок помнит, чем стирал (fill: lama — умная заливка, near — по соседним точкам): повтор даёт то же самое.
#include "Chapter.h"
#include "Models.h"
#include "core/Paths.h"
#include "engine/Brush.h"
#include "engine/Compositor.h"
#include "engine/Lama.h"
#include "engine/Sam.h"
#include "engine/PageDoc.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtConcurrent>

QByteArray Chapter::brushSig(const QJsonArray &ops) {
    return QCryptographicHash::hash(QJsonDocument(ops).toJson(QJsonDocument::Compact), QCryptographicHash::Md5).toHex();
}

Layer Chapter::brushLayerOf(const CvLike::Rgb &orig, const CvLike::Rgb &clean, const QJsonArray &ops) {
    Layer out;
    if (ops.isEmpty() || orig.w != clean.w || orig.h != clean.h)
        return out;
    const QString model = QDir(Paths::modelsDir()).filePath(Lama::modelRel());
    const bool lamaHere = QFile::exists(model);
    // умная заливка мазка; готовые заплатки запоминаются на диске — иначе каждый повтор мазков снова ждал бы нейросеть
    const QString cache = QDir(Paths::cacheDir()).filePath(QStringLiteral("brush"));
    const Brush::Fill lama = [&](CvLike::Rgb &bg, const CvLike::Gray &m, const QRect &box) {
        QCryptographicHash h(QCryptographicHash::Md5);
        const CvLike::Gray mm = m.crop(box.x(), box.y(), box.width(), box.height());
        h.addData(QByteArrayView(reinterpret_cast<const char *>(mm.px.data()), qsizetype(mm.px.size())));
        for (int y = box.top(); y <= box.bottom(); ++y)
            h.addData(QByteArrayView(reinterpret_cast<const char *>(bg.at(box.x(), y)), qsizetype(box.width()) * 3));
        h.addData(QStringLiteral("%1,%2,%3,%4").arg(box.x()).arg(box.y()).arg(box.width()).arg(box.height()).toLatin1());
        const QString file = QDir(cache).filePath(QString::fromLatin1(h.result().toHex().left(16)) + QStringLiteral(".png"));
        const QImage saved = QImage(file).convertToFormat(QImage::Format_RGB888);
        if (!saved.isNull() && saved.size() == box.size()) {
            for (int y = 0; y < box.height(); ++y)
                std::copy_n(saved.constScanLine(y), size_t(box.width()) * 3, bg.at(box.x(), box.y() + y));
            return true;
        }
        if (!lamaHere)
            return false;
        QString err;
        const CvLike::Rgb net = Lama::fill(model, bg, m, &err);
        if (net.px.empty()) {
            qWarning().noquote() << QStringLiteral("Умная заливка мазка не сработала (%1) — затираю по соседним точкам").arg(err);
            return false;
        }
        QImage patch(box.width(), box.height(), QImage::Format_RGB888);
        for (int y = 0; y < box.height(); ++y) {
            std::copy_n(net.at(box.x(), box.y() + y), size_t(box.width()) * 3, bg.at(box.x(), box.y() + y));
            std::copy_n(net.at(box.x(), box.y() + y), size_t(box.width()) * 3, patch.scanLine(y));
        }
        QDir().mkpath(cache);
        patch.save(file);
        return true;
    };
    CvLike::Rgb bg = clean;
    for (const QJsonValue &v : ops) {
        const QJsonObject o = v.toObject();
        const Brush::Stroke s = Brush::Stroke::fromJson(o);
        Brush::apply(bg, orig, s, o["fill"].toString() == QLatin1String("lama") ? lama : Brush::Fill());
    }
    // слой — только изменившиеся точки, в их рамке
    int x0 = bg.w, y0 = bg.h, x1 = -1, y1 = -1;
    for (int y = 0; y < bg.h; ++y)
        for (int x = 0; x < bg.w; ++x)
            if (!std::equal(bg.at(x, y), bg.at(x, y) + 3, clean.at(x, y)))
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    if (x1 < 0)
        return out;
    QImage img(x1 - x0 + 1, y1 - y0 + 1, QImage::Format_RGBA8888);
    img.fill(Qt::transparent);
    for (int y = y0; y <= y1; ++y) {
        uchar *row = img.scanLine(y - y0);
        for (int x = x0; x <= x1; ++x)
            if (!std::equal(bg.at(x, y), bg.at(x, y) + 3, clean.at(x, y))) {
                std::copy_n(bg.at(x, y), 3, row + (x - x0) * 4);
                row[(x - x0) * 4 + 3] = 255;
            }
    }
    out.id = QStringLiteral("brush");
    out.role = QStringLiteral("brush");
    out.name = QStringLiteral("Кисти");
    out.image = img;
    out.pos = QPoint(x0, y0);
    return out;
}

bool Chapter::brushCan() const {
    if (!isOpen() || running())
        return false;
    const QJsonObject info = m_info.value(m_pids.value(m_page));
    return !info.isEmpty() && info["error"].toString().isEmpty();
}

QString Chapter::brushStroke(const QString &kind, double radius, const QVariantList &points) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (running())
        return QStringLiteral("Подожди, пока закончится «Старт»");
    if (!brushCan())
        return QStringLiteral("Сначала нажми «Старт», чтобы на странице была чистая картинка");
    if (kind != QLatin1String("orig") && kind != QLatin1String("erase"))
        return QStringLiteral("Нет такой кисти");
    Brush::Stroke s;
    s.t = kind;
    s.r = std::clamp(radius, 0.5, 400.0);
    for (const QVariant &v : points) {
        const QVariantList p = v.toList();
        if (p.size() >= 2)
            s.pts << QPointF(p[0].toDouble(), p[1].toDouble());
    }
    if (s.pts.isEmpty())
        return {};
    QJsonObject o = s.toJson();
    if (kind == QLatin1String("erase"))
        o["fill"] = Models::instance()->lamaReady() ? QStringLiteral("lama") : QStringLiteral("near");
    return addStroke(m_pids.value(m_page), o);
}

// Добавить мазок в документ страницы: один мазок — один шаг отмены; слой «Кисти» пересчитается в фоне
QString Chapter::addStroke(const QString &pid, const QJsonObject &op) {
    const QByteArray before = m_project.doc(pid);
    PageDoc::Doc doc;
    if (!PageDoc::load(m_project, pid, doc))
        return QStringLiteral("Страница не читается из проекта");
    QJsonArray ops = doc.info["brush"].toArray();
    ops << op;
    doc.info["brush"] = ops;
    doc.info["stamp"] = QString::number(QDateTime::currentMSecsSinceEpoch());
    if (!PageDoc::save(m_project, pid, doc))
        return QStringLiteral("Мазок не записался в проект");
    m_info.insert(pid, doc.info);
    const bool orig = op["t"].toString() == QLatin1String("orig");
    const QString what = orig ? QStringLiteral("«Вернуть оригинал»") : QStringLiteral("«Стереть»");
    Snapshot snap{m_phrases, m_searched, op.contains("obj") ? QStringLiteral("%1 по объекту").arg(what) : QStringLiteral("мазок %1").arg(what),
                  m_pasteUndo, {}};
    snap.docs.insert(pid, before);
    m_undo << snap;
    if (m_undo.size() > 100)
        m_undo.removeFirst();
    m_redo.clear();
    emit historyChanged();
    brushRefresh(pid);
    return {};
}

QString Chapter::brushObject(const QString &kind, double x, double y, double w, double h) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (running())
        return QStringLiteral("Подожди, пока закончится «Старт»");
    if (!brushCan())
        return QStringLiteral("Сначала нажми «Старт», чтобы на странице была чистая картинка");
    if (kind != QLatin1String("orig") && kind != QLatin1String("erase"))
        return QStringLiteral("Нет такой кисти");
    if (m_samWorking)
        return QStringLiteral("Подожди, нейросеть ещё ищет контур");
    if (w < 4 || h < 4)
        return QStringLiteral("small");
    if (!Models::instance()->samReady()) {
        Models::instance()->downloadSam();       // качается при первом использовании; потом — обвести ещё раз
        return QStringLiteral("sam");
    }
    const QString pid = m_pids.value(m_page);
    PageDoc::Doc doc;
    if (!PageDoc::load(m_project, pid, doc))
        return QStringLiteral("Страница не читается из проекта");
    // «Вернуть оригинал» ищет объект на оригинале, «Стереть» — остаток на чистой странице (с мазками)
    QImage clean;
    Layer brushL;
    for (const Layer &l : doc.layers) {
        if (l.role == QLatin1String("clean"))
            clean = l.image;
        if (l.role == QLatin1String("brush"))
            brushL = l;
    }
    const QString path = m_pages.value(m_page);
    const bool orig = kind == QLatin1String("orig");
    const bool lama = Models::instance()->lamaReady();
    const QRectF box(x, y, w, h);
    m_samWorking = true;
    m_samBox = box;
    emit samChanged();
    auto *watch = new QFutureWatcher<QPair<QJsonObject, QString>>(this);
    connect(watch, &QFutureWatcher<QPair<QJsonObject, QString>>::finished, this, [this, watch, pid] {
        const QPair<QJsonObject, QString> r = watch->result();
        watch->deleteLater();
        m_samWorking = false;
        emit samChanged();
        if (!Sam::deviceName().isEmpty())
            m_device = Sam::deviceName();
        QString err = r.second;
        if (err.isEmpty() && isOpen())
            err = addStroke(pid, r.first);
        emit brushObjectDone(err);
    });
    watch->setFuture(QtConcurrent::run([path, clean, brushL, orig, lama, box] {
        QPair<QJsonObject, QString> res;
        CvLike::Rgb img;
        if (orig || clean.isNull()) {
            QImageReader rd(path);
            rd.setAutoTransform(false);
            img = CvLike::Rgb::from(rd.read());
        } else {
            img = CvLike::Rgb::from(clean);
            if (!brushL.image.isNull()) {         // мазки поверх чистой страницы
                const QImage b = brushL.image.convertToFormat(QImage::Format_RGBA8888);
                for (int yy = 0; yy < b.height(); ++yy) {
                    const uchar *row = b.constScanLine(yy);
                    for (int xx = 0; xx < b.width(); ++xx) {
                        const int X = brushL.pos.x() + xx, Y = brushL.pos.y() + yy;
                        if (row[xx * 4 + 3] && X >= 0 && Y >= 0 && X < img.w && Y < img.h)
                            std::copy_n(row + xx * 4, 3, img.at(X, Y));
                    }
                }
            }
        }
        if (img.px.empty()) {
            res.second = QStringLiteral("Страница не читается");
            return res;
        }
        QRect where;
        QString err;
        const CvLike::Gray m = Sam::segment(Paths::modelsDir(), img, box, &where, &err);
        if (!err.isEmpty()) {
            res.second = QStringLiteral("Нейросеть «По объекту» не сработала: %1").arg(err);
            return res;
        }
        if (m.empty()) {
            res.second = QStringLiteral("В рамке не нашлось объекта — обведи его плотнее.");
            return res;
        }
        Brush::Stroke s;
        s.t = orig ? QStringLiteral("orig") : QStringLiteral("erase");
        s.obj = m;
        s.objAt = where.topLeft();
        s.grow = orig ? 2 : 3;          // чуть шире контура: захватить сглаженный край букв
        res.first = s.toJson();
        if (!orig)
            res.first["fill"] = lama ? QStringLiteral("lama") : QStringLiteral("near");
        return res;
    }));
    return {};
}

// Пересчитать слой «Кисти» страницы, если он не про нынешний список мазков (в фоне; побеждает последний)
void Chapter::brushRefresh(const QString &pid) {
    PageDoc::Doc doc;
    if (!PageDoc::load(m_project, pid, doc))
        return;
    const QJsonArray ops = doc.info["brush"].toArray();
    const QByteArray sig = brushSig(ops);
    bool hasLayer = false;
    QImage clean;
    for (const Layer &l : doc.layers) {
        hasLayer = hasLayer || l.role == QLatin1String("brush");
        if (l.role == QLatin1String("clean"))
            clean = l.image;
    }
    if (doc.info["brushSig"].toString().toLatin1() == sig || (ops.isEmpty() && !hasLayer) || clean.isNull()) {
        if (m_brushJobs == 0)
            emit brushDone();    // слой уже про эти мазки (или страница без чистки)
        return;
    }
    const int page = int(m_pids.indexOf(pid));
    const QString path = m_pages.value(page);
    ++m_brushJobs;
    emit brushWorkingChanged();
    auto *watch = new QFutureWatcher<Layer>(this);
    connect(watch, &QFutureWatcher<Layer>::finished, this, [this, watch, pid, sig] {
        Layer layer = watch->result();
        watch->deleteLater();
        --m_brushJobs;
        PageDoc::Doc now;
        // пока считалось, мазки могли поменяться (новый мазок, Ctrl+Z) — тогда этот итог не нужен
        if (isOpen() && PageDoc::load(m_project, pid, now) && brushSig(now.info["brush"].toArray()) == sig) {
            std::vector<Layer> layers;
            for (Layer &l : now.layers) {
                if (l.role == QLatin1String("brush"))
                    continue;
                layers.push_back(std::move(l));
                if (layers.back().role == QLatin1String("clean") && !layer.image.isNull())
                    layers.push_back(layer);      // сразу над чистой страницей, под переводом
            }
            now.layers = std::move(layers);
            now.info["brushSig"] = QString::fromLatin1(sig);
            if (PageDoc::save(m_project, pid, now)) {
                m_info.insert(pid, now.info);
                resultRefresh();
            }
        }
        emit brushWorkingChanged();
        if (m_brushJobs == 0)
            emit brushDone();
    });
    watch->setFuture(QtConcurrent::run([path, clean, ops] {
        QImageReader r(path);
        r.setAutoTransform(false);
        const QImage img = r.read();
        if (img.isNull())
            return Layer();
        return brushLayerOf(CvLike::Rgb::from(img), CvLike::Rgb::from(clean), ops);
    }));
}

#ifdef TRANSBIK_DEV
QVariantList Chapter::devCleanPixels(const QVariantList &points) const {
    PageDoc::Doc doc;
    if (!PageDoc::load(m_project, m_pids.value(m_page), doc))
        return {};
    std::vector<Layer> layers;
    for (Layer &l : doc.layers)
        if (l.role == QLatin1String("clean") || l.role == QLatin1String("brush"))
            layers.push_back(std::move(l));
    const QImage img = Compositor::flatten(layers, doc.size, Qt::white, 0);
    QVariantList out;
    for (const QVariant &v : points) {
        const QVariantList p = v.toList();
        const int x = p.value(0).toInt(), y = p.value(1).toInt();
        if (!QRect(QPoint(), img.size()).contains(x, y)) {
            out << QVariant(QVariantList{});
            continue;
        }
        const QColor c = img.pixelColor(x, y);
        out << QVariant(QVariantList{c.red(), c.green(), c.blue()});
    }
    return out;
}
#endif
