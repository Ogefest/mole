#include "plugins/builtin/ImageModels.h"

#include "sdk/VisionModuleLoader.h"
#include "ui/ModelCatalog.h"
#include "ui/ModelDownloadTask.h"

#include "core/tasks/TaskManager.h"

namespace mole {

ImageModels::ImageModels(PluginServices services, QObject* parent)
    : QObject(parent)
    , m_services(services)
    , m_directory(ModelStore::defaultDirectory())
{
}

ImageModels::~ImageModels() = default;

bool ImageModels::visionAvailable()
{
    return visionModule::isAvailable();
}

QString ImageModels::visionUnavailableReason()
{
    return visionModule::current().reason;
}

ModelCatalog* ImageModels::catalogue() const
{
    // Made on first need, reading only the kept copy: constructing it asks the
    // network nothing.
    if (!m_catalogue) {
        auto* self = const_cast<ImageModels*>(this);
        m_catalogue = new ModelCatalog(m_directory, self);
        connect(m_catalogue, &ModelCatalog::changed, self, &ImageModels::changed);
        connect(m_catalogue, &ModelCatalog::finished, self, &ImageModels::changed);
    }
    return m_catalogue;
}

void ImageModels::setManifestUrl(const QUrl& url)
{
    catalogue()->setManifestUrl(url);
}

std::optional<InstalledModel> ImageModels::installed(const QString& role) const
{
    return ModelStore(m_directory).forRole(role);
}

QList<InstalledModel> ImageModels::installedModels() const
{
    return ModelStore(m_directory).installed();
}

std::optional<ModelEntry> ImageModels::offered(const QString& role) const
{
    return catalogue()->offeredFor(role);
}

bool ImageModels::hasCatalogue() const
{
    return catalogue()->hasCopy();
}

QDateTime ImageModels::catalogueCheckedAt() const
{
    return catalogue()->checkedAt();
}

void ImageModels::refresh()
{
    catalogue()->refresh();
}

ModelDownloadTask* ImageModels::downloading(const QString& role) const
{
    for (const QPointer<ModelDownloadTask>& task : m_downloads) {
        if (task && !task->isFinished() && task->entry().role == role)
            return task;
    }
    return nullptr;
}

bool ImageModels::download(const QString& role)
{
    if (!m_services.tasks || downloading(role))
        return false;
    const std::optional<ModelEntry> entry = offered(role);
    if (!entry)
        return false;
    auto* task = new ModelDownloadTask(*entry, m_directory);
    m_downloads.append(task);
    connect(task, &Task::progressChanged, this, &ImageModels::changed);
    connect(task, &Task::metricsChanged, this, &ImageModels::changed);
    connect(task, &Task::finished, this, &ImageModels::changed);
    m_services.tasks->submit(task);
    emit changed();
    return true;
}

Result<void> ImageModels::remove(const QString& revision)
{
    Result<void> removed = ModelStore(m_directory).remove(revision);
    emit changed();
    return removed;
}

} // namespace mole
