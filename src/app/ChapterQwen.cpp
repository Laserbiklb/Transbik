// Шаг «Результат»: текст поверх рисунка и в непростых пузырях стирает Qwen в ComfyUI.
// Qwen получает не всю страницу, а куски вокруг этих фраз (QwenPlan); стёртые куски запоминаются в data\cache\qwen,
// поэтому новая фраза на странице стоит одного нового куска. При «Старт» на нескольких страницах мелкие куски
// складываются в общие листы и стираются за один запуск. Дальше — та же вклейка, что у LaMa (Clean::pasteRegions).
#include "Chapter.h"
#include "core/ComfyServer.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include "core/ComfySetup.h"
#include "Models.h"
#include "core/ModelApi.h"
#include "engine/QwenPlan.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QtConcurrent>
#include <QJsonDocument>

Chapter::QwenSetup Chapter::qwenSetup() const {
    QwenSetup q;
    const QString method = m_settings ? m_settings->value(QStringLiteral("clean/method"), QStringLiteral("qwen")).toString() : QStringLiteral("qwen");
    q.server = m_settings ? m_settings->value(QStringLiteral("comfy/url")).toString().trimmed() : QString();
    while (q.server.endsWith(QLatin1Char('/')))
        q.server.chop(1);
    q.comfyDir = m_settings ? m_settings->value(QStringLiteral("comfy/dir")).toString().trimmed() : QString();
    // выбранная модель Qwen (настройки «ComfyUI и Qwen»; по умолчанию — «Стандарт»)
    q.settings.unet = Models::instance()->qwenFile(QStringLiteral("unet"));
    q.settings.clip = Models::instance()->qwenFile(QStringLiteral("clip"));
    q.settings.vae = Models::instance()->qwenFile(QStringLiteral("vae"));
    q.wanted = method == QLatin1String("qwen");
    // Qwen готов: адрес ComfyUI в настройках (у того ComfyUI свои модели) или установленный ComfyUI (свой или указанный)
    // и все файлы выбранной модели. Не готов — стирает LaMa, если она скачана (включается сама)
    q.ready = !q.server.isEmpty() ||
              (ComfyServer::find(q.comfyDir).has_value() && ComfySetup::modelsReady(q.settings.unet, q.settings.clip, q.settings.vae));
    q.on = q.wanted && q.ready;
    // скорость: «Быстро» — 14 шагов, 1280; «Обычно» — 25, 1536; «Качество» — 40, 1536
    // пока не выбрано вручную: «Лёгкая» модель — «Быстро», остальные — «Обычно»
    q.speed = m_settings ? m_settings->value(QStringLiteral("comfy/speed")).toString() : QString();
    if (q.speed.isEmpty())
        q.speed = Models::instance()->qwenFile(QStringLiteral("unet")).endsWith(QLatin1String(".gguf"), Qt::CaseInsensitive) ? QStringLiteral("fast")
                                                                                                                      : QStringLiteral("normal");
    if (q.speed == QLatin1String("fast")) {
        q.settings.steps = 14;
        q.settings.resolution = 1280;
    } else if (q.speed == QLatin1String("quality")) {
        q.settings.steps = 40;
        q.settings.resolution = 1536;
    } else {
        q.speed = QStringLiteral("normal");
    }
    // свой workflow: data\qwen_api.json (Export API из ComfyUI)
    QFile ex(QDir(Paths::dataDir()).filePath(QStringLiteral("qwen_api.json")));
    if (ex.open(QIODevice::ReadOnly))
        q.exported = QJsonDocument::fromJson(ex.readAll()).object();
    // перед Qwen — выгрузить модель из LM Studio по адресу из «Перевод моделью» (память видеокарты — Qwen)
    q.lm.url = m_settings ? m_settings->value(QStringLiteral("model/url"), QString::fromLatin1(ModelApi::kDefaultUrl)).toString() : QString::fromLatin1(ModelApi::kDefaultUrl);
    if (q.lm.url.trimmed().isEmpty())
        q.lm.url = QString::fromLatin1(ModelApi::kDefaultUrl);
    q.lm.key = m_settings ? Secret::unprotect(m_settings->value(QStringLiteral("model/key")).toString()) : QString();
    q.log = qEnvironmentVariable("TRANSBIK_DEV_COMFY_LOG");    // журнал чужого ComfyUI (для проверок); у своего — свой
    q.cache = QDir(Paths::cacheDir()).filePath(QStringLiteral("qwen"));
    q.work = QDir(q.cache).filePath(QStringLiteral("work"));
    return q;
}

QString Chapter::cleanerLabel() const {
    const QwenSetup q = qwenSetup();
    // Qwen выбран, но не готов, а LaMa есть — стирает LaMa
    if (!q.on && (!q.wanted || Models::instance()->lamaReady()))
        return QStringLiteral("LaMa");
    return QStringLiteral("Qwen · ") + (q.speed == QLatin1String("fast") ? QStringLiteral("Быстро") : q.speed == QLatin1String("quality") ? QStringLiteral("Качество")
                                                                                                                                         : QStringLiteral("Обычно"));
}

QString Chapter::hardCleanerSig() const {
    const QwenSetup q = qwenSetup();
    if (!q.on)
        return QStringLiteral("lama");
    return QStringLiteral("qwen|%1|%2|%3|%4").arg(q.settings.steps).arg(q.settings.resolution).arg(q.settings.unet)
        .arg(QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(q.exported).toJson(QJsonDocument::Compact), QCryptographicHash::Md5).toHex()));
}

// Перед первым заданием Qwen: модель в LM Studio выгрузить, чтобы память видеокарты досталась Qwen
void Chapter::qwenFreeLm(const QwenSetup &q) {
    const QStringList gone = ModelApi::unloadLmStudio(q.lm);
    if (gone.isEmpty())
        return;
    const QString msg = QStringLiteral("Выгрузил модель из LM Studio, чтобы хватило памяти для Qwen: %1").arg(gone.join(QStringLiteral(", ")));
    qInfo().noquote() << msg;
    if (q.live->say)
        q.live->say(msg);
}

bool Chapter::qwenServer(const QwenSetup &q, const QwenTick &tick, const std::shared_ptr<std::atomic_bool> &cancel) {
    QwenSetup::Server &sv = *q.live;
    if (sv.tried)
        return !sv.url.isEmpty();
    sv.tried = true;
    qwenFreeLm(q);
    // адрес из настроек — если отвечает; иначе свой, уже запущенный программой; иначе программа запускает свой
    if (!q.server.isEmpty() && Comfy::alive(q.server)) {
        sv.url = q.server;
        sv.log = q.log;
        return true;
    }
    if (const QString u = ComfyServer::runningUrl(); !u.isEmpty() && Comfy::alive(u)) {
        sv.url = u;
        sv.log = ComfyServer::logPath();
        return true;
    }
    if (!ComfyServer::find(q.comfyDir)) {
        sv.error = q.server.isEmpty() ? QStringLiteral("ComfyUI ещё не установлен: текст поверх рисунка стирает Qwen в ComfyUI. "
                                                       "Установить: Настройки → «ComfyUI и Qwen» → «Скачать».")
                                      : QStringLiteral("ComfyUI не отвечает по адресу %1").arg(q.server);
        return false;
    }
    QString err;
    sv.url = ComfyServer::start(q.comfyDir, [&tick](double sec) { if (tick) tick(QStringLiteral("запускаю ComfyUI"), QRect(), Comfy::Step(), sec); },
                                cancel, &err);
    sv.log = ComfyServer::logPath();
    sv.error = err;
    return !sv.url.isEmpty();
}

QString Chapter::qwenCropFile(const QwenSetup &q, const QString &pagePath, const QRect &rect, int r) {
    // кусок зависит от картинки страницы, места, размера для Qwen, модели, числа шагов и своего workflow
    const QFileInfo fi(pagePath);
    const QByteArray key = QStringLiteral("%1|%2|%3|%4,%5,%6,%7|%8|%9|%10|%11")
                               .arg(fi.absoluteFilePath()).arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch())
                               .arg(rect.x()).arg(rect.y()).arg(rect.width()).arg(rect.height()).arg(r)
                               .arg(q.settings.unet).arg(q.settings.steps).arg(q.exported.isEmpty() ? 0 : 1)
                               .toUtf8();
    return QDir(q.cache).filePath(fi.completeBaseName() + QStringLiteral("__") +
                                  QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Md5).toHex().left(12)) + QStringLiteral(".png"));
}

namespace {
CvLike::Rgb loadRgb(const QString &path) {
    const QImage img(path);
    return img.isNull() ? CvLike::Rgb() : CvLike::Rgb::from(img);
}
bool saveRgb(const CvLike::Rgb &img, const QString &path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    return img.toImage().save(path);
}
CvLike::Rgb cropOf(const CvLike::Rgb &img, const QRect &r) {
    CvLike::Rgb out{r.width(), r.height(), std::vector<uint8_t>(size_t(r.width()) * r.height() * 3)};
    for (int y = 0; y < r.height(); ++y)
        std::copy_n(img.at(r.x(), r.y() + y), size_t(r.width()) * 3, &out.px[size_t(y) * r.width() * 3]);
    return out;
}
}

CvLike::Rgb Chapter::qwenNet(const QwenSetup &q, const QString &pagePath, const CvLike::Rgb &orig, const QList<QRect> &boxes,
                             const QwenTick &tick, const std::shared_ptr<std::atomic_bool> &cancel, QString *error) {
    const int W = orig.w, H = orig.h, full = q.settings.resolution;
    const std::optional<QList<QRect>> crops = QwenPlan::crops(boxes, W, H, full);
    Comfy::Job base;
    base.work = q.work;
    base.settings = q.settings;
    base.exported = q.exported;
    base.cancel = cancel;
    // ComfyUI — только когда правда нужен (все куски уже стёрты — не запускаем)
    auto server = [&](Comfy::Job &job) {
        if (!q.live->fatal.isEmpty()) {
            if (error)
                *error = q.live->fatal;
            return false;
        }
        if (!qwenServer(q, tick, cancel)) {
            if (error)
                *error = q.live->error;
            return false;
        }
        job.server = q.live->url;
        job.log = q.live->log;
        return true;
    };
    if (!crops) {
        // текста поверх рисунка много — Qwen стирает страницу целиком
        const QString file = qwenCropFile(q, pagePath, QRect(0, 0, W, H), full);
        CvLike::Rgb done = loadRgb(file);
        if (done.px.empty()) {
            Comfy::Job job = base;
            if (!server(job))
                return {};
            job.image = pagePath;
            job.tick = [&tick, W, H](double sec, Comfy::Step st) { if (tick) tick(QStringLiteral("вся страница"), QRect(0, 0, W, H), st, sec); };
            const QString out = Comfy::run(job, error);
            if (out.isEmpty()) {
                if (error && error->startsWith(QStringLiteral("ComfyUI не принял")))
                    q.live->fatal = *error;
                return {};
            }
            done = loadRgb(out);
            QDir(QFileInfo(out).absolutePath()).removeRecursively();
            QDir(QFileInfo(QFileInfo(out).absolutePath()).absolutePath()).removeRecursively();
            if (done.px.empty()) {
                if (error)
                    *error = QStringLiteral("не читается итог Qwen");
                return {};
            }
            saveRgb(done, file);
        }
        return done.w == W && done.h == H ? done : QwenPlan::resizeLanczos(done, W, H);
    }
    CvLike::Rgb res = orig;
    for (int k = 0; k < crops->size(); ++k) {
        const QRect c = (*crops)[k];
        const int r = QwenPlan::res(c.width(), c.height(), full);
        const QString file = qwenCropFile(q, pagePath, c, r);
        CvLike::Rgb piece = loadRgb(file);
        if (piece.px.empty()) {
            const QString src = QDir(q.work).filePath(QStringLiteral("_crops/") + QFileInfo(file).completeBaseName() + QStringLiteral(".png"));
            if (!saveRgb(cropOf(orig, c), src)) {
                if (error)
                    *error = QStringLiteral("не записывается кусок для Qwen");
                return {};
            }
            Comfy::Job job = base;
            if (!server(job)) {
                QFile::remove(src);
                return {};
            }
            job.image = src;
            job.settings.resolution = r;
            const QString part = QStringLiteral("кусок %1 из %2").arg(k + 1).arg(crops->size());
            job.tick = [&tick, part, c](double sec, Comfy::Step st) { if (tick) tick(part, c, st, sec); };
            const QString out = Comfy::run(job, error);
            QFile::remove(src);
            if (out.isEmpty()) {
                if (error && error->startsWith(QStringLiteral("ComfyUI не принял")))
                    q.live->fatal = *error;
                return {};
            }
            piece = loadRgb(out);
            QDir(QFileInfo(QFileInfo(out).absolutePath()).absolutePath()).removeRecursively();
            if (piece.px.empty()) {
                if (error)
                    *error = QStringLiteral("не читается итог Qwen");
                return {};
            }
            saveRgb(piece, file);
        }
        if (piece.w != c.width() || piece.h != c.height())
            piece = QwenPlan::resizeLanczos(piece, c.width(), c.height());
        for (int y = 0; y < c.height(); ++y)
            std::copy_n(&piece.px[size_t(y) * c.width() * 3], size_t(c.width()) * 3, res.at(c.x(), c.y() + y));
    }
    return res;
}

QString Chapter::qwenSheets(const QwenSetup &q, int count, const std::function<QwenPage(int)> &pageAt, const QwenTick &tick,
                            const std::shared_ptr<std::atomic_bool> &cancel, const std::function<void(const QString &)> &log) {
    // куски страниц, которых ещё нет в запомненных (страницы — по одной: в памяти остаются только куски)
    struct Piece { int page; QString file; CvLike::Rgb img; int w, h, r; };
    QList<Piece> jobs;
    const int full = q.settings.resolution;
    for (int i = 0; i < count; ++i) {
        if (cancel && cancel->load())
            return QStringLiteral("Остановлено");
        const QwenPage p = pageAt(i);
        if (p.boxes.isEmpty())
            continue;
        const std::optional<QList<QRect>> crops = QwenPlan::crops(p.boxes, p.orig.w, p.orig.h, full);
        if (!crops)
            continue;                        // эту страницу Qwen стирает целиком — отдельным запуском
        for (const QRect &c : *crops) {
            const int r = QwenPlan::res(c.width(), c.height(), full);
            const QString file = qwenCropFile(q, p.path, c, r);
            if (!QFileInfo::exists(file))
                jobs << Piece{p.page, file, cropOf(p.orig, c), c.width(), c.height(), r};
        }
    }
    QList<QwenPlan::Size> sizes;
    for (const Piece &j : jobs)
        sizes << QwenPlan::Size{j.w, j.h, j.r};
    QList<QwenPlan::Sheet> sheets;
    for (const QwenPlan::Sheet &s : QwenPlan::packSheets(sizes, full))
        if (s.items.size() > 1)              // одиночные куски — обычным путём
            sheets << s;
    for (int n = 0; n < sheets.size(); ++n) {
        if (cancel && cancel->load())
            return QStringLiteral("Остановлено");
        const QwenPlan::Sheet &sh = sheets[n];
        CvLike::Rgb canvas{sh.W, sh.H, std::vector<uint8_t>(size_t(sh.W) * sh.H * 3, 255)};
        QList<int> pagesOf;
        for (const QwenPlan::Item &it : sh.items) {
            const Piece &j = jobs[it.k];
            const CvLike::Rgb piece = it.w == j.w && it.h == j.h ? j.img : QwenPlan::resizeLanczos(j.img, it.w, it.h);
            for (int y = 0; y < it.h; ++y)
                std::copy_n(&piece.px[size_t(y) * it.w * 3], size_t(it.w) * 3, canvas.at(it.x, it.y + y));
            if (!pagesOf.contains(j.page + 1))
                pagesOf << j.page + 1;
        }
        std::sort(pagesOf.begin(), pagesOf.end());
        QStringList pg;
        for (int p : pagesOf)
            pg << QString::number(p);
        const QString label = QStringLiteral("лист %1 из %2: %3 кусков со стр. %4").arg(n + 1).arg(sheets.size()).arg(sh.items.size()).arg(pg.join(QStringLiteral(", ")));
        const QString src = QDir(q.work).filePath(QStringLiteral("_crops/_sheet_%1_%2.png").arg(n + 1).arg(QDateTime::currentSecsSinceEpoch()));
        saveRgb(canvas, src);
        if (!qwenServer(q, tick, cancel)) {
            QFile::remove(src);
            return q.live->error;
        }
        Comfy::Job job;
        job.server = q.live->url;
        job.work = q.work;
        job.settings = q.settings;
        job.settings.resolution = sh.r;
        job.exported = q.exported;
        job.log = q.live->log;
        job.cancel = cancel;
        job.image = src;
        job.tick = [&tick, label](double sec, Comfy::Step st) { if (tick) tick(label, QRect(), st, sec); };
        QString err;
        const QString out = Comfy::run(job, &err);
        QFile::remove(src);
        if (out.isEmpty()) {
            if (err.startsWith(QStringLiteral("ComfyUI не принял")))
                q.live->fatal = err;           // граф не принят (нет моделей, нет узла) — остальным заданиям то же
            if (err == QStringLiteral("Остановлено") || !q.live->fatal.isEmpty())
                return err;
            log(QStringLiteral("Qwen: %1 — не получилось (%2), куски сотрутся по одному").arg(label, err));
            continue;
        }
        CvLike::Rgb res = loadRgb(out);
        QDir(QFileInfo(QFileInfo(out).absolutePath()).absolutePath()).removeRecursively();
        if (res.px.empty())
            continue;
        if (res.w != sh.W || res.h != sh.H)
            res = QwenPlan::resizeLanczos(res, sh.W, sh.H);
        for (const QwenPlan::Item &it : sh.items) {
            const Piece &j = jobs[it.k];
            CvLike::Rgb piece = cropOf(res, QRect(it.x, it.y, it.w, it.h));
            if (it.w != j.w || it.h != j.h)
                piece = QwenPlan::resizeLanczos(piece, j.w, j.h);
            saveRgb(piece, j.file);
        }
        log(QStringLiteral("Qwen: %1").arg(label));
    }
    return {};
}

// ---------------------------------------------------------------- Qwen заранее

QString Chapter::warmKey(const QwenSetup &q) const {
    // что загружено в ComfyUI: где он, какая модель, свой ли workflow
    return QStringList{q.server, q.comfyDir, q.settings.unet, q.settings.clip, q.settings.vae,
                       QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(q.exported).toJson(QJsonDocument::Compact), QCryptographicHash::Md5).toHex())}
        .join(QLatin1Char('|'));
}

void Chapter::warmStop(bool quit) {
    if (m_warmCancel)
        m_warmCancel->store(true);
    if (quit && m_warmQuit)
        m_warmQuit->store(true);
    if (m_warm != QLatin1String("ready"))
        setWarm({});
}

void Chapter::warmTick() {
    if (m_warming)
        return;
    const bool on = m_settings && m_settings->value(QStringLiteral("comfy/prewarm"), true).toBool();
    QwenSetup q;
    // не греется: выключено, глава закрыта, идёт работа, ставится Qwen, стирает LaMa, Qwen главе не нужен
    if (!on && !m_warmKey.isEmpty()) {
        // «Загружать Qwen заранее» выключили — загруженный заранее Qwen выгрузить из памяти видеокарты
        m_warmKey.clear();
        const QString url = !qwenSetup().server.isEmpty() ? qwenSetup().server : ComfyServer::runningUrl();
        if (!url.isEmpty() && !m_busy)
            (void)QtConcurrent::run([url] { Comfy::freeMemory(url); });
    }
    if (!on || !isOpen() || m_busy || m_modelRunning || Models::instance()->qwenDownloading() || !(q = qwenSetup()).on || !needsHard()) {
        setWarm({});
        return;
    }
    const QString key = warmKey(q);
    // уже загружен: тот же ComfyUI и та же модель (свой ComfyUI ещё работает; адрес из настроек — отвечает ли, не проверяем)
    if (key == m_warmKey && (!q.server.isEmpty() || !ComfyServer::runningUrl().isEmpty())) {
        setWarm(QStringLiteral("ready"));
        return;
    }
    if (key == m_warmFailKey)
        return;                 // с этой настройкой прогрев уже не вышел — не пробовать каждые 5 с
    m_warming = true;
    m_warmCancel = std::make_shared<std::atomic_bool>(false);
    m_warmQuit = std::make_shared<std::atomic_bool>(false);
    auto cancel = m_warmCancel, quit = m_warmQuit;
    setWarm(!q.server.isEmpty() || !ComfyServer::runningUrl().isEmpty() ? QStringLiteral("warming") : QStringLiteral("starting"));
    QPointer<Chapter> self(this);
    auto post = [self](auto fn) { QMetaObject::invokeMethod(qApp, [self, fn] { if (self) fn(); }, Qt::QueuedConnection); };
    m_warmLive = q.live;
    (void)QtConcurrent::run([q, key, cancel, quit, post, self] {
        QElapsedTimer t;
        t.start();
        // ComfyUI: «Старт» запуск не прерывает (ему этот ComfyUI и нужен) — только закрытие главы
        if (!qwenServer(q, nullptr, quit)) {
            const QString err = q.live->error;
            post([self, key, err, quit] {
                self->m_warming = false;
                self->setWarm({});
                if (!quit->load()) {
                    self->m_warmFailKey = key;
                    qWarning().noquote() << QStringLiteral("Заранее запустить ComfyUI не получилось: %1").arg(err);
                }
            });
            return;
        }
        if (cancel->load()) {
            post([self] { self->m_warming = false; self->setWarm({}); });
            return;
        }
        post([self] { self->setWarm(QStringLiteral("warming")); });
        // крошечная картинка: Qwen загрузит модели, а считать почти нечего
        const QString dir = QDir(q.cache).filePath(QStringLiteral("warm"));
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        QImage img(512, 512, QImage::Format_RGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 6));
            p.drawEllipse(QRectF(60, 60, 392, 392));
        }
        const QString src = QDir(dir).filePath(QStringLiteral("warmup.png"));
        img.save(src);
        Comfy::Job job;
        job.server = q.live->url;
        job.log = q.live->log;
        job.image = src;
        job.work = dir;
        job.settings = q.settings;
        job.settings.resolution = 512;
        job.settings.steps = 2;
        job.exported = q.exported;
        job.cancel = cancel;
        QString err;
        const bool ok = !Comfy::run(job, &err).isEmpty();
        QDir(dir).removeRecursively();
        const qint64 sec = t.elapsed() / 1000;
        post([self, ok, err, key, sec, cancel] {
            self->m_warming = false;
            if (ok) {
                self->m_warmKey = key;
                self->setWarm(QStringLiteral("ready"));
                qInfo().noquote() << QStringLiteral("Qwen прогрет заранее за %1 с — на «Старт» модели уже загружены").arg(sec);
                return;
            }
            self->setWarm({});
            if (!cancel->load()) {
                self->m_warmFailKey = key;
                qWarning().noquote() << QStringLiteral("Прогреть Qwen заранее не получилось: %1").arg(err);
            }
        });
    });
}
