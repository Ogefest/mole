// A vision module that loads and must still be refused.
//
// Built twice by tests/CMakeLists.txt, each time lying about one thing: the Qt it
// was built against (newer than any that exists), or the module interface it
// speaks. It links Qt Core and Gui for the boundary header and nothing else, and
// it never opens a model. See tst_VisionModule and MOLE-477.

#include "sdk/VisionModule.h"

#include <QtGlobal>

extern "C" {

Q_DECL_EXPORT int mole_vision_module_abi()
{
    return FAKE_MODULE_ABI;
}

Q_DECL_EXPORT int mole_vision_module_qt_version()
{
    return FAKE_MODULE_QT_VERSION;
}

Q_DECL_EXPORT const char* mole_vision_module_runtime()
{
    return "0.0.0-fake";
}

Q_DECL_EXPORT mole::VisionSession* mole_vision_module_open(const QJsonObject*, const QString*, int, QString*)
{
    return nullptr;
}

} // extern "C"
