#pragma once

#include "core/vfs/VfsTypes.h"
#include "core/vision/ModelManifest.h"

#include <QDateTime>
#include <QList>
#include <QString>

#include <optional>

namespace mole {

/// A model on this machine, read from what was written when it was installed.
struct InstalledModel
{
    ModelEntry entry;
    /// The directory holding its files.
    QString directory;
    /// Bytes its files occupy, which is what the indexes tab shows beside Remove.
    qint64 sizeOnDisk = 0;
    /// When it was installed: when its entry.json was written.
    QDateTime installedAt;
};

/// The models directory, and the one place that decides what in it is a model.
///
/// ```
/// models/
///   models.json               the catalogue's kept copy (ModelCatalog)
///   <revision>/
///     entry.json              the manifest entry it was installed from
///     det.onnx ...
///   <revision>.partial/       a download in progress, never read by anything else
/// ```
///
/// **A directory is a model only once its entry.json is there**, and that file
/// is written last, after every file has been proven against its hash and the
/// directory renamed into place (ModelDownloadTask). A crash at any earlier point
/// leaves nothing installed() reports. The entry is what the model is used from
/// for the rest of its life, so an installed model never needs the manifest
/// again, and a manifest that stops offering it does not take it away.
///
/// Cheap to make and to copy: it holds a path, and every question is asked of the
/// disk. What a scan holds is recorded process-wide, so two stores over the same
/// directory agree about it.
class ModelStore
{
public:
    /// `AppDataLocation/models`, or `MOLE_MODELS_PATH` when it is set.
    static QString defaultDirectory();

    explicit ModelStore(QString directory);

    const QString& directory() const { return m_directory; }
    /// Where `revision` lives once installed, and where it is assembled before.
    QString installDirectory(const QString& revision) const;
    QString partialDirectory(const QString& revision) const;

    /// Every installed model, by revision.
    QList<InstalledModel> installed() const;
    /// The model a scan should use for `role`: the most recently installed when
    /// there are two -- which is the state between a new revision arriving and
    /// the old one being removed.
    std::optional<InstalledModel> forRole(const QString& role) const;

    /// Deletes an installed model. Refused while a scan holds it, because the
    /// scan has its files open and its results are about to be stored under its
    /// revision.
    [[nodiscard]] Result<void> remove(const QString& revision);

    /// Marks a model as in use for as long as the hold lives. Movable, not
    /// copyable; releasing twice is harmless.
    class Hold
    {
    public:
        Hold() = default;
        Hold(Hold&& other) noexcept;
        Hold& operator=(Hold&& other) noexcept;
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;
        ~Hold();

        void release();
        bool isHeld() const { return !m_key.isEmpty(); }

    private:
        friend class ModelStore;
        explicit Hold(QString key);
        QString m_key;
    };

    /// Holds `revision`, which a scan does before it opens the model.
    Hold hold(const QString& revision) const;
    bool isHeld(const QString& revision) const;

private:
    QString m_directory;
};

} // namespace mole
