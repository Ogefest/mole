#include "OrtModel.h"

#include <onnxruntime_cxx_api.h>

namespace mole::vision {
namespace {

    /// One environment per process, as ONNX Runtime asks. Errors only: the
    /// runtime's warnings about initialisers an exporter left behind are noise to
    /// anybody reading a session log.
    Ort::Env& environment()
    {
        static Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "mole");
        return env;
    }

} // namespace

const char* runtimeVersion()
{
    return OrtGetApiBase()->GetVersionString();
}

OrtModel::~OrtModel() = default;

bool OrtModel::load(const QString& path, int threads, QString* errorOut)
{
    try {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(threads);
        options.SetInterOpNumThreads(1);
        options.SetLogSeverityLevel(3);
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        m_session = std::make_unique<Ort::Session>(environment(), path.toLocal8Bit().constData(), options);
        Ort::AllocatorWithDefaultOptions allocator;
        if (m_session->GetInputCount() < 1 || m_session->GetOutputCount() < 1) {
            if (errorOut)
                *errorOut = QStringLiteral("%1 has no input or no output").arg(path);
            m_session.reset();
            return false;
        }
        m_input = m_session->GetInputNameAllocated(0, allocator).get();
        m_outputs.clear();
        for (size_t i = 0; i < m_session->GetOutputCount(); ++i)
            m_outputs.emplace_back(m_session->GetOutputNameAllocated(i, allocator).get());
        return true;
    } catch (const Ort::Exception& problem) {
        if (errorOut)
            *errorOut = QStringLiteral("%1 could not be loaded: %2").arg(path, QString::fromUtf8(problem.what()));
        m_session.reset();
        return false;
    }
}

template <typename T>
bool OrtModel::runTyped(const std::vector<T>& data, const std::vector<int64_t>& shape, const std::string& output,
    Output* out, QString* errorOut)
{
    if (!m_session) {
        if (errorOut)
            *errorOut = QStringLiteral("the model is not loaded");
        return false;
    }
    try {
        std::string wanted = m_outputs.front();
        for (const std::string& name : m_outputs) {
            if (name == output)
                wanted = name;
        }
        const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value input = Ort::Value::CreateTensor<T>(
            memory, const_cast<T*>(data.data()), data.size(), shape.data(), shape.size());
        const char* inputName = m_input.c_str();
        const char* outputName = wanted.c_str();
        std::vector<Ort::Value> results
            = m_session->Run(Ort::RunOptions { nullptr }, &inputName, &input, 1, &outputName, 1);
        const Ort::TensorTypeAndShapeInfo info = results.front().GetTensorTypeAndShapeInfo();
        out->shape = info.GetShape();
        const float* values = results.front().GetTensorData<float>();
        out->values.assign(values, values + info.GetElementCount());
        return true;
    } catch (const Ort::Exception& problem) {
        if (errorOut)
            *errorOut = QStringLiteral("the model could not be run: %1").arg(QString::fromUtf8(problem.what()));
        return false;
    }
}

bool OrtModel::run(const std::vector<float>& data, const std::vector<int64_t>& shape, const std::string& output,
    Output* out, QString* errorOut)
{
    return runTyped(data, shape, output, out, errorOut);
}

bool OrtModel::run(const std::vector<int64_t>& data, const std::vector<int64_t>& shape, const std::string& output,
    Output* out, QString* errorOut)
{
    return runTyped(data, shape, output, out, errorOut);
}

} // namespace mole::vision
