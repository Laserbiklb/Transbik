// ComfyUI и Qwen: установка своего ComfyUI и модели Qwen по этапам — в общей очереди скачиваний (полоса внизу окна).
#include "Models.h"
#include "core/Comfy.h"
#include "core/ComfyServer.h"
#include "core/ComfySetup.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStorageInfo>
#include <QtConcurrent>

namespace {
QString gbText(qint64 b) { return QString::number(b / 1e9, 'f', 1).replace(QLatin1Char('.'), QLatin1Char(',')); }
// для проверок: свой адрес вместо GitHub (файлы всё равно сверяются по размеру и SHA-256)
Download::File devUrl(Download::File f) {
    const QString base = qEnvironmentVariable("TRANSBIK_DEV_GITHUB");
    if (!base.isEmpty() && f.url.startsWith(QLatin1String("https://github.com")))
        f.url = base + f.url.mid(18);
    return f;
}
// 7-Zip: свой (libs\tools\7zr.exe); для проверок на Linux — системный (TRANSBIK_DEV_7Z)
QString sevenZipPath(const QString &libs) {
    const QString dev = qEnvironmentVariable("TRANSBIK_DEV_7Z");
    return dev.isEmpty() ? QDir(libs).filePath(ComfySetup::sevenZip().rel) : dev;
}
}

QString Models::libsDir() const { return QDir(Paths::programDir()).filePath(QStringLiteral("libs")); }

QStringList Models::qwenRoots() const {
    const QString other = m_settings ? m_settings->value(QStringLiteral("comfy/other")).toString() : QString();
    return ComfySetup::legacyModelDirs(other.isEmpty() ? QStringList() : QStringList{other});
}

// «Своя»: главный файл — свой; текстовая модель и VAE — выбранного сейчас набора (их файлы — из списка, чтобы
// докачать недостающее; текстовая модель не из списка — «Стандарта»)
std::optional<ComfySetup::Tier> Models::tierFor(const QString &key) const {
    if (key != QLatin1String("custom")) {
        const ComfySetup::Tier *t = ComfySetup::tier(key);
        return t ? std::optional<ComfySetup::Tier>(*t) : std::nullopt;
    }
    const QString path = m_qTier == key && !m_qCustom.isEmpty() ? m_qCustom
                         : m_settings ? m_settings->value(QStringLiteral("comfy/custom")).toString() : QString();
    if (path.isEmpty())
        return std::nullopt;
    ComfySetup::Tier c;
    c.key = key;
    c.title = QStringLiteral("Своя");
    c.unet = QFileInfo(path).fileName();
    const ComfySetup::Tier *std = ComfySetup::tier(QStringLiteral("std"));
    auto pick = [&](const QString &name, const QString &folder, const QString &def) -> QString {
        for (const ComfySetup::Tier &t : ComfySetup::tiers())
            for (const Download::File &f : t.files)
                if (QFileInfo(f.rel).fileName() == name && f.rel.contains(folder)) {
                    c.files << f;
                    return name;
                }
        for (const Download::File &f : std->files)
            if (QFileInfo(f.rel).fileName() == def)
                c.files << f;
        return def;
    };
    c.clip = pick(qwenFile(QStringLiteral("clip")), QStringLiteral("/text_encoders/"), std->clip);
    c.vae = pick(qwenFile(QStringLiteral("vae")), QStringLiteral("/vae/"), std->vae);
    return c;
}

QString Models::qwenFile(const QString &kind) const {
    const ComfySetup::Tier *std = ComfySetup::tier(QStringLiteral("std"));
    const QString def = kind == QLatin1String("unet") ? std->unet : kind == QLatin1String("clip") ? std->clip : std->vae;
    return m_settings ? m_settings->value(QStringLiteral("comfy/") + kind, def).toString() : def;
}

QVariantMap Models::comfyState() const {
    QVariantMap m;
    const auto inst = ComfyServer::find(m_settings ? m_settings->value(QStringLiteral("comfy/dir")).toString() : QString());
    m[QStringLiteral("installed")] = ComfySetup::installed();
    m[QStringLiteral("found")] = inst.has_value();
    m[QStringLiteral("version")] = ComfySetup::version();
    const QString url = ComfyServer::runningUrl();
    m[QStringLiteral("running")] = !url.isEmpty();
    m[QStringLiteral("port")] = url.section(QLatin1Char(':'), -1);
    m[QStringLiteral("nvidia")] = !m_gpu.name.isEmpty();
    m[QStringLiteral("card")] = m_gpu.name;
    m[QStringLiteral("vramGb")] = qRound(m_gpu.vramMb / 1024.0);
    const ComfySetup::Portable pt = ComfySetup::portable(m_gpu);
    m[QStringLiteral("archiveGb")] = gbText(pt.file.size);
    m[QStringLiteral("diskGb")] = gbText(pt.diskBytes);
    m[QStringLiteral("freeGb")] = qRound64(ComfySetup::freeBytes(Paths::programDir()) / 1e9);
    // диск программы: «D:» (Windows) или корень раздела
    QString drive = QStorageInfo(Paths::programDir()).rootPath();
    if (drive.size() > 1 && drive.endsWith(QLatin1Char('/')))
        drive.chop(1);
    m[QStringLiteral("drive")] = QDir::toNativeSeparators(drive);
    const QString rec = ComfySetup::recommend(m_gpu.vramMb, ComfySetup::ramGb());
    const QString cur = ComfySetup::tierOf(qwenFile(QStringLiteral("unet")), qwenFile(QStringLiteral("clip")), qwenFile(QStringLiteral("vae")));
    m[QStringLiteral("recommended")] = rec;
    m[QStringLiteral("current")] = cur;
    m[QStringLiteral("modelsReady")] = ComfySetup::modelsReady(qwenFile(QStringLiteral("unet")), qwenFile(QStringLiteral("clip")), qwenFile(QStringLiteral("vae")));
    const QStringList roots = qwenRoots();
    QVariantList list;
    const QStringList keep{qwenFile(QStringLiteral("unet")), qwenFile(QStringLiteral("clip")), qwenFile(QStringLiteral("vae"))};
    for (const ComfySetup::Tier &t : ComfySetup::tiers()) {
        qint64 left = 0, removable = 0;      // removable — что «Удалить» освободит (файлы выбранной не удаляются)
        bool legacy = false;
        for (const Download::File &f : t.files) {
            if (QFileInfo(QDir(Paths::modelsDir()).filePath(f.rel)).isFile()) {
                if (!keep.contains(QFileInfo(f.rel).fileName()))
                    removable += f.size;
                continue;
            }
            if (!ComfySetup::findLegacy(roots, f.rel.section(QLatin1Char('/'), 1, 1), QFileInfo(f.rel).fileName()).isEmpty()) {
                legacy = true;
                continue;
            }
            left += f.size;
        }
        list << QVariantMap{{"key", t.key}, {"title", t.title}, {"for", t.forText}, {"vram", t.vram}, {"note", t.note}, {"gb", qRound64(t.bytes() / 1e9)},
                            {"leftGb", qRound64(left / 1e9)}, {"left", double(left)}, {"removable", double(removable)}, {"ready", left == 0 && !legacy}, {"legacy", legacy},
                            {"current", t.key == cur}, {"recommended", t.key == rec},
                            {"downloading", m_kind == Kind::Qwen && m_qTier == t.key}};
    }
    // «Своя»
    if (const auto c = tierFor(QStringLiteral("custom"))) {
        const QString orig = m_settings->value(QStringLiteral("comfy/custom")).toString();
        const QString linked = QDir(Paths::modelsDir()).filePath(QStringLiteral("qwen/diffusion_models/") + c->unet);
        const qint64 size = QFileInfo(linked).isFile() ? QFileInfo(linked).size() : QFileInfo(orig).size();
        qint64 left = 0;
        bool legacy = false;
        for (const Download::File &f : c->files) {
            if (QFileInfo(QDir(Paths::modelsDir()).filePath(f.rel)).isFile())
                continue;
            if (!ComfySetup::findLegacy(roots, f.rel.section(QLatin1Char('/'), 1, 1), QFileInfo(f.rel).fileName()).isEmpty())
                legacy = true;
            else
                left += f.size;
        }
        const bool here = QFileInfo(linked).isFile();
        const bool current = cur.isEmpty() && qwenFile(QStringLiteral("unet")) == c->unet;
        list << QVariantMap{{"key", c->key}, {"title", c->title}, {"for", c->unet}, {"vram", QString()},
                            {"note", QDir::toNativeSeparators(QFileInfo(orig).absolutePath())}, {"gb", qRound64(size / 1e9)},
                            {"leftGb", qRound64(left / 1e9)}, {"left", double(left)}, {"removable", double(here && !current ? size : 0)},
                            {"ready", here && left == 0 && !legacy}, {"legacy", false}, {"current", current}, {"recommended", false},
                            {"downloading", m_kind == Kind::Qwen && m_qTier == c->key}, {"custom", true}};
    }
    m[QStringLiteral("tiers")] = list;
    m[QStringLiteral("legacyDirs")] = roots;
    m[QStringLiteral("other")] = QDir::toNativeSeparators(m_settings ? m_settings->value(QStringLiteral("comfy/other")).toString() : QString());
    m[QStringLiteral("gguf")] = qwenFile(QStringLiteral("unet")).endsWith(QLatin1String(".gguf"), Qt::CaseInsensitive);
    const bool wf = QFileInfo(QDir(Paths::dataDir()).filePath(QStringLiteral("qwen_api.json"))).isFile();
    QString wfName = m_settings ? m_settings->value(QStringLiteral("comfy/workflow_name")).toString() : QString();
    m[QStringLiteral("workflow")] = !wf ? QString() : wfName.isEmpty() ? QStringLiteral("qwen_api.json") : wfName;
    return m;
}

void Models::installQwen(const QString &tier) {
    if (!ComfySetup::tier(tier) || qwenDownloading())
        return;
    m_qTier = tier;
    m_qComfy = true;
    m_qSelect = true;
    enqueue(Kind::Qwen);
    emit comfyChanged();
}

void Models::downloadTier(const QString &tier, bool select) {
    if (tier == QLatin1String("custom")) {
        if (m_settings && select)
            useOwnModel(m_settings->value(QStringLiteral("comfy/custom")).toString());
        return;
    }
    if (!ComfySetup::tier(tier) || qwenDownloading())
        return;
    m_qTier = tier;
    m_qComfy = false;
    m_qSelect = select;
    enqueue(Kind::Qwen);
    emit comfyChanged();
}

void Models::selectTier(const QString &tier) {
    const auto t = tierFor(tier);
    if (!t || !m_settings)
        return;
    m_settings->setValue(QStringLiteral("comfy/unet"), t->unet);
    m_settings->setValue(QStringLiteral("comfy/clip"), t->clip);
    m_settings->setValue(QStringLiteral("comfy/vae"), t->vae);
    emit comfyChanged();
}

QString Models::removeTier(const QString &tier) {
    if (tier == QLatin1String("custom")) {
        const auto c = tierFor(tier);
        if (!c || !m_settings || (m_kind == Kind::Qwen && m_qTier == tier) || qwenFile(QStringLiteral("unet")) == c->unet)
            return {};
        // своя копия (жёсткая ссылка) в models\qwen — удалить; сам файл, который указали, не трогается
        const QString orig = m_settings->value(QStringLiteral("comfy/custom")).toString();
        const QString linked = QDir(Paths::modelsDir()).filePath(QStringLiteral("qwen/diffusion_models/") + c->unet);
        if (QDir::cleanPath(QFileInfo(linked).absoluteFilePath()) != QDir::cleanPath(QFileInfo(orig).absoluteFilePath()))
            QFile::remove(linked);
        m_settings->setValue(QStringLiteral("comfy/custom"), QString());
        emit comfyChanged();
        return QStringLiteral("Своя модель убрана из списка. Сам файл %1 не тронут.").arg(QDir::toNativeSeparators(orig));
    }
    const ComfySetup::Tier *t = ComfySetup::tier(tier);
    if (!t || (m_kind == Kind::Qwen && m_qTier == tier))
        return {};
    // файлы выбранной модели остаются (общий для всех трёх VAE — тоже, если выбранной он нужен)
    const qint64 freed = ComfySetup::removeTier(*t, {qwenFile(QStringLiteral("unet")), qwenFile(QStringLiteral("clip")), qwenFile(QStringLiteral("vae"))});
    emit comfyChanged();
    return QStringLiteral("Модель Qwen «%1» удалена: освобождено %2 ГБ").arg(t->title, gbText(freed));
}

void Models::qwenDone(bool ok, bool stopped, const QString &message) {
    m_qStage = QStage::None;
    m_qTitle.clear();
    m_qCancel.reset();
    if (ok && m_qTier == QLatin1String("custom") && m_settings)
        m_settings->setValue(QStringLiteral("comfy/custom"), m_qCustom);
    if (ok && m_qSelect)
        selectTier(m_qTier);
    m_qCustom.clear();
    if (ok)
        qInfo().noquote() << message;
    else
        qWarning().noquote() << message;
    QList<Kind> dropped;
    if (stopped)
        dropped.swap(m_queue);
    next();
    emit readyChanged();
    emit comfyChanged();
    emit qwenFinished(ok, stopped, message);
    for (Kind k : dropped)
        finishDropped(k, message);
}

void Models::qwenJobDone(bool ok, bool stopped, const QString &error) {
    if (stopped)
        return qwenDone(false, true, QStringLiteral("Скачивание остановлено: %1 из %2 ГБ. Скачанное не пропадёт — продолжится с того же места")
                                         .arg(gbText(m_done), gbText(m_total)));
    if (!ok)
        return qwenDone(false, false, (m_qStage == QStage::Download ? QStringLiteral("ComfyUI не скачался: %1") : QStringLiteral("Модель Qwen не скачалась: %1")).arg(error)
                                          + QStringLiteral(". Скачанное не пропадёт — нажми «Скачать» ещё раз"));
    qwenStep();
}

void Models::qwenStep() {
    const std::optional<ComfySetup::Tier> t = tierFor(m_qTier);
    if (!t)
        return qwenDone(false, false, QStringLiteral("Модель Qwen не найдена"));
    auto next = [this](QStage s) { m_qStage = s; };
    switch (m_qStage) {
    case QStage::None: {
        // место на диске: архив и распакованный ComfyUI (если его нет) и недокачанная модель, с запасом в 1 ГБ
        const bool needComfy = m_qComfy && !ComfySetup::installed();
        const ComfySetup::Portable pt = ComfySetup::portable(m_gpu);
        qint64 need = qint64(1) << 30;
        if (needComfy)
            need += pt.file.size + pt.diskBytes;
        const QStringList roots = qwenRoots();     // что есть у другого ComfyUI, возьмётся жёсткой ссылкой (копию проверит adopt)
        for (const Download::File &f : t->files)
            if (!QFileInfo(QDir(Paths::modelsDir()).filePath(f.rel)).isFile()
                && ComfySetup::findLegacy(roots, f.rel.section(QLatin1Char('/'), 1, 1), QFileInfo(f.rel).fileName()).isEmpty())
                need += f.size;
        const qint64 free = ComfySetup::freeBytes(Paths::programDir());
        if (free < need)
            return qwenDone(false, false, QStringLiteral("На диске свободно %1 ГБ, а нужно около %2 ГБ. Освободи место и попробуй снова.")
                                              .arg(qRound64(free / 1e9)).arg(qRound64(need / 1e9)));
        if (!needComfy) {
            next(QStage::Gguf);
            return qwenStep();
        }
        next(QStage::Download);
        QList<Download::File> files;
        if (qEnvironmentVariableIsEmpty("TRANSBIK_DEV_7Z"))
            files << devUrl(ComfySetup::sevenZip());
        files << devUrl(pt.file);
        qInfo().noquote() << QStringLiteral("Скачиваю ComfyUI %1 (%2)").arg(QString::fromLatin1(ComfySetup::kVersion), QFileInfo(pt.file.rel).fileName());
        startJob(libsDir(), files, {});
        m_job->start();
        return;
    }
    case QStage::Download: {
        next(QStage::Extract);
        m_qTitle = QStringLiteral("Распаковываю ComfyUI…");
        m_done = 0;
        m_total = 100;
        m_eta.clear();
        emit progressChanged();
        const QString archive = QDir(libsDir()).filePath(ComfySetup::portable(m_gpu).file.rel), seven = sevenZipPath(libsDir());
        auto cancel = m_qCancel;
        auto *watch = new QFutureWatcher<QString>(this);
        connect(watch, &QFutureWatcher<QString>::finished, this, [this, watch, archive] {
            const QString err = watch->result();
            watch->deleteLater();
            if (!err.isEmpty())
                return qwenDone(false, err == QStringLiteral("Остановлено"), err == QStringLiteral("Остановлено") ? QStringLiteral("Распаковка ComfyUI остановлена") : err);
            QFile::remove(archive);          // архив после распаковки не нужен
            qInfo().noquote() << QStringLiteral("ComfyUI распакован: %1").arg(QDir::toNativeSeparators(ComfyServer::ownDir()));
            qwenStep();
        });
        watch->setFuture(QtConcurrent::run([this, seven, archive, cancel] {
            return ComfySetup::extract(seven, archive, [this](int pct) {
                QMetaObject::invokeMethod(this, [this, pct] {
                    m_qTitle = QStringLiteral("Распаковываю ComfyUI · %1%").arg(pct);
                    m_done = pct;
                    emit progressChanged();
                }, Qt::QueuedConnection);
            }, cancel);
        }));
        return;
    }
    case QStage::Extract:
    case QStage::Gguf: {
        // пакет gguf для узла «Лёгкой» модели — ставится сразу, чтобы узел всегда грузился (нужен только «Лёгкой»)
        next(QStage::Adopt);
        const auto inst = ComfyServer::find(m_settings ? m_settings->value(QStringLiteral("comfy/dir")).toString() : QString());
        // проверка на Linux (TRANSBIK_DEV_7Z): Python ComfyUI для Windows здесь не запустить — пакет не ставим
        if (!inst || !qEnvironmentVariableIsEmpty("TRANSBIK_DEV_7Z")) {
            qwenStep();
            return;
        }
        m_qTitle = QStringLiteral("Ставлю пакет gguf для «Лёгкой» модели…");
        m_done = m_total = 0;
        emit progressChanged();
        auto *watch = new QFutureWatcher<QString>(this);
        const bool light = m_qTier == QLatin1String("light");
        connect(watch, &QFutureWatcher<QString>::finished, this, [this, watch, light] {
            const QString err = watch->result();
            watch->deleteLater();
            if (!err.isEmpty()) {
                if (light)
                    return qwenDone(false, false, err);     // без него «Лёгкая» модель не загрузится
                qWarning().noquote() << err;
            }
            qwenStep();
        });
        const QString py = inst->python;
        watch->setFuture(QtConcurrent::run([py] { return ComfySetup::ensureGguf(py); }));
        return;
    }
    case QStage::Adopt: {
        // модели у другого ComfyUI — взять, чтобы не качать заново
        next(QStage::Model);
        const QStringList roots = qwenRoots();
        const QList<Download::File> files = t->files;
        // «Своя»: свой главный файл — в models\qwen (жёсткой ссылкой, другой диск — копией)
        QList<ComfySetup::Copy> own;
        if (t->key == QLatin1String("custom")) {
            const QString dst = QDir(Paths::modelsDir()).filePath(QStringLiteral("qwen/diffusion_models/") + t->unet);
            const QFileInfo src(m_qCustom);
            if (!src.isFile())
                return qwenDone(false, false, QStringLiteral("Файл модели не найден: %1").arg(QDir::toNativeSeparators(m_qCustom)));
            const QFileInfo have(dst);
            if (have.isFile() && have.size() != src.size())
                QFile::remove(dst);          // от прежней своей модели с тем же именем
            if (!QFileInfo(dst).isFile() && QDir::cleanPath(src.absoluteFilePath()) != QDir::cleanPath(QFileInfo(dst).absoluteFilePath()))
                own << ComfySetup::Copy{src.absoluteFilePath(), dst, src.size()};
        }
        auto cancel = m_qCancel;
        m_qTitle.clear();
        auto *watch = new QFutureWatcher<QString>(this);
        connect(watch, &QFutureWatcher<QString>::finished, this, [this, watch] {
            const QString err = watch->result();
            watch->deleteLater();
            m_qTitle.clear();
            if (!err.isEmpty())
                return qwenDone(false, err == QStringLiteral("Остановлено"), err);
            qwenStep();
        });
        watch->setFuture(QtConcurrent::run([this, files, roots, cancel, own] {
            QString err;
            auto progress = [this](qint64 done, qint64 total, const QString &name) {
                QMetaObject::invokeMethod(this, [this, done, total, name] {
                    m_qTitle = QStringLiteral("Копирую модель Qwen %1 · %2 из %3 ГБ").arg(name, gbText(done), gbText(total));
                    m_done = done;
                    m_total = total;
                    emit progressChanged();
                }, Qt::QueuedConnection);
            };
            if (!own.isEmpty() && ComfySetup::linkOrCopy(own, progress, cancel, &err) < own.size())
                return err.isEmpty() ? QStringLiteral("Не получилось взять файл модели") : err;
            const int n = ComfySetup::adopt(files, roots, progress, cancel, &err);
            if (n > 0)
                qInfo().noquote() << QStringLiteral("Модели Qwen взяты у другого ComfyUI: %1").arg(n);
            return err;
        }));
        return;
    }
    case QStage::Model: {
        if (Download::ready(Paths::modelsDir(), t->files))
            return qwenDone(true, false, t->key == QLatin1String("custom") ? QStringLiteral("Своя модель Qwen готова: %1").arg(t->unet)
                                         : m_qComfy ? QStringLiteral("ComfyUI и модель Qwen «%1» готовы").arg(t->title)
                                                    : QStringLiteral("Модель Qwen «%1» скачана").arg(t->title));
        m_qTitle.clear();
        QStringList hosts = Download::defaultHosts();
        const QString dev = qEnvironmentVariable("TRANSBIK_DEV_MODEL_HOSTS");
        if (!dev.isEmpty())
            hosts = dev.split(QLatin1Char(','), Qt::SkipEmptyParts);
        qInfo().noquote() << QStringLiteral("Качаю модель Qwen «%1»").arg(t->title);
        startJob(Paths::modelsDir(), t->files, hosts);
        m_job->start();
        m_qStage = QStage::Model;
        return;
    }
    }
}

void Models::useOwnModel(const QString &file) {
    if (qwenDownloading() || file.isEmpty())
        return;
    const QFileInfo fi(file);
    // модель из списка («Взять» её у другого ComfyUI быстрее) — так и выбрать
    for (const ComfySetup::Tier &t : ComfySetup::tiers())
        if (t.unet == fi.fileName()) {
            if (m_settings)
                m_settings->setValue(QStringLiteral("comfy/other"), fi.absolutePath());
            return downloadTier(t.key, true);
        }
    m_qTier = QStringLiteral("custom");
    m_qCustom = fi.absoluteFilePath();
    m_qComfy = false;
    m_qSelect = true;
    enqueue(Kind::Qwen);
    emit comfyChanged();
}

QString Models::addOtherComfy(const QString &folder) {
    const QStringList dirs = ComfySetup::modelsDirsOf(folder);
    if (dirs.isEmpty())
        return QStringLiteral("В папке %1 нет моделей ComfyUI. Укажи папку ComfyUI или её папку models.").arg(QDir::toNativeSeparators(folder));
    QStringList found;
    for (const ComfySetup::Tier &t : ComfySetup::tiers()) {
        bool any = false;
        for (const Download::File &f : t.files)
            if (QFileInfo(f.rel).fileName() == t.unet
                && !ComfySetup::findLegacy(dirs, f.rel.section(QLatin1Char('/'), 1, 1), QFileInfo(f.rel).fileName()).isEmpty())
                any = true;
        if (any)
            found << QStringLiteral("«%1»").arg(t.title);
    }
    if (found.isEmpty())
        return QStringLiteral("В этом ComfyUI нет моделей Qwen-Image 2.1 из списка. Свою модель можно указать: «Указать свою модель…».");
    if (m_settings)
        m_settings->setValue(QStringLiteral("comfy/other"), QDir(folder).absolutePath());
    emit comfyChanged();
    return QStringLiteral("Нашлись модели: %1 — нажми «Взять»: место на диске не займут.").arg(found.join(QStringLiteral(", ")));
}

QString Models::setWorkflow(const QString &file) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("Файл не открывается: %1").arg(QDir::toNativeSeparators(file));
    const QByteArray json = f.readAll();
    const QString err = Comfy::checkExported(json, nullptr);
    if (!err.isEmpty())
        return err;
    QDir().mkpath(Paths::dataDir());
    QSaveFile out(QDir(Paths::dataDir()).filePath(QStringLiteral("qwen_api.json")));
    if (!out.open(QIODevice::WriteOnly) || out.write(json) != json.size() || !out.commit())
        return QStringLiteral("Не записывается файл data\\qwen_api.json");
    if (m_settings)
        m_settings->setValue(QStringLiteral("comfy/workflow_name"), QFileInfo(file).fileName());
    emit comfyChanged();
    return {};
}

void Models::removeWorkflow() {
    QFile::remove(QDir(Paths::dataDir()).filePath(QStringLiteral("qwen_api.json")));
    if (m_settings)
        m_settings->setValue(QStringLiteral("comfy/workflow_name"), QString());
    emit comfyChanged();
}
