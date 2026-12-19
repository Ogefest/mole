#include "core/sync/SyncPlan.h"

#include "core/duplicates/ContentComparison.h"

#include <QHash>

#include <algorithm>

namespace mole {
namespace {

    /// Everything in one directory, keyed by name, and whether it could be read
    /// at all.
    ///
    /// The difference matters entirely at the source. An empty directory and one
    /// that could not be listed look identical in the result, and in a mirror
    /// that is the difference between "the source has nothing here" and "we
    /// could not see" -- the first of which is an instruction to delete
    /// everything at the far end. At the destination only one failure is the
    /// same as empty: a target that does not exist yet, which is exactly right
    /// for a first sync. Any other failure there is kept apart -- see walk().
    struct Listing
    {
        QHash<QString, FileEntry> byName;
        bool readable = true;
        /// Why it was not, which the destination needs: "not there" is an
        /// answer and anything else is the absence of one. See MOLE-515.
        VfsError::Code error = VfsError::None;
    };

    Listing listByName(IFileSystem* fs, const VfsUri& dir, const CancelToken& cancel)
    {
        Listing out;
        if (!fs) {
            out.readable = false;
            return out;
        }
        Result<FileEntryList> listed = fs->list(dir, cancel);
        if (!listed.ok()) {
            // Cancellation is not a fault in the source, but it is still not a
            // picture of it, and the caller must not act on the difference.
            out.readable = false;
            out.error = listed.error().code;
            return out;
        }
        for (const FileEntry& entry : listed.value())
            out.byName.insert(entry.name, entry);
        return out;
    }

    /// What a contents comparison can come back with. Three answers and not two:
    /// a file nobody could read is not a file that differs, and treating it as
    /// one is how a sync overwrites something it could not look at.
    enum class Contents { Same, Different, Unreadable };

    /// Whether two files of the same size hold the same bytes.
    ///
    /// The same path the duplicates scan settles a group with -- see ADR-0046 for
    /// the measurements. Qt 6.4 carries its own SHA-2 and does not use the
    /// processor's SHA-NI instructions, so hashing runs at about 218 MB/s whatever
    /// the storage is, against 87 GB/s for a memcmp: a sync by contents over local
    /// disks used to wait for a core rather than for the disk. Each file is still
    /// read exactly once, and two that differ now stop at the first chunk that
    /// differs, which in a sync is the common case -- the interesting files are
    /// the ones that differ.
    ///
    /// partitionByContents() leaves a file it could not open out of its result
    /// altogether, deliberately: an unreadable file is not a match for every
    /// other unreadable file. So fewer than two files across the groups it hands
    /// back is that condition rather than a difference.
    Contents compareContents(IFileSystem* sourceFs, const FileEntry& source, IFileSystem* targetFs,
        const FileEntry& target, const CancelToken& cancel)
    {
        if (!sourceFs || !targetFs)
            return Contents::Unreadable;

        // The two sides are told apart by their uri, which is the only thing that
        // distinguishes them here -- and a sync of a tree onto itself, where they
        // are the same file, wants the same answer either way.
        const VfsUri sourceUri = source.uri;
        const DriveLookup driveFor = [&](const FileEntry& entry) -> IFileSystem* {
            return entry.uri == sourceUri ? sourceFs : targetFs;
        };

        const QList<QList<FileEntry>> groups = partitionByContents({ source, target }, driveFor, cancel);
        int compared = 0;
        for (const QList<FileEntry>& group : groups)
            compared += static_cast<int>(group.size());
        if (compared < 2)
            return Contents::Unreadable;
        return groups.size() == 1 ? Contents::Same : Contents::Different;
    }

    /// Whether the destination copy needs replacing, and why.
    QString differenceBetween(const FileEntry& source, const FileEntry& target, const SyncOptions& options,
        IFileSystem* sourceFs, IFileSystem* targetFs, const CancelToken& cancel)
    {
        switch (options.compare) {
        case SyncOptions::Compare::SizeOnly:
            return source.size != target.size ? QStringLiteral("size differs") : QString();
        case SyncOptions::Compare::Contents: {
            // Two files of different sizes are settled without opening anything.
            if (source.size != target.size)
                return QStringLiteral("size differs");
            switch (compareContents(sourceFs, source, targetFs, target, cancel)) {
            case Contents::Same:
                return {};
            case Contents::Different:
                return QStringLiteral("contents differ");
            case Contents::Unreadable:
                return QStringLiteral("could not be compared");
            }
            return QStringLiteral("could not be compared");
        }
        case SyncOptions::Compare::SizeAndTime:
            break;
        }

        if (source.size != target.size)
            return QStringLiteral("size differs");
        // A second of slack: filesystems disagree about sub-second precision, and
        // without it every sync between two of them copies everything, every time.
        if (source.modified.isValid() && target.modified.isValid()
            && std::llabs(target.modified.secsTo(source.modified)) > 1) {
            return QStringLiteral("modified at a different time");
        }
        return {};
    }

    void walk(IFileSystem* sourceFs, const VfsUri& source, IFileSystem* targetFs, const VfsUri& target,
        const SyncOptions& options, const QString& relative, const CancelToken& cancel,
        QList<SyncPlan::Step>& steps, QStringList& unreadable)
    {
        if (cancel.isCancelled())
            return;

        const Listing sourceListing = listByName(sourceFs, source, cancel);
        if (!sourceListing.readable) {
            // Nothing is planned for a directory we could not read -- not a copy,
            // and above all not a deletion. A source that cannot be seen is not a
            // source that is empty, and a mirror told the difference wrongly
            // deletes the only remaining copy of everything in it.
            if (!cancel.isCancelled())
                unreadable.append(source.path());
            return;
        }

        const QHash<QString, FileEntry>& here = sourceListing.byName;
        const Listing targetListing = listByName(targetFs, target, cancel);
        // A destination folder that does not exist yet is empty, which is what a
        // first sync needs, and one that is a file reads the same way for the
        // folder-against-file handling above. **Anything else is not knowing**,
        // and it used to read as empty too: every source file under it became a
        // plain copy written over what was there, so FillGaps and skipNewer were
        // bypassed by a timeout. Treated as an unreadable source folder is, with
        // nothing planned under it. See MOLE-515.
        if (!targetListing.readable && targetListing.error != VfsError::NotFound
            && targetListing.error != VfsError::NotADirectory) {
            if (!cancel.isCancelled())
                unreadable.append(target.path());
            return;
        }
        const QHash<QString, FileEntry>& there = targetListing.byName;

        for (auto it = here.constBegin(); it != here.constEnd(); ++it) {
            if (cancel.isCancelled())
                return;

            const FileEntry& entry = it.value();
            const QString path = relative.isEmpty() ? entry.name : relative + QLatin1Char('/') + entry.name;

            if (!options.accepts(entry.name, entry.isHidden)) {
                steps.append(SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, target.child(entry.name),
                    path, entry.size, QStringLiteral("filtered out") });
                continue;
            }

            // A symbolic link is copied as a link and never walked into: nothing
            // is read through it and a loop -- a/loop -> a -- is one step rather
            // than a plan that grows until the kernel refuses the path. The same
            // rule a copy follows, for the reasons ADR-0092 gives.
            if (entry.isSymlink) {
                const VfsUri destination = target.child(entry.name);
                if (there.contains(entry.name)) {
                    // Comparing a link with whatever is standing there is a
                    // question Mole cannot answer usefully yet, and replacing the
                    // far end on a guess is the worse of the two mistakes.
                    steps.append(SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, destination, path, 0,
                        QStringLiteral("a symbolic link, and something is already there") });
                    continue;
                }
                steps.append(SyncPlan::Step { SyncPlan::Action::Link, entry.uri, destination, path, 0,
                    QStringLiteral("a symbolic link that is not there") });
                continue;
            }

            if (entry.isDir) {
                if (!options.recursive)
                    continue;
                const auto standing = there.constFind(entry.name);
                // A link standing where the source has a folder. On the local
                // disk a link to a folder answers isDir, so the walk used to
                // descend through it and plan copies, overwrites and -- in a
                // mirror -- deletions for whatever it points at, each one shown
                // under the destination's own path. It is not walked, and a
                // mirror leaves the link, because the source has the name. See
                // MOLE-514.
                if (standing != there.constEnd() && standing->isSymlink) {
                    steps.append(SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, target.child(entry.name),
                        path, 0,
                        QStringLiteral("a folder in the source and a symbolic link at the destination") });
                    continue;
                }

                // The two sides disagree about what this name is. Walking into it
                // planned a Copy for every child against a destination "directory"
                // that is a file -- listing one answers NotADirectory, which reads
                // as empty -- and every one of them failed at openWrite. Nothing
                // here can be carried out, so nothing here is planned, and the
                // plan says why. See MOLE-336.
                if (standing != there.constEnd() && !standing->isDir) {
                    steps.append(SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, target.child(entry.name),
                        path, 0, QStringLiteral("a folder in the source and a file at the destination") });
                    continue;
                }
                if (standing == there.constEnd()) {
                    steps.append(SyncPlan::Step { SyncPlan::Action::CreateDirectory, entry.uri,
                        target.child(entry.name), path, 0, QStringLiteral("not there") });
                }
                walk(sourceFs, entry.uri, targetFs, target.child(entry.name), options, path, cancel, steps,
                    unreadable);
                continue;
            }

            const VfsUri destination = target.child(entry.name);

            if (!there.contains(entry.name)) {
                steps.append(SyncPlan::Step { SyncPlan::Action::Copy, entry.uri, destination, path,
                    entry.size, QStringLiteral("not there") });
                continue;
            }

            const FileEntry& existing = there.value(entry.name);

            // A link standing where the source has a file: overwriting it
            // writes whatever it points at, wherever that is. Asked before the
            // folder question, because a link to a folder answers that one too.
            // See MOLE-514.
            if (existing.isSymlink) {
                steps.append(
                    SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, destination, path, entry.size,
                        QStringLiteral("a file in the source and a symbolic link at the destination") });
                continue;
            }

            // The other direction of the same disagreement, and the one that used
            // to destroy something. A folder measures 0, so the comparison said
            // "size differs" and asked for an Overwrite -- and the commit removed
            // the folder, which succeeds when it is empty, and put the file in its
            // place. Asked before the mode is consulted, because every mode has
            // to say this rather than pass over it in silence.
            //
            // A mirror does not resolve it by deleting either, tempting as that
            // is in the one mode that has a deletion to hand: the plan is sorted
            // with deletions last, so that a mirror never removes a file it is
            // about to be given back, and a delete-then-copy pair for one name
            // would be carried out the wrong way round.
            if (existing.isDir) {
                steps.append(SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, destination, path,
                    entry.size, QStringLiteral("a file in the source and a folder at the destination") });
                continue;
            }

            if (options.mode == SyncOptions::Mode::FillGaps) {
                continue; // already there; this mode never looks further
            }

            // A destination newer than its source is usually work done at the far
            // end, and overwriting it is the mistake this guard exists for.
            if (options.skipNewer && existing.modified.isValid() && entry.modified.isValid()
                && existing.modified > entry.modified.addSecs(1)) {
                steps.append(SyncPlan::Step { SyncPlan::Action::Skip, entry.uri, destination, path,
                    entry.size, QStringLiteral("newer at the destination") });
                continue;
            }

            const QString difference
                = differenceBetween(entry, existing, options, sourceFs, targetFs, cancel);
            if (!difference.isEmpty()) {
                steps.append(SyncPlan::Step {
                    SyncPlan::Action::Overwrite, entry.uri, destination, path, entry.size, difference });
            }
        }

        // Only a mirror removes anything, and only what the source does not have.
        if (options.mode != SyncOptions::Mode::Mirror)
            return;

        for (auto it = there.constBegin(); it != there.constEnd(); ++it) {
            if (cancel.isCancelled())
                return;
            if (here.contains(it.key()))
                continue;
            // A filtered-out name was never considered for copying, so deleting it
            // at the far end would be acting on a rule the user did not give.
            if (!options.accepts(it.key(), it.value().isHidden))
                continue;

            const QString path = relative.isEmpty() ? it.key() : relative + QLatin1Char('/') + it.key();
            steps.append(SyncPlan::Step { SyncPlan::Action::Delete, VfsUri {}, it.value().uri, path,
                it.value().size, QStringLiteral("not in the source"), it.value().modified });
        }
    }

} // namespace

SyncPlan SyncPlan::build(IFileSystem* sourceFs, const VfsUri& source, IFileSystem* targetFs,
    const VfsUri& target, const SyncOptions& options, const CancelToken& cancel)
{
    SyncPlan plan;
    if (!sourceFs || !targetFs)
        return plan;
    walk(sourceFs, source, targetFs, target, options, QString(), cancel, plan.m_steps, plan.m_unreadable);

    // Directories before the files that go in them, deletions last: a mirror
    // that deleted first would remove a file it was about to be given back. And
    // within one rank, by path.
    //
    // The path was the part that was missing. `walk()` hands back entries in
    // whatever order the filesystem lists them, and a stable sort by action alone
    // keeps that order -- so two previews of the same pair of folders produced the
    // same steps in different orders. A plan is a thing somebody reads before
    // agreeing to it, and one that shuffles between one look and the next cannot
    // be compared with the last look. It also made two regenerations of the user
    // guide's picture of this view differ with nothing changed. See MOLE-255.
    std::sort(plan.m_steps.begin(), plan.m_steps.end(), [](const Step& a, const Step& b) {
        const auto rank = [](Action action) {
            switch (action) {
            case Action::CreateDirectory:
                return 0;
            case Action::Copy:
            case Action::Overwrite:
                return 1;
            // After the files, because a relative link is made to point at its
            // neighbour and the neighbour should be there first.
            case Action::Link:
                return 2;
            case Action::Skip:
                return 3;
            case Action::Delete:
                return 4;
            }
            return 5;
        };
        if (rank(a.action) != rank(b.action))
            return rank(a.action) < rank(b.action);
        return a.relativePath < b.relativePath;
    });
    return plan;
}

int SyncPlan::countOf(Action action) const
{
    int count = 0;
    for (const Step& step : m_steps) {
        if (step.action == action)
            ++count;
    }
    return count;
}

qint64 SyncPlan::bytesToTransfer() const
{
    qint64 bytes = 0;
    for (const Step& step : m_steps) {
        if (step.action == Action::Copy || step.action == Action::Overwrite)
            bytes += step.bytes;
    }
    return bytes;
}

QString SyncPlan::actionLabel(Action action)
{
    switch (action) {
    case Action::CreateDirectory:
        return QStringLiteral("new folder");
    case Action::Copy:
        return QStringLiteral("copy");
    case Action::Overwrite:
        return QStringLiteral("replace");
    case Action::Link:
        return QStringLiteral("link");
    case Action::Delete:
        return QStringLiteral("delete");
    case Action::Skip:
        return QStringLiteral("skip");
    }
    return {};
}

} // namespace mole
