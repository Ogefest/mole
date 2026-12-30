#pragma once

#include <QTest>

/// Leaves a case that needs the vision module, in a build that has none.
///
/// Decided by how the tests were *built* and not by whether the module could be
/// loaded: where this build has the module, one that does not load is a fault, and a
/// skip would be the suite looking away from it. So this does nothing there, and the
/// case goes on to fail for whatever reason it has.
///
/// `MOLE_TEST_HAVE_VISION` comes from tests/CMakeLists.txt, for each suite that
/// includes this. See MOLE-561.
#ifdef MOLE_TEST_HAVE_VISION
#define MOLE_SKIP_WITHOUT_VISION() static_cast<void>(0)
#else
#define MOLE_SKIP_WITHOUT_VISION()                                                                           \
    QSKIP("this build has no vision module: there was no ONNX Runtime in build/onnxruntime when it was "     \
          "configured. `make onnxruntime` fetches it, and `make test` does so by itself")
#endif
