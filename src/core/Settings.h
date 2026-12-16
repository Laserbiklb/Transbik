#pragma once
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariant>

// Настройки программы (data/settings.json). Всё сохраняется сразу, без кнопки «Сохранить».
// Запись не может испортить файл: сначала пишется копия, потом подменяет старый.
class Settings : public QObject {
    Q_OBJECT
public:
    explicit Settings(const QString &file, QObject *parent = nullptr);
    ~Settings() override;

    // false — файл был повреждён: он сохранён рядом как settings.json.bad, взяты настройки по умолчанию.
    bool load();
    QVariant value(const QString &key, const QVariant &fallback = {}) const;
    void setValue(const QString &key, const QVariant &value);
    bool saveNow();

signals:
    void changed(const QString &key);

private:
    QString m_file;
    QJsonObject m_data;
    QTimer m_timer;
    bool m_dirty = false;
};
