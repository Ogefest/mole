// A plugin that contributes something and then throws while registering.
//
// Every other way a plugin is refused happens before it has registered
// anything, which is what made unloading a refused library safe. This one is
// refused after: the feature it added is in the host's registry, with its code
// in this library, and unloading the library left the registry holding an
// object whose code was no longer mapped. The next call through it -- the
// feature list being built, or a destructor at exit -- jumped into nothing.
//
// Interface headers and Qt only, like the other fixtures: see MOLE-366.
//
// See MOLE-540.

#include "sdk/IFeature.h"
#include "sdk/PluginApi.h"

#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>
#include <stdexcept>

namespace {

class HalfRegisteredFeature final : public mole::IFeature
{
public:
    QString id() const override { return QStringLiteral("test.throws-midway.feature"); }
    QString title() const override { return QStringLiteral("Added before the plugin threw"); }
    QString description() const override { return QStringLiteral("Its code has to stay mapped."); }
    QString iconText() const override { return QStringLiteral("T"); }
    QUrl viewSource() const override { return {}; }
    mole::FeatureController* createController(QObject*) override { return nullptr; }
};

class ThrowsMidwayPlugin : public QObject, public mole::IPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MOLE_PLUGIN_IID)
    Q_INTERFACES(mole::IPlugin)

public:
    mole::PluginMetadata metadata() const override
    {
        mole::PluginMetadata about;
        about.id = QStringLiteral("test.throws-midway");
        about.name = QStringLiteral("Throws half way through registering");
        about.version = QStringLiteral("1");
        about.author = QStringLiteral("the test suite");
        about.description = QStringLiteral("Adds a feature, then throws.");
        return about;
    }

    void registerExtensions(mole::PluginRegistry& registry) override
    {
        registry.addFeature(std::make_unique<HalfRegisteredFeature>());
        throw std::runtime_error("something went wrong after the feature was added");
    }
};

} // namespace

#include "ThrowsMidwayPlugin.moc"
