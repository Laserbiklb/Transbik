#pragma once
#include "core/Download.h"
#include <QElapsedTimer>
#include <QObject>
#include <QQmlEngine>

class Settings;

// Модели программы: есть ли они и скачивание (одно на всю программу, работать можно дальше).
// Ход — в полосе внизу окна; «Стоп» прерывает, скачанное не пропадает.
class Models : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool findReady READ findReady NOTIFY readyChanged)          // поиск и распознавание текста на месте
    Q_PROPERTY(bool downloading READ downloading NOTIFY stateChanged)
    Q_PROPERTY(QString title READ title NOTIFY progressChanged)            // «Скачиваю модели поиска текста · 120 из 245 МБ»
    Q_PROPERTY(double part READ part NOTIFY progressChanged)               // 0…1
    Q_PROPERTY(QString eta READ eta NOTIFY progressChanged)                // «осталось ≈ 1 мин»
    Q_PROPERTY(bool autoDownload READ autoDownload WRITE setAutoDownload NOTIFY autoDownloadChanged) // «Больше не спрашивать»
    Q_PROPERTY(int findMb READ findMb CONSTANT)                            // вес моделей поиска, МБ (~245)
public:
    static Models *instance();
    static Models *create(QQmlEngine *, QJSEngine *);
    void init(Settings *settings);

    bool findReady() const;
    bool downloading() const { return m_job != nullptr; }
    QString title() const;
    double part() const { return m_total > 0 ? double(m_done) / double(m_total) : 0; }
    QString eta() const { return m_eta; }
    bool autoDownload() const;
    void setAutoDownload(bool on);
    int findMb() const;

    Q_INVOKABLE void downloadFind();   // скачать недостающие модели поиска (если уже качаются — ничего)
    Q_INVOKABLE void stop();

signals:
    void readyChanged();
    void stateChanged();
    void progressChanged();
    void autoDownloadChanged();
    // ok — всё на месте; stopped — «Стоп»; message — что сказать внизу окна
    void finished(bool ok, bool stopped, const QString &message);

private:
    explicit Models(QObject *parent = nullptr);
    Settings *m_settings = nullptr;
    Download::Job *m_job = nullptr;
    qint64 m_done = 0, m_total = 0;
    // скорость — по последним секундам, чтобы «осталось» не прыгало
    QElapsedTimer m_clock;
    qint64 m_lastMs = 0, m_lastDone = 0;
    double m_speed = 0;     // байт в секунду
    QString m_eta;
};
