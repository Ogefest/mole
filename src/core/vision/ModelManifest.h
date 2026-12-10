#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>

namespace mole {

/// One file of a model, and everywhere its bytes may be had.
struct ModelFile
{
    /// What the file is called once installed, and what the family's code asks
    /// for. A plain name, never a path.
    QString name;
    qint64 size = 0;
    /// Lowercase hex, 64 characters. A file is never installed on the strength of
    /// a size alone (MOLE-476), which is what makes any source serving the same
    /// bytes the same model.
    QString sha256;
    /// Tried in order. Every one HTTPS.
    QList<QUrl> sources;
};

/// A model as `models.json` names it: what it is for, what code drives it, and
/// its files. See ADR-0110.
struct ModelEntry
{
    /// What the application asks for: `image-text` or `image-search`.
    QString role;
    /// What the application knows how to drive -- preprocessing, tokenizer,
    /// output shape. A family is code, and a manifest cannot invent one.
    QString family;
    /// Changes whenever any file's bytes change. Results are stored with it, so a
    /// new revision is how the index knows they came from another model. Also the
    /// directory the model is installed in, so it is a plain name.
    QString revision;
    QString title;
    QString licence;
    QUrl licenceUrl;
    QUrl homepage;
    QList<ModelFile> files;
    /// The family's own block: input size, thresholds, which file is which.
    QJsonObject parameters;

    /// Every file's size, which is what a download costs and what an install
    /// occupies.
    qint64 totalSize() const;
    /// The file of this name, or nothing.
    const ModelFile* file(const QString& name) const;

    /// The entry as the manifest wrote it, which is also what is kept beside an
    /// installed model so it never needs the manifest again.
    QJsonObject toJson() const;
    /// An entry, or nothing when it is not one this build can use: an unknown
    /// role or family, a name that is not a plain name, a hash that is not a
    /// SHA-256, a file with no HTTPS source. Says nothing about why, on purpose --
    /// see ModelManifest::parse().
    ///
    /// `Sources::Required` is for an entry being offered, which is useless with
    /// nothing to fetch it from. `Sources::Ignored` is for one already installed:
    /// its files are on the disk, and where they came from no longer matters --
    /// including a source a later build would refuse.
    enum class Sources
    {
        Required,
        Ignored,
    };
    static std::optional<ModelEntry> fromJson(const QJsonObject& object, Sources sources = Sources::Required);
};

/// The list of models Mole may download, as `models.json` on `main` states it.
///
/// **Models are named by this file and never by a URL in the binary.** A model on
/// Hugging Face can be deleted, renamed or made private; if the application
/// carried its address, the only fix would be a release, and every installed copy
/// would be broken until somebody installed it. Moving a model is a commit to this
/// file. See ADR-0110.
namespace modelManifest {

    /// The manifest format this build reads. A file in any other is ignored,
    /// exactly as UpdateCheck ignores a `latest.json` from the future.
    constexpr int knownFormat = 1;

    /// The roles the application asks for.
    QString imageTextRole();
    QString imageSearchRole();

    /// The families this build can drive. Fixed at compile time, because a family
    /// is code; an entry naming another is ignored.
    QStringList knownFamilies();

    /// Whether `name` is safe to use as a file or directory name: letters,
    /// digits, `.`, `_` and `-`, not starting with a dot. Revisions and file
    /// names become paths under the models directory, so a manifest that could
    /// name `../x` could write anywhere.
    bool isPlainName(const QString& name);

    /// The usable entries of a manifest, at most one per role -- the first the
    /// file gives. Nothing at all when the body is not a manifest of a format
    /// this build reads.
    ///
    /// Quiet about what it skipped: an entry for a family a later Mole drives is
    /// what every older copy will see, and is not a fault. The reasons go to the
    /// session log at debug level.
    std::optional<QList<ModelEntry>> parse(const QByteArray& body);

} // namespace modelManifest

} // namespace mole
