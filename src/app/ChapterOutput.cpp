// Форматы готовых файлов главы: PNG, JPG, WebP, PSD со слоями, предел веса, «Оригинал» скрытым слоем в PSD.
// Хранятся в проекте главы (meta «output»); у новой главы спрашиваются окном «Новая глава» (оно предлагает прошлый
// выбор — умолчания в настройках «Готовые файлы»).
#include "Chapter.h"
#include "App.h"
#include "core/Translation.h"
#include "core/Zip.h"
#include "core/Settings.h"
#include <QDesktopServices>
#include <QDir>
#include <QRegularExpression>
#include "core/FolderScan.h"
#include <QUrl>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QtConcurrent>
#include <QJsonDocument>
#include <QJsonObject>

QVariantMap Chapter::Output::toMap() const {
    return {{"png", png}, {"jpg", jpg}, {"webp", webp}, {"psd", psd}, {"jpgQuality", jpgQuality}, {"webpQuality", webpQuality},
            {"webpLossless", webpLossless}, {"limitOn", limitOn}, {"limitMb", limitMb}, {"psdOriginal", psdOriginal}};
}

Chapter::Output Chapter::Output::fromMap(const QVariantMap &m) { return fromMap(m, Output()); }

Chapter::Output Chapter::Output::fromMap(const QVariantMap &m, const Output &base) {
    Output o = base;
    auto b = [&m](const char *k, bool &v) { if (m.contains(QLatin1String(k))) v = m.value(QLatin1String(k)).toBool(); };
    b("png", o.png);
    b("jpg", o.jpg);
    b("webp", o.webp);
    b("psd", o.psd);
    b("webpLossless", o.webpLossless);
    b("limitOn", o.limitOn);
    b("psdOriginal", o.psdOriginal);
    if (m.contains(QStringLiteral("jpgQuality")))
        o.jpgQuality = qBound(1, m.value(QStringLiteral("jpgQuality")).toInt(), 100);
    if (m.contains(QStringLiteral("webpQuality")))
        o.webpQuality = qBound(1, m.value(QStringLiteral("webpQuality")).toInt(), 100);
    if (m.contains(QStringLiteral("limitMb")))
        o.limitMb = qBound(0.1, m.value(QStringLiteral("limitMb")).toDouble(), 500.0);
    if (!o.png && !o.jpg && !o.webp && !o.psd)
        o.png = true;                       // без формата «Готово» было бы пустым
    return o;
}

QList<Export::Options> Chapter::Output::formats() const {
    const qint64 max = limitOn ? qint64(limitMb * 1024 * 1024) : 0;
    QList<Export::Options> out;
    if (png)
        out << Export::Options{Export::Format::Png, 90, false, max};
    if (jpg)
        out << Export::Options{Export::Format::Jpg, jpgQuality, false, max};
    if (webp)
        out << Export::Options{Export::Format::Webp, webpQuality, webpLossless, max};
    return out;
}

Chapter::Output Chapter::outputDefaults(Settings *s) {
    Output o;
    if (!s)
        return o;
    QVariantMap m;
    for (const char *k : {"png", "jpg", "webp", "psd", "jpgQuality", "webpQuality", "webpLossless", "limitOn", "limitMb", "psdOriginal"}) {
        const QString key = QStringLiteral("output/") + QLatin1String(k);
        const QVariant v = s->value(key);
        if (v.isValid())
            m.insert(QLatin1String(k), v);
    }
    return Output::fromMap(m);
}

Chapter::Output Chapter::output() const {
    const Output def = outputDefaults(m_settings);
    if (!isOpen())
        return def;
    const QString json = m_project.meta(QStringLiteral("output")).toString();
    if (json.isEmpty())
        return def;
    return Output::fromMap(QJsonDocument::fromJson(json.toUtf8()).object().toVariantMap(), def);
}

void Chapter::setOutput(const QVariantMap &m, bool remember) {
    const Output o = Output::fromMap(m, output());
    if (isOpen())
        m_project.setMeta(QStringLiteral("output"), QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(o.toMap())).toJson(QJsonDocument::Compact)));
    if (remember && m_settings) {
        const QVariantMap map = o.toMap();
        for (auto it = map.cbegin(); it != map.cend(); ++it)
            m_settings->setValue(QStringLiteral("output/") + it.key(), it.value());
    }
    m_askFormats = false;
    emit outputChanged();
    emit resultChanged();          // число страниц на «Релиз»
}

QStringList Chapter::readyFiles() const {
    return isOpen() ? QDir(readyDir()).entryList(QDir::Files, QDir::Name) : QStringList();
}

// Сколько страниц пострадает от предела веса. Считается по оригиналам страниц (готовые от них почти не отличаются
// весом), каждая страница — на своём ядре; посчитанное запоминается (страница и настройки формата), так что
// щёлкать галочки можно без ожидания.
struct Chapter::LimitCache {
    QMutex mu;
    QHash<QString, int> loss;           // «файл|размер|время|формат» → 0 без потерь, 1 немного, 2 заметно
};

void Chapter::estimateLimit(const QVariantMap &m) {
    const quint64 job = ++m_limitJob;
    const Output o = Output::fromMap(m, output());
    const QList<Export::Options> formats = o.formats();
    if (!isOpen() || !o.limitOn || formats.isEmpty()) {
        emit limitEstimated({{"total", int(m_pages.size())}, {"slight", 0}, {"strong", 0}, {"off", true}});
        return;
    }
    if (!m_limitCache)
        m_limitCache = std::make_shared<LimitCache>();
    auto cache = m_limitCache;
    const QStringList pages = m_pages;
    QPointer<Chapter> self(this);
    (void)QtConcurrent::run([=] {
        auto level = [&](const QString &path) {
            const QFileInfo fi(path);
            const QString base = QStringLiteral("%1|%2|%3|").arg(fi.absoluteFilePath()).arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
            int worst = 0;
            QImage img;
            for (const Export::Options &f : formats) {
                const QString key = base + QStringLiteral("%1,%2,%3,%4").arg(int(f.format)).arg(f.quality).arg(f.lossless).arg(f.maxBytes);
                int l = -1;
                {
                    QMutexLocker lock(&cache->mu);
                    l = cache->loss.value(key, -1);
                }
                if (l < 0) {
                    if (img.isNull()) {
                        QImageReader r(path);
                        r.setAutoTransform(false);
                        img = r.read();
                    }
                    const Export::Result res = Export::encode(img, f);
                    l = !res.ok ? 0 : (!res.fits || res.loss == Export::Loss::Strong) ? 2 : res.loss == Export::Loss::Slight ? 1 : 0;
                    QMutexLocker lock(&cache->mu);
                    cache->loss.insert(key, l);
                }
                worst = qMax(worst, l);
            }
            return worst;
        };
        const QList<int> levels = QtConcurrent::blockingMapped(pages, std::function<int(const QString &)>(level));
        int slight = 0, strong = 0;
        for (int l : levels) {
            if (l == 2)
                ++strong;
            else if (l == 1)
                ++slight;
        }
        const QVariantMap r{{"total", int(pages.size())}, {"slight", slight}, {"strong", strong}, {"off", false}};
        QMetaObject::invokeMethod(qApp, [self, job, r] { if (self && self->m_limitJob == job) emit self->limitEstimated(r); }, Qt::QueuedConnection);
    });
}

void Chapter::openReadyDir() const {
    if (!isOpen())
        return;
    QDir().mkpath(readyDir());
    if (App::instance()->devAction().isEmpty())     // проверки окно Проводника не открывают
        QDesktopServices::openUrl(QUrl::fromLocalFile(readyDir()));
}

// ---------------------------------------------------------------- «Собрать zip»

QStringList Chapter::zipFormats() const {
    const Output o = output();
    QStringList out;
    if (o.png)
        out << QStringLiteral("png");
    if (o.jpg)
        out << QStringLiteral("jpg");
    if (o.webp)
        out << QStringLiteral("webp");
    if (o.psd)
        out << QStringLiteral("psd");
    return out;
}

QString Chapter::releaseAndZip(const QString &ext) {
    const QString err = release();
    if (err == QStringLiteral("Готовые файлы уже записаны"))
        return buildZip(ext);
    if (err.isEmpty())
        m_zipAfter = ext;
    return err;
}

QString Chapter::buildZip(const QString &ext) {
    if (!isOpen())
        return QStringLiteral("Глава не открыта");
    if (m_busy || m_modelRunning)
        return QStringLiteral("Подожди, пока закончится текущая работа");
    // страницы по порядку главы — из записанного программой в «Готово» (имена 1, 2, 3…)
    QHash<QString, QString> byPid;
    for (const Project::Exported &e : m_project.exported())
        if (e.ext == ext)
            byPid.insert(e.pid, e.file);
    QList<Zip::Entry> entries;
    const QDir dir(readyDir());
    for (const QString &pid : m_pids) {
        const QString f = byPid.value(pid);
        if (!f.isEmpty() && QFileInfo::exists(dir.filePath(f)))
            entries << Zip::Entry{dir.filePath(f), f};
    }
    const QString up = ext.toUpper();
    if (entries.isEmpty())
        return QStringLiteral("В «Готово» нет страниц %1 — сначала «Релиз»").arg(up);
    // имя — как у главы; включено несколько форматов — с форматом, чтобы zip разных форматов не затирали друг друга
    QString base = m_name;
    static const QRegularExpression bad(QStringLiteral(R"([\\/:*?"<>|])"));
    base.replace(bad, QStringLiteral("_"));
    const QString name = base + (zipFormats().size() > 1 ? QStringLiteral(" (%1)").arg(up) : QString()) + QStringLiteral(".zip");
    const QString path = dir.filePath(name);
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 job = ++m_job;
    m_busyKind = QStringLiteral("zip");
    setBusy(true, QStringLiteral("Собираю zip…"));
    auto cancel = m_cancel;
    const int pages = int(entries.size());
    auto post = [this, job](auto fn) { QMetaObject::invokeMethod(this, [this, job, fn] { if (job == m_job) fn(); }, Qt::QueuedConnection); };
    (void)QtConcurrent::run([=] {
        const QString err = Zip::write(path, entries, [=](qint64 done, qint64 total) {
            post([=] {
                m_busyDone = int(done >> 20);
                m_busyTotal = int(total >> 20);
                emit busyChanged();
            });
        }, cancel);
        const qint64 bytes = QFileInfo(path).size();
        post([=] {
            setBusy(false);
            const bool ok = err.isEmpty();
            const QString text = ok ? QStringLiteral("Собран «%1» — %2 стр., %3").arg(name).arg(pages).arg(FolderScan::sizeText(bytes))
                                    : err == QStringLiteral("Остановлено") ? QStringLiteral("Сборка zip остановлена")
                                                                          : QStringLiteral("Zip не собрался: %1").arg(err);
            logRun(text, ok ? QStringLiteral("ok") : QStringLiteral("error"));
            emit zipFinished(ok, text);
        });
    });
    return {};
}
