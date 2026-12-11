#include "sdk/ScanReaders.h"

#include "sdk/IMetadataReader.h"

#include "core/data/FileType.h"
#include "core/diagnostics/Diagnostics.h"
#include "core/index/ScanTask.h"
#include "core/tasks/TaskManager.h"
#include "core/vfs/DirectoryWalker.h"
#include "core/vfs/IFileSystemFactory.h"
#include "core/vfs/VfsManager.h"

#include "sdk/VisionModuleLoader.h"

#include "core/vision/ModelManifest.h"
#include "core/vision/ModelStore.h"

#include <QBuffer>
#include <QIODevice>
#include <QImageReader>
#include <QMimeDatabase>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace mole {

namespace {
    /// Twenty thousand rather than everything, because one file holding a
    /// million entries would put a million rows in the index and make every
    /// search over that volume answer for it. A container that gives up more
    /// says so on its own row rather than being trimmed in silence.
    constexpr int kMaxContainerEntries = 20000;
    /// And how big a container is worth opening on a drive where opening it
    /// means fetching it whole.
    constexpr qint64 kRemoteContainerCeiling = 32 * 1024 * 1024;
}

std::function<QList<SearchFact>(const FileEntry&, const CancelToken&)> factReaderFor(
    const PluginServices& services, const FileSystemPtr& fileSystem)
{
    if (!fileSystem || !services.metadata)
        return {};

    return [fileSystem, services](const FileEntry& entry, const CancelToken& cancel) -> QList<SearchFact> {
        const QList<IMetadataReader*> readers = services.metadata->readersFor(entry);
        if (readers.isEmpty())
            return {};

        // The page the type sniff would have read, read once and handed to
        // every reader -- which is the contract IMetadataReader already states.
        QByteArray head;
        if (Result<std::unique_ptr<QIODevice>> stream
            = fileSystem->openRead(entry.uri, FileType::kSampleBytes);
            stream.ok() && stream.value()) {
            head = stream.value()->read(FileType::kSampleBytes);
        }

        QList<SearchFact> out;
        for (IMetadataReader* reader : readers) {
            if (cancel.isCancelled())
                break;
            if (!reader)
                continue;

            // A reader that throws its hands up costs its own rows and nobody
            // else's, which is what the extension point promises -- and the call
            // was unguarded, so it cost rather more than that. The throw
            // travelled out of the walker's callback and ScanTask::run() into
            // Task::run()'s generic net: the scan ended Failed with "stopped
            // unexpectedly", the volume was left half-written, and nothing named
            // the reader. The panel has caught this all along; the same two
            // clauses, and the same log line.
            try {
                for (const FileFact& fact : reader->read(entry, head, services, cancel)) {
                    if (!fact.isAskable())
                        continue;
                    out.append(SearchFact {
                        fact.key, fact.value, fact.hasNumber() ? fact.number : 0, fact.hasNumber() });
                }
            } catch (const std::exception& error) {
                qCWarning(taskLog, "metadata reader %s failed: %s", qPrintable(reader->id()), error.what());
            } catch (...) {
                qCWarning(taskLog, "metadata reader %s failed", qPrintable(reader->id()));
            }
        }
        return out;
    };
}

std::function<QList<IndexedFile>(const FileEntry&, bool*)> containerReaderFor(
    const PluginServices& services, const VfsUri& root)
{
    if (!services.vfs)
        return {};

    // Whichever backend claims this kind of file, which is a plugin's business
    // and not this one's. A build without one simply has no factory that does.
    QList<IFileSystemFactory*> openers;
    for (IFileSystemFactory* factory : services.vfs->factories()) {
        if (!factory->mountableFileSuffixes().isEmpty())
            openers.append(factory);
    }
    if (openers.isEmpty())
        return {};

    const bool remote = root.scheme() != QLatin1String("file");
    return [openers, remote](const FileEntry& entry, bool* truncatedOut) -> QList<IndexedFile> {
        // Nested containers are rows and nothing more. Following one is an
        // unbounded recursion with a bad failure mode, and a container inside a
        // container is a member like any other.
        if (entry.uri.scheme() == QLatin1String("archive"))
            return {};
        // Listing one on a remote drive means fetching it.
        if (remote && entry.size > kRemoteContainerCeiling)
            return {};

        const QString suffix = entry.uri.suffix();
        IFileSystemFactory* opener = nullptr;
        for (IFileSystemFactory* factory : openers) {
            if (factory->mountableFileSuffixes().contains(suffix)) {
                opener = factory;
                break;
            }
        }
        const QString localPath = entry.uri.toLocalPath();
        if (!opener || localPath.isEmpty())
            return {};

        QString error;
        FileSystemPtr inside = opener->create(opener->configForFile(localPath), &error);
        if (!inside)
            return {}; // corrupt, encrypted, or nothing this build can open

        // Where a member sits *on the volume*, which is inside the container's
        // own path. The row used to carry the path within the archive --
        // /2019/img.jpg -- and every prefix question in the index is asked on
        // that column: carrying an unchanged folder forward copies rows whose
        // path is under it, and a member's was not, so an incremental scan
        // dropped the contents of every archive in a folder it did not re-walk.
        // The other way round is worse: a member whose inner path happens to
        // begin with a real folder's was carried under *that* folder. See
        // MOLE-340.
        //
        // The separator says which half is which. A '/' would make a member
        // indistinguishable from a file in a directory of the same name, and
        // that ambiguity is what a prefix query would then act on.
        const QString containerPath = entry.uri.path();
        const auto insideContainer = [&containerPath](const QString& innerPath) {
            return innerPath == QLatin1String("/") ? containerPath
                                                   : containerPath + QLatin1Char('!') + innerPath;
        };

        QList<IndexedFile> rows;
        bool cut = false;
        DirectoryWalker walker(inside);
        const Result<void> walked = walker.walk(
            opener->rootUriForFile(localPath), CancelToken {}, [&](const FileEntry& member, int) {
                if (rows.size() >= kMaxContainerEntries) {
                    cut = true;
                    return DirectoryWalker::Action::Stop;
                }
                IndexedFile row;
                row.name = member.name;
                row.path = insideContainer(member.uri.path());
                row.parentPath = insideContainer(member.uri.parent().path());
                row.extension = member.uri.suffix();
                row.isDir = member.isDir;
                row.size = member.size;
                row.modifiedEpoch = member.modified.isValid() ? member.modified.toSecsSinceEpoch() : 0;
                // Addressed as it really is, not as the volume is: a member
                // lives on the archive's own authority, and rebuilding its uri
                // from the volume's scheme would put it loose on the disk.
                row.uri = member.uri.toString();
                rows.append(row);
                return DirectoryWalker::Action::Continue;
            });
        // A container that could not be read costs its own rows and nothing
        // else; the scan carries on either way.
        if (!walked.ok() && rows.isEmpty())
            return {};

        if (truncatedOut)
            *truncatedOut = cut;
        return rows;
    };
}

namespace {

    /// The largest file a scan will decode as an image. Past this it is not a
    /// screenshot or a photograph anybody searches by its contents, and decoding
    /// it would hold a worker for a long time and a great deal of memory.
    constexpr qint64 kLargestImage = 256LL * 1024 * 1024;
    /// Below this on its short side there is neither text to read nor much to
    /// describe: icons, thumbnails, spacers.
    constexpr int kSmallestSide = 64;
    /// The short side an image is decoded at, at most, for reading. A scrolled
    /// capture is narrow and tall, so its width is kept and the module reads it in
    /// tiles rather than shrinking its text away.
    constexpr int kReadingSide = 2048;
    /// And the most pixels a decode may hold, whatever its shape.
    constexpr double kMostPixels = 40e6;
    /// The long side a picture is decoded at when it is only to be described:
    /// the model looks at 224 pixels, and twice that leaves Qt's smooth scaling
    /// something to work with.
    constexpr int kDescribingSide = 448;

    class VisionWorker final : public IDerivedWorker
    {
    public:
        VisionWorker(FileSystemPtr fileSystem, std::optional<InstalledModel> text,
            std::optional<InstalledModel> vector, int threads)
            : m_fileSystem(std::move(fileSystem))
            , m_textModel(std::move(text))
            , m_vectorModel(std::move(vector))
            , m_threads(threads)
        {
        }

        Answer read(const FileEntry& entry, bool text, bool vector, const CancelToken& cancel) override
        {
            Answer answer;
            Result<std::unique_ptr<QIODevice>> stream = m_fileSystem->openRead(entry.uri, entry.size);
            if (!stream.ok() || !stream.value()) {
                answer.problem = stream.ok() ? QStringLiteral("it could not be opened") : stream.error().message;
                return answer;
            }
            const QByteArray bytes = stream.value()->readAll();
            // By its contents, as everything else in Mole is: a screenshot saved
            // without a suffix is an image, and a text file called .png is not.
            // Not QByteArrayView::left(), which is Qt 6.5 and this builds on 6.4.
            const QByteArrayView sample(
                bytes.constData(), qMin<qsizetype>(bytes.size(), FileType::kSampleBytes));
            if (!FileType::identify(entry.name, sample).startsWith(QLatin1String("image/")))
                return answer;

            QBuffer buffer;
            buffer.setData(bytes);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer);
            // A photograph taken on its side is read the way it is looked at.
            reader.setAutoTransform(true);
            const QSize size = reader.size();
            if (!size.isValid()) {
                answer.problem = reader.errorString();
                return answer;
            }
            if (std::min(size.width(), size.height()) < kSmallestSide)
                return answer;
            // Once, at the size the more demanding half needs. Never at full
            // size for a forty-megapixel photograph.
            double scale = 1.0;
            if (text) {
                scale = std::min({ 1.0, double(kReadingSide) / std::min(size.width(), size.height()),
                    std::sqrt(kMostPixels / (double(size.width()) * size.height())) });
            } else {
                scale = std::min(1.0, double(kDescribingSide) / std::max(size.width(), size.height()));
            }
            if (scale < 1.0)
                reader.setScaledSize(QSize(std::max(1, int(size.width() * scale)), std::max(1, int(size.height() * scale))));
            const QImage image = reader.read();
            if (image.isNull()) {
                answer.problem = reader.errorString();
                return answer;
            }
            answer.image = true;

            if (text && !cancel.isCancelled()) {
                QString why;
                if (VisionSession* session = sessionFor(m_textModel, m_text, &why)) {
                    QList<VisionTextLine> lines;
                    if (session->readText(image, &lines, &why)) {
                        QStringList joined;
                        for (const VisionTextLine& line : lines)
                            joined.append(line.text);
                        answer.text = joined.join(QLatin1Char('\n'));
                        answer.hasText = true;
                    }
                }
                if (!answer.hasText)
                    answer.problem = why;
            }
            if (vector && !cancel.isCancelled()) {
                QString why;
                if (VisionSession* session = sessionFor(m_vectorModel, m_vector, &why))
                    answer.hasVector = session->embedImage(image, &answer.vector, &why);
                if (!answer.hasVector)
                    answer.problem = why;
            }
            return answer;
        }

    private:
        /// The session for a model, opened the first time this worker needs it:
        /// a scan asked only for text never loads the image-search model.
        VisionSession* sessionFor(
            const std::optional<InstalledModel>& model, std::unique_ptr<VisionSession>& session, QString* why)
        {
            if (session)
                return session.get();
            if (!model) {
                *why = QStringLiteral("no model installed");
                return nullptr;
            }
            session = visionModule::open(*model, m_threads, why);
            return session.get();
        }

        FileSystemPtr m_fileSystem;
        std::optional<InstalledModel> m_textModel;
        std::optional<InstalledModel> m_vectorModel;
        int m_threads = 1;
        std::unique_ptr<VisionSession> m_text;
        std::unique_ptr<VisionSession> m_vector;
    };

    class VisionReader final : public IDerivedReader
    {
    public:
        VisionReader(FileSystemPtr fileSystem, bool remote, const QString& modelsDirectory)
            : m_fileSystem(std::move(fileSystem))
            , m_remote(remote)
        {
            if (!visionModule::isAvailable()) {
                m_textWhy = m_vectorWhy = QStringLiteral("not available in this build");
                return;
            }
            const ModelStore store(modelsDirectory);
            m_textModel = store.forRole(modelManifest::imageTextRole());
            m_vectorModel = store.forRole(modelManifest::imageSearchRole());
            // Held for as long as the scan has this reader, so the indexes tab
            // cannot remove a model whose files a worker has open.
            if (m_textModel)
                m_textHold = store.hold(m_textModel->entry.revision);
            else
                m_textWhy = QStringLiteral("no model installed");
            if (m_vectorModel)
                m_vectorHold = store.hold(m_vectorModel->entry.revision);
            else
                m_vectorWhy = QStringLiteral("no model installed");
        }

        QString textRevision() const override { return m_textModel ? m_textModel->entry.revision : QString(); }
        QString textUnavailable() const override { return m_textWhy; }
        QString vectorRevision() const override { return m_vectorModel ? m_vectorModel->entry.revision : QString(); }
        QString vectorUnavailable() const override { return m_vectorWhy; }

        bool mayBeImage(const FileEntry& entry) const override
        {
            // A member of a container is reached through the container, which a
            // scan does not open twice.
            if (entry.uri.scheme() == QLatin1String("archive") || entry.size <= 0 || entry.size > kLargestImage)
                return false;
            if (m_remote && entry.size > kRemoteContainerCeiling)
                return false;
            // The name decides only what it can: an image is read to confirm it,
            // a name that says nothing is read to find out, and a name that says
            // something else -- a document, a video, source -- is believed.
            const QMimeType type = m_types.mimeTypeForFile(entry.name, QMimeDatabase::MatchExtension);
            return type.name().startsWith(QLatin1String("image/")) || type.isDefault();
        }

        int workers() const override { return 2; }

        std::unique_ptr<IDerivedWorker> makeWorker() override
        {
            // Two workers, each with half of a session's share of the cores, so
            // decoding one image overlaps reading the other and the pair still
            // takes no more than visionModule::defaultThreads() between them.
            const int threads = std::max(1, visionModule::defaultThreads() / 2);
            return std::make_unique<VisionWorker>(m_fileSystem, m_textModel, m_vectorModel, threads);
        }

    private:
        FileSystemPtr m_fileSystem;
        bool m_remote = false;
        std::optional<InstalledModel> m_textModel;
        std::optional<InstalledModel> m_vectorModel;
        ModelStore::Hold m_textHold;
        ModelStore::Hold m_vectorHold;
        QString m_textWhy;
        QString m_vectorWhy;
        QMimeDatabase m_types;
    };

} // namespace

std::shared_ptr<IDerivedReader> derivedReaderFor(
    const FileSystemPtr& fileSystem, const VfsUri& root, const QString& modelsDirectory)
{
    return std::make_shared<VisionReader>(fileSystem, root.scheme() != QLatin1String("file"), modelsDirectory);
}

Task* scanRunningOn(const PluginServices& services, const VfsUri& root)
{
    if (!services.tasks)
        return nullptr;

    const QList<Task*> running = services.tasks->tasks();
    for (Task* task : running) {
        if (!qobject_cast<ScanTask*>(task) || task->isFinished())
            continue;
        if (task->touching().contains(root))
            return task;
    }
    return nullptr;
}

void applyScanOptions(ScanTask& task, const ScanOptions& options, const PluginServices& services,
    const FileSystemPtr& fileSystem, const VfsUri& root)
{
    task.setOptions(options);
    // Asked for per scan rather than assumed: reading every file in a tree is
    // bounded per file and unbounded in aggregate. See ADR-0039.
    if (options.metadata)
        task.setFactReader(factReaderFor(services, fileSystem));
    // On for a local drive, where a zip is one read; off for a remote one,
    // where listing an archive means fetching it whole.
    if (options.archives)
        task.setContainerReader(containerReaderFor(services, root));
    // Off unless chosen, and set whenever it is chosen -- with no module or no
    // model the reader is what says so, and the scan's summary repeats it.
    if (options.imageText || options.imageSearch)
        task.setDerivedReader(derivedReaderFor(fileSystem, root, ModelStore::defaultDirectory()));
}

} // namespace mole
