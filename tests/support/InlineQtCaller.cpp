#include <QCoreApplication>

/// The smallest program that asks Qt for something Qt answers inline.
///
/// `QCoreApplication::instance()` is defined in Qt's header, so an unoptimised build
/// that calls it carries a copy of its own -- and Qt is still a shared library.
/// tst_LicenceCheck asks scripts/licence-check.sh to tell that from a static Qt. Built
/// without optimisation whatever the preset is, see tests/CMakeLists.txt and MOLE-562.
int main(int argc, char** argv)
{
    const QCoreApplication app(argc, argv);
    return QCoreApplication::instance() == &app ? 0 : 1;
}
