// The entry points of mole-vision.so. See sdk/VisionModule.h for the boundary and
// ADR-0111 for why the models run in a module at all.

#include "OrtModel.h"
#include "Ppocr.h"
#include "Siglip2.h"

#include "sdk/VisionModule.h"

#include <QJsonObject>

#define MOLE_VISION_EXPORT extern "C" __attribute__((visibility("default")))

MOLE_VISION_EXPORT int mole_vision_module_abi()
{
    return MOLE_VISION_MODULE_ABI;
}

MOLE_VISION_EXPORT int mole_vision_module_qt_version()
{
    return QT_VERSION;
}

MOLE_VISION_EXPORT const char* mole_vision_module_runtime()
{
    return mole::vision::runtimeVersion();
}

MOLE_VISION_EXPORT mole::VisionSession* mole_vision_module_open(
    const QJsonObject* entry, const QString* directory, int threads, QString* errorOut)
{
    if (!entry || !directory)
        return nullptr;
    // One source file per family. A family the module does not implement is what
    // a manifest entry from a later Mole produces, and it is said as that.
    const QString family = entry->value(QStringLiteral("family")).toString();
    const QJsonObject parameters = entry->value(QStringLiteral("parameters")).toObject();
    const int count = threads > 0 ? threads : 1;
    if (family == QLatin1String("ppocr"))
        return mole::vision::PpocrSession::open(parameters, *directory, count, errorOut);
    if (family == QLatin1String("siglip2"))
        return mole::vision::Siglip2Session::open(parameters, *directory, count, errorOut);
    if (errorOut)
        *errorOut = QStringLiteral("this build cannot use a model of family %1").arg(family);
    return nullptr;
}
