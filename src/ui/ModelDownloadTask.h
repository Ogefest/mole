#pragma once

#include "core/tasks/Task.h"
#include "core/vision/ModelManifest.h"

#include <QString>
#include <QUrl>

#include <functional>

namespace mole {

/// Downloads one model the manifest names, proves every file against its
/// SHA-256 and installs it where the scan will find it -- or leaves nothing that
/// counts as installed. See MOLE-476 and ADR-0110.
///
/// A Task like every other long operation, so it is in TaskStrip, reports bytes
/// over the model's total, and can be cancelled. Nothing starts one on its own:
/// it is started by a person who has just been shown the size and the licence
/// (MOLE-479).
///
/// - **Sources in order.** A source that fails -- a refused connection, a 4xx or
///   5xx, a body shorter than the file, a wrong hash -- is logged at info level
///   under `mole.model` with its URL and why, and the next is tried. Every one
///   failing is the task's error, naming the file.
/// - **The hash is not optional.** SHA-256 is computed while the bytes are
///   written, and a file whose hash differs is deleted before the next source is
///   tried. This is what makes a mirror safe: any source serving the same bytes
///   is the same model.
/// - **Resume.** A partial file in `<revision>.partial/` is continued with a
///   `Range` request when the source answers 206; one that answers 200 instead
///   starts it again. Cancelling keeps the partial file, and the next attempt
///   continues it.
/// - **Install is a rename.** Only when every file is present and proven does
///   `<revision>.partial/` become `<revision>/`, and `entry.json` is written
///   last. A crash at any earlier point leaves nothing ModelStore reports.
/// - **Space is checked first**, against the files still to come plus a margin,
///   and a shortfall is the task's error before any request is made.
/// - **HTTPS only**, redirects followed (Hugging Face sends files on to its CDN)
///   but never down to HTTP, and the request carries what UpdateCheck's does and
///   nothing else.
class ModelDownloadTask final : public Task
{
    Q_OBJECT

public:
    /// What a test replaces. The application uses the defaults.
    struct Seams
    {
        /// Lets `http://127.0.0.1` through, because a local test server cannot
        /// speak TLS. Nothing else ever does.
        bool allowLoopbackHttp = false;
        /// Bytes free on the volume holding the models directory.
        std::function<qint64(const QString& directory)> freeSpace;
        /// Called with every file proven, just before the rename. Returning false
        /// stops there, which is how a crash at that moment is simulated.
        std::function<bool()> beforeInstall;
    };

    /// The room kept free beyond what the files need.
    static qint64 marginFor(qint64 total);

    ModelDownloadTask(ModelEntry entry, QString modelsDirectory, QObject* parent = nullptr);
    void setSeams(Seams seams) { m_seams = std::move(seams); }

    const ModelEntry& entry() const { return m_entry; }

protected:
    void run() override;

private:
    /// One file from one source into `path`, continuing what is there. Answers
    /// an empty string when the file is now whole and proven, or why not.
    QString fetch(const ModelFile& file, const QUrl& source, const QString& path, qint64 doneBefore);
    bool sourceAllowed(const QUrl& url) const;

    ModelEntry m_entry;
    QString m_directory;
    Seams m_seams;
};

} // namespace mole
