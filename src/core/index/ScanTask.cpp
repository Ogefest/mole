#include "core/index/ScanTask.h"

#include "core/index/DerivedPipeline.h"
#include "core/vfs/DirectoryWalker.h"

#include <QMimeDatabase>
#include <QScopeGuard>

namespace mole {
namespace {

    /// Every suffix a file named as an image can have, by the same reckoning
    /// the image reader's mayBeImage() makes from a name: any type under
    /// image/. Wider than IndexDatabase::imageSuffixes(), which counts the
    /// common ones for a volume's summary -- narrowing a carried folder by that
    /// would stop offering an .svg, an .ico or a camera's raw file the reader
    /// would have taken. See MOLE-538.
    const QStringList& imageSuffixes()
    {
        static const QStringList suffixes = [] {
            QStringList all;
            for (const QMimeType& type : QMimeDatabase().allMimeTypes()) {
                if (!type.name().startsWith(QLatin1String("image/")))
                    continue;
                for (const QString& suffix : type.suffixes())
                    all.append(suffix.toLower());
            }
            all.removeDuplicates();
            return all;
        }();
        return suffixes;
    }

} // namespace

ScanTask::ScanTask(
    FileSystemPtr fileSystem, VfsUri root, QString label, IndexDatabase* index, QObject* parent)
    : Task(QStringLiteral("Scan %1").arg(root.toString()), parent)
    , m_fileSystem(std::move(fileSystem))
    , m_root(std::move(root))
    , m_label(std::move(label))
    , m_index(index)
{
    noteRunsOn(m_fileSystem);
    noteTouching(m_root);
}

void ScanTask::setContainerReader(std::function<QList<IndexedFile>(const FileEntry&, bool*)> reader)
{
    m_containers = std::move(reader);
}

void ScanTask::setFactReader(std::function<QList<SearchFact>(const FileEntry&, const CancelToken&)> reader)
{
    m_facts = std::move(reader);
}

void ScanTask::setDerivedReader(std::shared_ptr<IDerivedReader> reader)
{
    m_derived = std::move(reader);
}

namespace {

    QString timeLeftInWords(qint64 seconds)
    {
        if (seconds < 90)
            return QStringLiteral("about a minute left");
        if (seconds < 90 * 60)
            return QStringLiteral("about %1 minutes left").arg((seconds + 30) / 60);
        return QStringLiteral("about %1 hours left").arg(QString::number(seconds / 3600.0, 'f', 1));
    }

} // namespace

void ScanTask::run()
{
    // The reader holds the models it reads with, so none can be removed under a
    // running scan. It is let go however this returns: a finished task stays in
    // the task list for a while, and a model must not stay unremovable with it.
    const auto letGo = qScopeGuard([this] { m_derived.reset(); });

    if (!m_fileSystem || !m_index) {
        fail(VfsError::make(VfsError::NotSupported, QStringLiteral("Scan is missing its backend or index")));
        return;
    }

    Result<qint64> volume = m_index->upsertVolume(m_root, m_label);
    if (!volume.ok()) {
        fail(volume.error());
        return;
    }
    const qint64 volumeId = volume.value();

    // A rescan replaces the previous contents rather than merging, so deleted
    // files disappear from search results instead of lingering forever. It
    // builds them beside the old ones and swaps at the end: a search running
    // while a 4 TB tree is re-walked is answered from the previous scan, in
    // full, rather than from the part that has been reached so far.
    Result<qint64> opened = m_index->beginScan(volumeId);
    if (!opened.ok()) {
        fail(opened.error());
        return;
    }
    const qint64 generation = opened.value();

    // Every way out of here except a finished walk. What this scan wrote was
    // never visible and never will be, so it goes -- and if that fails too, it
    // stays invisible and the next scan of this volume sweeps it out.
    const auto giveUp = [&](const VfsError& error) {
        (void)m_index->abandonScan(volumeId, generation);
        fail(error);
    };

    // What the last finished scan recorded about the folders, which is the only
    // thing an incremental scan has to go on.
    QHash<QString, qint64> knownFolders;
    if (m_options.incremental) {
        if (Result<QHash<QString, qint64>> previous = m_index->directoryTimes(volumeId); previous.ok())
            knownFolders = previous.value();
    }

    // What is read out of images, when the scan was asked to. Each half is done
    // only when something can do it, and what cannot be done is said rather than
    // failed: the walk and everything else still complete. See MOLE-478.
    bool readText = false;
    bool describe = false;
    QStringList notDone;
    if (m_options.imageText) {
        const QString reason = !m_derived                          ? QStringLiteral("not available in this build")
            : m_derived->textRevision().isEmpty()                 ? m_derived->textUnavailable()
            : !m_index->fullTextAvailable()                       ? QStringLiteral("this build's SQLite cannot search text")
                                                                  : QString();
        readText = reason.isEmpty();
        if (!readText)
            notDone.append(QStringLiteral("text in images was not read: %1").arg(reason));
    }
    if (m_options.imageSearch) {
        const QString reason = !m_derived                   ? QStringLiteral("not available in this build")
            : m_derived->vectorRevision().isEmpty()        ? m_derived->vectorUnavailable()
                                                           : QString();
        describe = reason.isEmpty();
        if (!describe)
            notDone.append(QStringLiteral("images were not described: %1").arg(reason));
    }
    std::unique_ptr<DerivedPipeline> images;
    if (readText || describe) {
        images = std::make_unique<DerivedPipeline>(m_index, volumeId, m_derived, readText, describe, cancelToken());
        if (Result<void> started = images->start(); !started.ok()) {
            giveUp(started.error());
            return;
        }
    }
    // A file the index knows only by its row: one a carried subtree brought
    // across, offered to the images as if the walk had seen it.
    const auto offerRow = [&](const IndexedFile& row) {
        if (!images || row.isDir || !row.uri.isEmpty())
            return; // a folder, or a member of a container, which is not read
        FileEntry entry;
        entry.name = row.name;
        entry.uri = VfsUri(m_root.scheme(), m_root.authority(), row.path);
        entry.size = row.size;
        if (row.modifiedEpoch > 0)
            entry.modified = QDateTime::fromSecsSinceEpoch(row.modifiedEpoch);
        images->offer(entry);
    };

    QList<IndexedFile> batch;
    batch.reserve(kBatchSize);
    VfsError writeError;

    const auto flush = [&]() -> bool {
        if (batch.isEmpty())
            return true;
        Result<void> written = m_index->insertBatch(volumeId, generation, batch);
        batch.clear();
        if (!written.ok()) {
            writeError = written.error();
            return false;
        }
        return true;
    };

    DirectoryWalker walker(m_fileSystem);
    Result<void> walked = walker.walk(m_root, cancelToken(), [&](const FileEntry& entry, int) {
        IndexedFile row;
        row.name = entry.name;
        row.path = entry.uri.path();
        row.parentPath = entry.uri.parent().path();
        row.extension = entry.uri.suffix();
        row.isDir = entry.isDir;
        row.size = entry.size;
        row.modifiedEpoch = entry.modified.isValid() ? entry.modified.toSecsSinceEpoch() : 0;
        // A file whose readers find nothing, or fail, is indexed without them:
        // a reader costs its own rows and never the scan.
        if (m_facts && !entry.isDir) {
            row.facts = m_facts(entry, cancelToken());
            ++m_filesRead;
        }
        // Unchanged since the last scan, so everything under it is what it
        // was. Carried across rather than re-walked -- and only because this
        // walk just saw the folder in its parent's listing, which is what makes
        // a deleted subtree disappear rather than linger.
        if (entry.isDir && m_options.incremental && entry.modified.isValid()) {
            m_datesFolders = true;
            const auto known = knownFolders.constFind(entry.uri.path());
            if (known != knownFolders.constEnd() && *known == entry.modified.toSecsSinceEpoch()) {
                batch.append(row);
                ++m_filesIndexed;
                if (!flush()) // the carry has to land after the folder's own row
                    return DirectoryWalker::Action::Stop;
                const Result<qint64> carried = m_index->carryForward(volumeId, generation, entry.uri.path());
                if (!carried.ok()) {
                    // The subtree is neither carried nor walked, so committing
                    // now would swap in a generation it is missing from -- and
                    // the task used to report that as a success. A carry is a
                    // write, and a write that failed stops the scan like any
                    // other. See MOLE-340.
                    writeError = carried.error();
                    return DirectoryWalker::Action::Stop;
                }
                m_carried += carried.value();
                m_filesIndexed += carried.value();
                // Unchanged is no proof that its images were ever read, or read
                // by the model in use now: the scan that built them may not have
                // been asked to. So what came across is looked at -- without a
                // walk -- and the images with no current result are queued.
                //
                // One row at a time, and only rows whose name could be an image:
                // a folder of a few million unchanged files used to come back
                // whole, as one list, to be mostly thrown away. See MOLE-538.
                if (images) {
                    const Result<void> under = m_index->forEachFileUnder(
                        volumeId, generation, entry.uri.path(), imageSuffixes(), offerRow);
                    if (!under.ok()) {
                        writeError = under.error();
                        return DirectoryWalker::Action::Stop;
                    }
                }
                return DirectoryWalker::Action::SkipSubtree;
            }
        }

        // What is inside it, when it is a container and somebody can open one.
        // A member is an ordinary row with its own uri, so everything that
        // works on a row -- the preview, the operations, a file set -- works on
        // it without learning what an archive is.
        QList<IndexedFile> members;
        if (m_containers && !entry.isDir) {
            bool truncated = false;
            members = m_containers(entry, &truncated);
            // Said on the container's own row: a listing trimmed in silence
            // reads as a complete one.
            if (truncated) {
                row.facts.append(SearchFact { QStringLiteral("archive.truncated"),
                    QStringLiteral("more entries than the index will take"), 0, false });
            }
        }

        batch.append(row);
        ++m_filesIndexed;
        if (images && !entry.isDir)
            images->offer(entry);

        for (IndexedFile& member : members) {
            batch.append(std::move(member));
            ++m_filesIndexed;
            ++m_containedEntries;
        }

        if (batch.size() >= kBatchSize && !flush())
            return DirectoryWalker::Action::Stop;

        // Total size is unknown up front, so report throughput instead of a
        // percentage and leave the bar indeterminate.
        QString status = m_facts
            ? QStringLiteral("%1 entries indexed, %2 read").arg(m_filesIndexed).arg(m_filesRead)
            : QStringLiteral("%1 entries indexed").arg(m_filesIndexed);
        if (images) {
            const DerivedPipeline::Totals sofar = images->totals();
            status += QStringLiteral(", %1 of %2 images done so far").arg(sofar.done).arg(sofar.queued);
        }
        setStatusText(status);
        return DirectoryWalker::Action::Continue;
    });

    if (!writeError.isError())
        flush();

    // The images the walk queued, now that it knows how many there are. Where the
    // time goes once it is asked for: each count over the total, and a time left
    // once a hundred have been timed -- a scan that will take three hours says so
    // early rather than at the end.
    VfsError imageError;
    if (images) {
        const bool walkFinished = walked.ok() && !writeError.isError();
        if (!walkFinished)
            images->stop();
        const Result<void> finished = images->finish([&](const DerivedPipeline::Totals& t) {
            reportCount(QStringLiteral("images.read"), QStringLiteral("Read for text"), double(t.read), 30);
            reportCount(QStringLiteral("images.described"), QStringLiteral("Described"), double(t.described), 31);
            reportCount(QStringLiteral("images.total"), QStringLiteral("Images"), double(t.queued), 32);
            if (!walkFinished)
                return;
            QStringList parts;
            if (readText)
                parts.append(QStringLiteral("%1 of %2 images read for text").arg(t.read).arg(t.queued));
            if (describe)
                parts.append(QStringLiteral("%1 of %2 described").arg(t.described).arg(t.queued));
            if (t.secondsLeft >= 0)
                parts.append(timeLeftInWords(t.secondsLeft));
            setStatusText(QStringLiteral("%1 entries indexed, %2").arg(m_filesIndexed).arg(parts.join(QStringLiteral(", "))));
        });
        const DerivedPipeline::Totals t = images->totals();
        m_imagesRead = t.read;
        m_imagesDescribed = t.described;
        if (!finished.ok())
            imageError = finished.error();
        images.reset();
    }

    if (writeError.isError()) {
        giveUp(writeError);
        return;
    }
    if (!walked.ok()) {
        giveUp(walked.error());
        return;
    }
    if (imageError.isError()) {
        giveUp(imageError);
        return;
    }
    if (isCancelRequested()) {
        giveUp(VfsError::make(VfsError::Cancelled, QStringLiteral("Cancelled")));
        return;
    }

    m_skippedDirectories = walker.errors().size();

    // The one moment the volume changes: the new contents become the answer
    // and the old ones go, in a single transaction.
    // What was actually done, not what was asked for: a volume scanned with
    // "read the text in images" and no model to do it with holds no text, and a
    // search must not claim coverage it has not got.
    ScanOptions done = m_options;
    done.imageText = readText;
    done.imageSearch = describe;
    if (Result<void> committed
        = m_index->commitScan(volumeId, generation, QDateTime::currentDateTime(), done, m_options);
        !committed.ok()) {
        giveUp(committed.error());
        return;
    }

    setProgress(100);
    QStringList extras;
    if (m_options.incremental && m_carried > 0)
        extras.append(QStringLiteral("%1 unchanged and kept").arg(m_carried));
    if (m_options.incremental && !m_datesFolders) {
        // A drive that does not date its folders gives an incremental scan
        // nothing to work from. Saying so beats looking like a slow one.
        extras.append(QStringLiteral("this drive does not date its folders, so all of it was walked"));
    }
    if (m_facts)
        extras.append(QStringLiteral("%1 read for what they say about themselves").arg(m_filesRead));
    if (m_containedEntries > 0)
        extras.append(QStringLiteral("%1 from inside containers").arg(m_containedEntries));
    if (readText)
        extras.append(QStringLiteral("%1 images read for their text").arg(m_imagesRead));
    if (describe)
        extras.append(QStringLiteral("%1 images described").arg(m_imagesDescribed));
    extras += notDone;
    if (!extras.isEmpty()) {
        setStatusText(QStringLiteral("%1 entries indexed, %2")
                          .arg(m_filesIndexed)
                          .arg(extras.join(QStringLiteral(", "))));
        return;
    }
    setStatusText(m_skippedDirectories > 0 ? QStringLiteral("%1 entries indexed, %2 directories unreadable")
                                                 .arg(m_filesIndexed)
                                                 .arg(m_skippedDirectories)
                                           : QStringLiteral("%1 entries indexed").arg(m_filesIndexed));
}

} // namespace mole
