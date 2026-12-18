#pragma once
#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;

// Скачивание моделей в папку программы.
// Версия каждого файла закреплена (коммит на Hugging Face), после скачивания проверяются размер и SHA-256 —
// программа работает ровно с теми моделями, на которых сверялась со старым Transbik.
// Недокачанный файл лежит рядом как «имя.part»: следующая загрузка продолжает с того же места.
// Основной сайт недоступен или связь оборвалась — следующий адрес (зеркало).
namespace Download {

struct File {
    QString rel;       // путь в папке моделей: "ppocrv6/inference.onnx"
    QString repo;      // "PaddlePaddle/PP-OCRv6_medium_rec_onnx"
    QString rev;       // коммит
    QString name;      // имя файла в хранилище
    qint64 size = 0;
    QByteArray sha256; // в шестнадцатеричном виде
    QString url;       // полный адрес (PyPI); пусто — адрес на Hugging Face из repo, rev и name
};

// Поиск и распознавание текста (~245 МБ): детектор текста и облачков + распознавание PP-OCRv6
QList<File> findModels();
// Только распознавание (перечитать рамку): файлы PP-OCRv6
QList<File> readModels();
// Умная заливка LaMa (~208 МБ): Carve/LaMa-ONNX, lama_fp32.onnx — та же модель, что у старого Transbik
QList<File> lamaModels();
// «По объекту» SAM 2.1 tiny (~156 МБ): onnx-community/sam2.1-hiera-tiny-ONNX — кодировщик картинки и декодер маски
QList<File> samModels();
// Файлы, которых нет в папке или у которых не тот размер
QList<File> missing(const QString &dir, const QList<File> &files);
inline bool ready(const QString &dir, const QList<File> &files) { return missing(dir, files).isEmpty(); }
qint64 totalSize(const QList<File> &files);
QStringList defaultHosts();   // Hugging Face, потом зеркало

class Job : public QObject {
    Q_OBJECT
public:
    Job(const QString &dir, const QList<File> &files, const QStringList &hosts = defaultHosts(), QObject *parent = nullptr);
    ~Job() override;
    void start();
    void stop();               // прервать; недокачанное остаётся
    qint64 done() const { return m_done; }
    qint64 total() const { return m_total; }
    bool running() const { return m_running; }

signals:
    void progress(qint64 done, qint64 total);
    // ok — все файлы на месте и проверены; stopped — прервали; иначе error — что не так (по-русски)
    void finished(bool ok, bool stopped, const QString &error);

private:
    void nextFile();
    void request();
    void onReadyRead();
    void onFinished();
    void fail(const QString &error);
    void verify();
    QString m_dir;
    QList<File> m_files;
    QStringList m_hosts;
    QNetworkAccessManager *m_net = nullptr;
    QPointer<QNetworkReply> m_reply;
    QFile m_part;
    int m_index = -1, m_host = 0;
    bool m_running = false, m_stopping = false, m_retriedHash = false, m_firstChunk = true;
    qint64 m_done = 0, m_total = 0, m_doneBefore = 0; // m_doneBefore — готовые файлы до текущего
    QString m_firstError;      // ошибка основного сайта понятнее, чем ошибка зеркала
};

} // namespace Download
