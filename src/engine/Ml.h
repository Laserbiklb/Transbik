#pragma once
#include <QString>
#include <cstdint>
#include <memory>
#include <vector>

// Запуск нейросетей (ONNX Runtime). С дополнением CUDA модель сразу считает на видеокарте NVIDIA (ошибка — процессор).
// Без него где считать модель решает сама, как в старом Transbik:
// есть видеокарта (DirectML на Windows) — первые запуски идут поочерёдно на видеокарте и процессоре (по 4, первый
// у каждого не считается), потом остаётся тот, кто быстрее на единицу размера входа; ошибка на видеокарте — дальше
// только процессор. Выбор помнится, пока модель загружена.
namespace Ml {

// Число с плавающей точкой (float32) или целое (int64) — всё, что нужно нашим моделям
struct Tensor {
    std::vector<int64_t> shape;
    std::vector<float> f;
    std::vector<int64_t> i;
    bool isInt = false;
    size_t count() const;
    static Tensor floats(std::vector<int64_t> shape);
    static Tensor ints(std::vector<int64_t> shape, std::vector<int64_t> values);
};

enum class Device { Auto, Cpu, Gpu };

class Model {
public:
    // name — как модель называется в журнале («Поиск текста»)
    Model(const QString &path, const QString &name, Device device = Device::Auto);
    ~Model();
    bool ok() const;
    QString error() const;
    QStringList inputNames() const;
    QStringList outputNames() const;
    // Запуск: входы по порядку inputNames(); выходы — все, по порядку outputNames(). Пусто — ошибка (см. error()).
    std::vector<Tensor> run(const std::vector<Tensor> &inputs);
    // Где считает сейчас: "процессор", "видеокарта" или пусто, пока выбирает
    QString deviceName() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// ---- Какой ONNX Runtime загружен ----
// ONNX Runtime подгружается при первом обращении к нейросетям (не при запуске программы). Если до этого задана папка
// дополнения CUDA, сначала грузятся его библиотеки NVIDIA и его onnxruntime.dll (сборка с CUDA), иначе — обычный
// (DirectML). Две сборки в одной программе не уживаются: выбор действует до закрытия программы.
void setCudaDir(const QString &dir);   // пусто — без CUDA; после загрузки ничего не меняет
bool runtimeLoaded();                  // ONNX Runtime уже загружен (выбор сделан)
bool cudaRuntime();                    // загружена сборка с CUDA
// Что не так с CUDA в этом запуске: не загрузилась или не заработала (тогда считает процессор). Пусто — всё хорошо.
QString cudaProblem();

// Есть ли у этой сборки видеокарта для нейросетей (CUDA с дополнением, иначе DirectML на Windows)
bool gpuAvailable();
// Версия ONNX Runtime — для журнала
QString runtimeVersion();
// Что умеет эта сборка: собрана ли с DirectML и какие способы счёта видит ONNX Runtime (для журнала)
QString runtimeInfo();

}
