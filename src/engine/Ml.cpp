#include "Ml.h"
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QStringList>
#include <onnxruntime_cxx_api.h>
#if defined(TB_DIRECTML)
#include <dml_provider_factory.h>
#endif
#include <numeric>

namespace Ml {

size_t Tensor::count() const {
    size_t n = 1;
    for (int64_t s : shape)
        n *= size_t(qMax<int64_t>(0, s));
    return n;
}

Tensor Tensor::floats(std::vector<int64_t> shape) {
    Tensor t;
    t.shape = std::move(shape);
    t.f.assign(t.count(), 0.0f);
    return t;
}

Tensor Tensor::ints(std::vector<int64_t> shape, std::vector<int64_t> values) {
    Tensor t;
    t.shape = std::move(shape);
    t.i = std::move(values);
    t.isInt = true;
    return t;
}

namespace {
Ort::Env &env() {
    static Ort::Env e(ORT_LOGGING_LEVEL_ERROR, "Transbik");
    return e;
}
#ifdef _WIN32
std::wstring nativePath(const QString &p) { return p.toStdWString(); }
#else
std::string nativePath(const QString &p) { return p.toStdString(); }
#endif
}

bool gpuAvailable() {
#if defined(TB_DIRECTML)
    if (!qEnvironmentVariableIsEmpty("TRANSBIK_CPU"))
        return false;
    for (const std::string &p : Ort::GetAvailableProviders())
        if (p == "DmlExecutionProvider")
            return true;
#endif
    return false;
}

QString runtimeVersion() { return QString::fromStdString(Ort::GetVersionString()); }

QString runtimeInfo() {
    QStringList p;
    for (const std::string &s : Ort::GetAvailableProviders())
        p << QString::fromStdString(s);
#if defined(TB_DIRECTML)
    const QString dml = QStringLiteral("DirectML in build");
#else
    const QString dml = QStringLiteral("no DirectML in build");
#endif
    return QStringLiteral("ONNX Runtime %1, %2, providers: %3").arg(runtimeVersion(), dml, p.join(QStringLiteral(", ")));
}

struct Model::Impl {
    QString path, name, error;
    std::unique_ptr<Ort::Session> cpu, gpu;
    QString mode; // "cpu", "gpu" или пусто (ещё выбирает)
    int calls[2] = {0, 0};
    std::vector<double> times[2];
    QStringList inputs, outputs;

    std::unique_ptr<Ort::Session> open(bool onGpu) {
        Ort::SessionOptions o;
        o.SetLogSeverityLevel(3);
        o.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#if defined(TB_DIRECTML)
        if (onGpu) {
            // DirectML не работает с этими двумя оптимизациями памяти
            o.DisableMemPattern();
            o.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
            Ort::ThrowOnError(OrtGetApiBase()->GetApi(ORT_API_VERSION)->GetExecutionProviderApi("DML", ORT_API_VERSION,
                                                                                                 reinterpret_cast<const void **>(&dmlApi())));
            Ort::ThrowOnError(dmlApi()->SessionOptionsAppendExecutionProvider_DML(o, 0));
        }
#else
        Q_UNUSED(onGpu);
#endif
        return std::make_unique<Ort::Session>(env(), nativePath(path).c_str(), o);
    }
#if defined(TB_DIRECTML)
    static const OrtDmlApi *&dmlApi() {
        static const OrtDmlApi *api = nullptr;
        return api;
    }
#endif
    Ort::Session *session(bool onGpu) {
        auto &s = onGpu ? gpu : cpu;
        if (!s)
            s = open(onGpu);
        return s.get();
    }
};

Model::Model(const QString &path, const QString &name, Device device) : d(std::make_unique<Impl>()) {
    d->path = path;
    d->name = name;
    d->mode = device == Device::Cpu || !gpuAvailable() ? QStringLiteral("cpu") : device == Device::Gpu ? QStringLiteral("gpu") : QString();
    try {
        Ort::Session *s = d->session(d->mode == QLatin1String("gpu"));
        Ort::AllocatorWithDefaultOptions alloc;
        for (size_t i = 0; i < s->GetInputCount(); ++i)
            d->inputs << QString::fromStdString(s->GetInputNameAllocated(i, alloc).get());
        for (size_t i = 0; i < s->GetOutputCount(); ++i)
            d->outputs << QString::fromStdString(s->GetOutputNameAllocated(i, alloc).get());
    } catch (const std::exception &e) {
        d->error = QStringLiteral("Не удалось загрузить модель «%1»: %2").arg(name, QString::fromLocal8Bit(e.what()));
        d->cpu.reset();
        d->gpu.reset();
    }
}

Model::~Model() = default;
bool Model::ok() const { return d->error.isEmpty() && (d->cpu || d->gpu); }
QString Model::error() const { return d->error; }
QStringList Model::inputNames() const { return d->inputs; }
QStringList Model::outputNames() const { return d->outputs; }
QString Model::deviceName() const {
    return d->mode == QLatin1String("cpu") ? QStringLiteral("процессор") : d->mode == QLatin1String("gpu") ? QStringLiteral("видеокарта") : QString();
}

std::vector<Tensor> Model::run(const std::vector<Tensor> &inputs) {
    if (!ok())
        return {};
    constexpr int kTries = 4;
    // где считать этот раз
    bool onGpu;
    if (!d->mode.isEmpty()) {
        onGpu = d->mode == QLatin1String("gpu");
    } else if (d->calls[1] <= kTries) {
        onGpu = true;
    } else if (d->calls[0] <= kTries) {
        onGpu = false;
    } else {
        auto mean = [](const std::vector<double> &v) { return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / double(v.size()); };
        d->mode = mean(d->times[1]) <= mean(d->times[0]) ? QStringLiteral("gpu") : QStringLiteral("cpu");
        // вторая копия модели больше не нужна
        (d->mode == QLatin1String("gpu") ? d->cpu : d->gpu).reset();
        onGpu = d->mode == QLatin1String("gpu");
    }
    double size = 0;
    for (const Tensor &t : inputs)
        size += double(t.count());
    QElapsedTimer timer;
    timer.start();
    std::vector<Tensor> out;
    try {
        Ort::Session *s = d->session(onGpu);
        Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        std::vector<Ort::Value> values;
        std::vector<std::string> inNames, outNames;
        for (int i = 0; i < int(inputs.size()) && i < d->inputs.size(); ++i) {
            const Tensor &t = inputs[size_t(i)];
            inNames.push_back(d->inputs[i].toStdString());
            if (t.isInt)
                values.push_back(Ort::Value::CreateTensor<int64_t>(mem, const_cast<int64_t *>(t.i.data()), t.i.size(), t.shape.data(), t.shape.size()));
            else
                values.push_back(Ort::Value::CreateTensor<float>(mem, const_cast<float *>(t.f.data()), t.f.size(), t.shape.data(), t.shape.size()));
        }
        for (const QString &n : std::as_const(d->outputs))
            outNames.push_back(n.toStdString());
        std::vector<const char *> inPtr, outPtr;
        for (const auto &n : inNames)
            inPtr.push_back(n.c_str());
        for (const auto &n : outNames)
            outPtr.push_back(n.c_str());
        std::vector<Ort::Value> res = s->Run(Ort::RunOptions{nullptr}, inPtr.data(), values.data(), values.size(), outPtr.data(), outPtr.size());
        for (Ort::Value &v : res) {
            Tensor t;
            const auto info = v.GetTensorTypeAndShapeInfo();
            t.shape = info.GetShape();
            const size_t n = info.GetElementCount();
            switch (info.GetElementType()) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
                const float *p = v.GetTensorData<float>();
                t.f.assign(p, p + n);
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
                const int64_t *p = v.GetTensorData<int64_t>();
                t.i.assign(p, p + n);
                t.isInt = true;
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
                const int32_t *p = v.GetTensorData<int32_t>();
                t.i.assign(p, p + n);
                t.isInt = true;
                break;
            }
            default:
                d->error = QStringLiteral("Модель «%1» вернула данные неизвестного вида").arg(d->name);
                return {};
            }
            out.push_back(std::move(t));
        }
    } catch (const std::exception &e) {
        if (onGpu) {
            // видеокарта не справилась — дальше только процессор
            d->mode = QStringLiteral("cpu");
            d->gpu.reset();
            return run(inputs);
        }
        d->error = QStringLiteral("Модель «%1» не справилась: %2").arg(d->name, QString::fromLocal8Bit(e.what()));
        return {};
    }
    const double dt = timer.nsecsElapsed() / 1e9;
    const int k = onGpu ? 1 : 0;
    ++d->calls[k];
    if (d->calls[k] > 1 && d->mode.isEmpty())
        d->times[k].push_back(dt / qMax(1.0, size));
    return out;
}

}
