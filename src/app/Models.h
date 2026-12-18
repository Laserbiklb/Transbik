#pragma once
#include "core/Cuda.h"
#include "core/Download.h"
#include <QFutureWatcher>
#include <atomic>
#include <memory>
#include <QElapsedTimer>
#include <QObject>
#include "core/ComfySetup.h"
#include <optional>
#include <QQmlEngine>

class Settings;

// Модели программы: есть ли они и скачивание (по одному, остальные ждут в очереди; работать можно дальше).
// Ход — в полосе внизу окна; «Стоп» прерывает скачивание и очередь, скачанное не пропадает.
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
    Q_PROPERTY(bool lamaReady READ lamaReady NOTIFY readyChanged)          // умная заливка LaMa на месте
    Q_PROPERTY(bool lamaDownloading READ lamaDownloading NOTIFY stateChanged) // LaMa качается или ждёт в очереди
    Q_PROPERTY(int lamaMb READ lamaMb CONSTANT)                            // вес LaMa, МБ (~208)
    Q_PROPERTY(bool samReady READ samReady NOTIFY readyChanged)            // «По объекту» SAM на месте
    Q_PROPERTY(bool samDownloading READ samDownloading NOTIFY stateChanged)
    Q_PROPERTY(int samMb READ samMb CONSTANT)                              // вес SAM, МБ (~156)
    // ComfyUI и Qwen: свой ComfyUI, видеокарта, три модели Qwen (вес, сколько докачать, выбрана, советую)
    Q_PROPERTY(QVariantMap comfy READ comfyState NOTIFY comfyChanged)
    Q_PROPERTY(bool qwenDownloading READ qwenDownloading NOTIFY stateChanged)   // ставится ComfyUI или качается модель Qwen
public:
    static Models *instance();
    static Models *create(QQmlEngine *, QJSEngine *);
    void init(Settings *settings);

    bool findReady() const;
    bool downloading() const { return m_job != nullptr || m_unpacking || !m_queue.isEmpty(); }
    QString title() const;
    double part() const { return m_total > 0 ? double(m_done) / double(m_total) : 0; }
    QString eta() const { return m_eta; }
    bool autoDownload() const;
    void setAutoDownload(bool on);
    int findMb() const;

    Q_INVOKABLE void downloadFind();   // скачать недостающие модели поиска (если уже качаются — ничего)
    Q_INVOKABLE void stop();           // прервать скачивание и очередь

    // ---- Умная заливка LaMa и «По объекту» SAM ----
    bool lamaReady() const;
    bool lamaDownloading() const { return m_kind == Kind::Lama || m_queue.contains(Kind::Lama); }
    int lamaMb() const;
    Q_INVOKABLE void downloadLama();   // скачать (занято другим скачиванием — встанет в очередь)
    bool samReady() const;
    bool samDownloading() const { return m_kind == Kind::Sam || m_queue.contains(Kind::Sam); }
    int samMb() const;
    Q_INVOKABLE void downloadSam();

    // ---- ComfyUI и Qwen (ModelsQwen.cpp) ----
    QVariantMap comfyState() const;
    bool qwenDownloading() const { return m_kind == Kind::Qwen || m_queue.contains(Kind::Qwen); }
    // Поставить свой ComfyUI (если его нет) и модель Qwen tier (light | std | max), потом выбрать её
    Q_INVOKABLE void installQwen(const QString &tier);
    // Докачать модель Qwen (ComfyUI не трогать); select — потом выбрать её
    Q_INVOKABLE void downloadTier(const QString &tier, bool select = false);
    Q_INVOKABLE void selectTier(const QString &tier);
    Q_INVOKABLE QString removeTier(const QString &tier);   // удалить файлы (кроме нужных выбранной) — «освобождено N ГБ»
    Q_INVOKABLE void refreshComfy() { emit comfyChanged(); }
    // «Своя» модель: свой главный файл (.safetensors или .gguf); текстовая модель и VAE — от выбранного набора.
    // Файл берётся в models\qwen жёсткой ссылкой (другой диск — копией), недостающее докачивается, потом выбирается
    Q_INVOKABLE void useOwnModel(const QString &file);
    // «Взять модели у другого ComfyUI…»: запомнить папку; что там нашлось — «Нашлась модель …» / что не так
    Q_INVOKABLE QString addOtherComfy(const QString &folder);
    // Свой workflow (Export API из ComfyUI): проверить и положить в data\qwen_api.json; пусто — взят, иначе что не так
    Q_INVOKABLE QString setWorkflow(const QString &file);
    Q_INVOKABLE void removeWorkflow();
    // Выбранная модель Qwen: имена файлов для графа (по умолчанию — «Стандарт»)
    QString qwenFile(const QString &kind) const;           // unet | clip | vae

    // ---- Дополнение CUDA ----
    QString cudaGb() const;
    QString gpuName() const { return m_gpu.name; }
    bool hasNvidia() const { return !m_gpu.name.isEmpty(); }
    bool cudaDownloading() const { return m_kind == Kind::Cuda || m_queue.contains(Kind::Cuda); }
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
    void lamaFinished(bool ok, bool stopped, const QString &message);   // то же для LaMa
    void samFinished(bool ok, bool stopped, const QString &message);    // то же для SAM
    void qwenFinished(bool ok, bool stopped, const QString &message);   // ComfyUI и модель Qwen
    void comfyChanged();
    void cudaFinished(bool ok, bool stopped, const QString &message);   // то же для дополнения CUDA
    void gpuChanged();

private:
    explicit Models(QObject *parent = nullptr);
    enum class Kind { None, Find, Lama, Sam, Cuda, Qwen };
    // установка Qwen по этапам: скачать 7-Zip и ComfyUI → распаковать → пакет gguf → взять модели у другого ComfyUI →
    // докачать модель → выбрать
    enum class QStage { None, Download, Extract, Gguf, Adopt, Model };
    QStage m_qStage = QStage::None;
    QString m_qTier;                // какую модель (custom — «Своя»)
    QString m_qCustom;              // «Своя»: путь к файлу
    bool m_qComfy = false;          // ставить и ComfyUI
    bool m_qSelect = false;         // потом выбрать модель
    QString m_qTitle;               // что делается сейчас (для полосы внизу), если не скачивание
    std::shared_ptr<std::atomic_bool> m_qCancel;
    void qwenStep();                // следующий этап
    void qwenDone(bool ok, bool stopped, const QString &message);
    void qwenJobDone(bool ok, bool stopped, const QString &error);
    QString libsDir() const;
    QStringList qwenRoots() const;  // папки models других ComfyUI: указанной в настройках и найденных
    std::optional<ComfySetup::Tier> tierFor(const QString &key) const;   // light | std | max | custom
    Kind m_kind = Kind::None;       // что качается сейчас
    QList<Kind> m_queue;            // что ждёт очереди
    void enqueue(Kind kind);
    void startKind(Kind kind);
    void next();                    // следующее из очереди
    void finishDropped(Kind kind, const QString &msg);   // снятое с очереди: «остановлено»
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
    bool m_unpacking = false;       // идёт распаковка
    std::shared_ptr<std::atomic_bool> m_unpackStop;
    Cuda::Gpu m_gpu;
    bool m_cudaNoted = false;       // «не заработало» уже сказано в этом запуске
};
