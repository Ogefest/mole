#pragma once

#include "sdk/PluginServices.h"

#include "core/vision/ModelManifest.h"
#include "core/vision/ModelStore.h"

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QString>

#include <optional>

namespace mole {

class ModelCatalog;
class ModelDownloadTask;

/// The models that read text in images and describe them, as the window sees
/// them: what is installed, what the catalogue offers, what is downloading, and
/// whether this build can run any of it. The scan dialog and the indexes tab ask
/// this rather than three things each. See MOLE-479.
///
/// **The catalogue is asked only when somebody is looking at the question** --
/// refresh() is called when the scan dialog opens, never at startup (ADR-0110).
/// **Nothing downloads because a box was ticked**: download() is called by a
/// button, which is the consent.
class ImageModels : public QObject
{
    Q_OBJECT

public:
    explicit ImageModels(PluginServices services, QObject* parent = nullptr);
    ~ImageModels() override;

    /// Where models are kept: ModelStore::defaultDirectory().
    QString directory() const { return m_directory; }

    /// Whether this build can run a model at all -- the vision module loaded.
    static bool visionAvailable();
    static QString visionUnavailableReason();

    std::optional<InstalledModel> installed(const QString& role) const;
    QList<InstalledModel> installedModels() const;
    /// The catalogue's model for `role`, from the copy in force.
    std::optional<ModelEntry> offered(const QString& role) const;
    /// Whether a catalogue was ever fetched; without one nothing can be offered.
    bool hasCatalogue() const;
    /// When the server last vouched for the list in force, or invalid.
    QDateTime catalogueCheckedAt() const;

    /// Asks for the catalogue again. Quiet when it cannot be reached.
    void refresh();
    /// Starts downloading the model offered for `role`. False when there is none
    /// or one is already on its way.
    bool download(const QString& role);
    /// The download of `role`'s model in progress, or null.
    ModelDownloadTask* downloading(const QString& role) const;

    /// Removes an installed model. Refused while a scan holds it, with the reason.
    [[nodiscard]] Result<void> remove(const QString& revision);

    /// For the tests: points the catalogue somewhere other than main.
    void setManifestUrl(const QUrl& url);

signals:
    /// Anything above changed: a catalogue arrived, a download moved or ended, a
    /// model was removed.
    void changed();

private:
    ModelCatalog* catalogue() const;

    PluginServices m_services;
    QString m_directory;
    mutable ModelCatalog* m_catalogue = nullptr;
    QList<QPointer<ModelDownloadTask>> m_downloads;
};

} // namespace mole
