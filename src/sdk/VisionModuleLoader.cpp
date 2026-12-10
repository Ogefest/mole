#include "sdk/VisionModuleLoader.h"

#include "core/diagnostics/Diagnostics.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QLibraryInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QProcessEnvironment>
#include <QThread>
#include <QVersionNumber>

namespace mole::visionModule {

namespace {

    const QString kFileName = QStringLiteral("mole-vision.so");

    QString qtVersionText(int version)
    {
        return QStringLiteral("%1.%2").arg((version >> 16) & 0xff).arg((version >> 8) & 0xff);
    }

    /// Kept for the life of the process, as parquetModule keeps its: a session
    /// the module made may still be alive at exit.
    void keepForever(QLibrary* library)
    {
        static QMutex mutex;
        static QList<QLibrary*> kept;
        QMutexLocker locker(&mutex);
        kept.append(library);
    }

    State refuse(State state, const QString& reason)
    {
        state.loaded = false;
        state.reason = reason;
        state.open = nullptr;
        return state;
    }

} // namespace

QStringList candidates()
{
    const QString fromEnv = QProcessEnvironment::systemEnvironment().value(QStringLiteral("MOLE_VISION_MODULE"));
    if (!fromEnv.isEmpty())
        return { fromEnv };

    QStringList out;
    const QString appDirPath = QCoreApplication::applicationDirPath();
    if (appDirPath.isEmpty())
        return out;
    const QDir appDir(appDirPath);
    out.append(QDir::cleanPath(appDir.filePath(QStringLiteral("modules/") + kFileName)));
    out.append(QDir::cleanPath(appDir.filePath(QStringLiteral("../modules/") + kFileName)));
    for (const char* libdir : { "lib", "lib64" }) {
        out.append(QDir::cleanPath(
            appDir.filePath(QStringLiteral("../%1/mole/modules/").arg(QLatin1String(libdir)) + kFileName)));
    }
    out.removeDuplicates();
    return out;
}

QString explainLoadFailure(const QString& loaderMessage)
{
    // The runtime is carried beside the module, so this is a damaged install
    // rather than a package somebody could add.
    if (loaderMessage.contains(QStringLiteral("libonnxruntime"))) {
        return QStringLiteral("the ONNX Runtime library that belongs beside it is missing (%1)").arg(loaderMessage);
    }
    if ((loaderMessage.contains(QStringLiteral("not found")) && loaderMessage.contains(QStringLiteral("version")))
        || loaderMessage.contains(QStringLiteral("undefined symbol"))) {
        return QStringLiteral("it was built for a newer system than this one (%1)").arg(loaderMessage);
    }
    if (loaderMessage.contains(QStringLiteral("cannot open shared object file")))
        return QStringLiteral("a library it needs is not installed (%1)").arg(loaderMessage);
    return QStringLiteral("it could not be loaded (%1)").arg(loaderMessage);
}

State loadFrom(const QStringList& candidateList)
{
    State state;
    for (const QString& candidate : candidateList) {
        if (QFileInfo(candidate).isFile()) {
            state.path = candidate;
            break;
        }
    }
    if (state.path.isEmpty()) {
        return refuse(state,
            QStringLiteral("this build has no vision module (looked for %1)")
                .arg(candidateList.isEmpty() ? kFileName : candidateList.join(QStringLiteral(", "))));
    }

    auto* library = new QLibrary(state.path);
    library->setLoadHints(QLibrary::ResolveAllSymbolsHint);
    if (!library->load()) {
        const QString message = library->errorString();
        delete library;
        return refuse(state, explainLoadFailure(message));
    }

    const auto abi = reinterpret_cast<MoleVisionModuleAbiFn>(library->resolve("mole_vision_module_abi"));
    const auto qtVersion
        = reinterpret_cast<MoleVisionModuleQtVersionFn>(library->resolve("mole_vision_module_qt_version"));
    const auto runtime = reinterpret_cast<MoleVisionModuleRuntimeFn>(library->resolve("mole_vision_module_runtime"));
    const auto open = reinterpret_cast<MoleVisionModuleOpenFn>(library->resolve("mole_vision_module_open"));
    if (!abi || !qtVersion || !runtime || !open) {
        library->unload();
        delete library;
        return refuse(state, QStringLiteral("%1 is not a Mole vision module").arg(state.path));
    }
    const int moduleAbi = abi();
    if (moduleAbi != MOLE_VISION_MODULE_ABI) {
        library->unload();
        delete library;
        return refuse(state,
            QStringLiteral("it was built for a different Mole (module interface %1, this Mole speaks %2)")
                .arg(moduleAbi)
                .arg(MOLE_VISION_MODULE_ABI));
    }
    // A module built against a newer Qt is refused even when the loader would
    // take it -- the reason is in parquetModule::loadFrom().
    const QVersionNumber running = QLibraryInfo::version();
    const int runningQt = QT_VERSION_CHECK(running.majorVersion(), running.minorVersion(), 0);
    const int builtQt = qtVersion() & 0xffff00;
    if (builtQt > runningQt) {
        library->unload();
        delete library;
        return refuse(state,
            QStringLiteral("it was built for a newer system than this one (it needs Qt %1 and this system has %2)")
                .arg(qtVersionText(builtQt), qtVersionText(runningQt)));
    }

    state.loaded = true;
    state.runtimeVersion = QString::fromLatin1(runtime());
    state.open = open;
    keepForever(library);
    return state;
}

const State& current()
{
    static const State state = [] {
        State loaded = loadFrom(candidates());
        // Once, in the session log, and never in a dialog.
        if (loaded.loaded) {
            qCInfo(modelLog, "Vision module loaded from %s (ONNX Runtime %s)", qPrintable(loaded.path),
                qPrintable(loaded.runtimeVersion));
        } else {
            qCInfo(modelLog, "Reading text in images and image search are not available: %s",
                qPrintable(loaded.reason));
        }
        return loaded;
    }();
    return state;
}

bool isAvailable()
{
    return current().loaded;
}

QString diagnosticLine()
{
    const State& state = current();
    if (state.loaded)
        return QStringLiteral("vision: module loaded, ONNX Runtime %1 (%2)").arg(state.runtimeVersion, state.path);
    return QStringLiteral("vision: not available, so text in images and image search cannot be indexed -- %1")
        .arg(state.reason);
}

int defaultThreads()
{
    return qBound(1, QThread::idealThreadCount() / 2, 4);
}

std::unique_ptr<VisionSession> open(const InstalledModel& model, int threads, QString* errorOut)
{
    const State& state = current();
    if (!state.loaded || !state.open) {
        if (errorOut)
            *errorOut = QStringLiteral("Not available in this build: %1").arg(state.reason);
        return {};
    }
    const QJsonObject entry = model.entry.toJson();
    QString error;
    std::unique_ptr<VisionSession> session(state.open(&entry, &model.directory, threads > 0 ? threads : defaultThreads(), &error));
    if (!session && errorOut)
        *errorOut = error;
    return session;
}

} // namespace mole::visionModule
