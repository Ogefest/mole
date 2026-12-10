#pragma once

#include <QString>

#include <memory>
#include <string>
#include <vector>

#include <onnxruntime_cxx_api.h>

namespace mole::vision {

/// One ONNX graph loaded for inference: the only place in the module that holds
/// an ONNX Runtime type, so the families above it deal in vectors and shapes.
class OrtModel
{
public:
    /// A tensor coming back: its values and its shape.
    struct Output
    {
        std::vector<float> values;
        std::vector<int64_t> shape;
    };

    /// Loads `path` with `threads` intra-op threads. False with a reason when it
    /// cannot be loaded.
    bool load(const QString& path, int threads, QString* errorOut);
    ~OrtModel();

    /// Runs the graph's first input on float `data` of `shape`, answering the
    /// output called `output` -- or the first, when `output` is empty or absent.
    bool run(const std::vector<float>& data, const std::vector<int64_t>& shape, const std::string& output,
        Output* out, QString* errorOut);
    /// The same, for an int64 input: token ids.
    bool run(const std::vector<int64_t>& data, const std::vector<int64_t>& shape, const std::string& output,
        Output* out, QString* errorOut);

private:
    template <typename T>
    bool runTyped(const std::vector<T>& data, const std::vector<int64_t>& shape, const std::string& output,
        Output* out, QString* errorOut);

    std::unique_ptr<Ort::Session> m_session;
    std::string m_input;
    std::vector<std::string> m_outputs;
};

/// The ONNX Runtime version the module was built with.
const char* runtimeVersion();

} // namespace mole::vision
