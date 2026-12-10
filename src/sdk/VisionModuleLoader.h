#pragma once

#include "sdk/VisionModule.h"

#include "core/vision/ModelStore.h"

#include <QString>
#include <QStringList>

#include <memory>

namespace mole {

/// Finding and loading `mole-vision.so`, which runs the models that read text in
/// images and describe them. Follows parquetModule line for line: loaded once per
/// process, the first time anything asks, never unloaded; a module that cannot be
/// loaded says why once, in the session log and in `mole --plugins`, never in a
/// dialog, and from then on vision is simply unavailable. See ADR-0111.
namespace visionModule {

    struct State
    {
        bool loaded = false;
        /// The file that was loaded, or the one that was tried and refused.
        QString path;
        /// The ONNX Runtime version the module carries, when it loaded.
        QString runtimeVersion;
        /// Why it is not loaded, in words. Empty when it is.
        QString reason;
        MoleVisionModuleOpenFn open = nullptr;
    };

    /// The module this process uses, loaded on first call. Thread-safe.
    const State& current();
    /// Whether vision is available in this build, on this machine.
    bool isAvailable();

    /// Where the module is looked for: `MOLE_VISION_MODULE` when set (a file, and
    /// nothing else is tried, which is how a test makes it absent), then
    /// `modules/` beside the executable and one level up, then
    /// `<prefix>/lib/mole/modules` and `lib64` beside the installed binary.
    QStringList candidates();
    /// What current() does, given the list. For a test.
    State loadFrom(const QStringList& candidates);
    /// What the dynamic loader said, as a reason somebody can act on.
    QString explainLoadFailure(const QString& loaderMessage);

    /// One line for `mole --plugins`.
    QString diagnosticLine();

    /// The intra-op thread count a session gets unless asked otherwise: half the
    /// cores, at least one and at most four. The window never waits on a model,
    /// and a scan that took every core would make it wait on everything else.
    int defaultThreads();

    /// Opens `model` for use, or answers null with a reason: no module, a family
    /// the module does not implement, files it cannot load.
    std::unique_ptr<VisionSession> open(const InstalledModel& model, int threads, QString* errorOut);

} // namespace visionModule

} // namespace mole
