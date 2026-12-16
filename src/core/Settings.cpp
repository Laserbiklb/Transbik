#include <QDebug>
#include "Settings.h"
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>

Settings::Settings(const QString &file, QObject *parent) : QObject(parent), m_file(file) {
    m_timer.setSingleShot(true);
    m_timer.setInterval(200); // «сразу», но ползунок не пишет файл на каждый пиксель
    connect(&m_timer, &QTimer::timeout, this, &Settings::saveNow);
}

Settings::~Settings() {
    if (m_dirty)
        saveNow();
}

bool Settings::load() {
    QFile f(m_file);
    if (!f.exists())
        return true;
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        QFile::remove(m_file + QStringLiteral(".bad"));
        QFile::copy(m_file, m_file + QStringLiteral(".bad"));
        qWarning().noquote() << "settings.json повреждён — беру настройки по умолчанию, копия в settings.json.bad";
        return false;
    }
    m_data = doc.object();
    return true;
}

QVariant Settings::value(const QString &key, const QVariant &fallback) const {
    const auto it = m_data.constFind(key);
    return it == m_data.constEnd() ? fallback : it->toVariant();
}

void Settings::setValue(const QString &key, const QVariant &value) {
    const QJsonValue v = QJsonValue::fromVariant(value);
    if (v.isNull() && value.isValid() && !value.isNull()) {
        // Такое значение в settings.json не ложится — молча терять нельзя
        qWarning().noquote() << "Настройка не сохранена: значение этого вида нельзя записать —" << key << value.typeName();
        return;
    }
    if (m_data.value(key) == v)
        return;
    m_data.insert(key, v);
    m_dirty = true;
    emit changed(key);
    m_timer.start();
}

bool Settings::saveNow() {
    m_timer.stop();
    QSaveFile f(m_file);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(m_data).toJson()) < 0 || !f.commit()) {
        qWarning().noquote() << "Не удалось записать настройки:" << f.errorString();
        return false;
    }
    m_dirty = false;
    return true;
}
