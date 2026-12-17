#pragma once
#include "core/Cuda.h"
#include "core/Download.h"
#include <QFutureWatcher>
#include <atomic>
#include <memory>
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
    Q_PROPERTY(QString cudaGb READ cudaGb CONSTANT)                        // вес дополнения CUDA: «1,3»
    Q_PROPERTY(QString gpuName READ gpuName NOTIFY gpuChanged)             // видеокарта NVIDIA (пусто — нет)
    Q_PROPERTY(bool cudaDownloading READ cudaDownloading NOTIFY stateChanged) // качается (или распаковывается) дополнение CUDA
public:
    static Models *instance();
    static Models *create(QQmlEngine *, QJSEngine *);
    void init(Settings *settings);

    bool findReady() const;
    bool downloading() const { return m_job != nullptr || m_unpacking; }
    QString title() const;
    double part() const { return m_total > 0 ? double(m_done) / double(m_total) : 0; }
    QString eta() const { return m_eta; }
    bool autoDownload() const;
    void setAutoDownload(bool on);
    int findMb() const;

    Q_INVOKABLE void downloadFind();   // скачать недостающие модели поиска (если уже качаются — ничего)
    Q_INVOKABLE void stop();

    // ---- Дополнение CUDA ----
    QString cudaGb() const;
    QString gpuName() const { return m_gpu.name; }
    bool cudaDownloading() const { return m_cuda; }
    // Предложить дополнение перед поиском: NVIDIA с подходящим драйвером, дополнения нет, окно ещё не показывали
    // и ONNX Runtime ещё не загружен (после загрузки сменить сборку нельзя до перезапуска)
    bool offerCuda() const;
    Q_INVOKABLE void cudaOffered();    // окно показано (любой ответ): больше не показывать
    Q_INVOKABLE void downloadCuda();   // скачать и распаковать; потом поиск пойдёт на CUDA
    // При запуске: дополнение есть и не отказывало два запуска подряд — грузить ONNX Runtime с CUDA
    void useCudaIfInstalled();
    // После работы нейросетей: CUDA не заработала — сказать один раз за запуск (пусто — нечего сказать),
    // заработала — счёт отказов с нуля
    QString cudaNote();

signals:
    void readyChanged();
    void stateChanged();
    void progressChanged();
    void autoDownloadChanged();
    // ok — всё на месте; stopped — «Стоп»; message — что сказать внизу окна
    void finished(bool ok, bool stopped, const QString &message);
    void cudaFinished(bool ok, bool stopped, const QString &message);   // то же для дополнения CUDA
    void gpuChanged();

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
    void startJob(const QString &dir, const QList<Download::File> &files, const QStringList &hosts);
    void cudaDownloaded(bool ok, bool stopped, const QString &error);
    bool m_cuda = false;            // качается дополнение CUDA (иначе — модели)
    bool m_unpacking = false;       // идёт распаковка
    std::shared_ptr<std::atomic_bool> m_unpackStop;
    Cuda::Gpu m_gpu;
    bool m_cudaNoted = false;       // «не заработало» уже сказано в этом запуске
};
