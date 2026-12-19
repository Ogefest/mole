#include "core/tasks/Extraction.h"

#include <QHash>

#include <algorithm>

namespace mole::extraction {
namespace {

    /// One drive over several archives, handing each uri to the archive its
    /// authority names.
    ///
    /// Because a transfer reads through one source drive, and an extraction of
    /// three archives is one job rather than three. Every archive mount has the
    /// same scheme and its own authority -- the authority *is* the archive's path
    /// -- so the uri already says which drive it belongs to. Reading only: it is
    /// a source, and anything else is refused the way IFileSystem refuses it.
    class ArchivesAsOneSource final : public IFileSystem
    {
    public:
        explicit ArchivesAsOneSource(const QList<Item>& items)
        {
            for (const Item& item : items) {
                if (m_scheme.isEmpty())
                    m_scheme = item.root.scheme();
                m_drives.insert(item.root.authority(), item.archive);
            }
        }

        QString scheme() const override { return m_scheme; }

        /// What every one of them can do, which for archives is all the same.
        VfsCapabilities capabilities() const override
        {
            VfsCapabilities all
                = VfsCapability::Read | VfsCapability::RandomAccessRead | VfsCapability::Symlink;
            for (const FileSystemPtr& drive : m_drives)
                all &= drive->capabilities();
            return all;
        }

        Result<FileEntryList> list(const VfsUri& dir, const CancelToken& cancel) override
        {
            if (const FileSystemPtr drive = driveFor(dir))
                return drive->list(dir, cancel);
            return unknown(dir);
        }
        Result<FileEntry> stat(const VfsUri& target) override
        {
            if (const FileSystemPtr drive = driveFor(target))
                return drive->stat(target);
            return unknown(target);
        }
        Result<QString> readLink(const VfsUri& link) override
        {
            if (const FileSystemPtr drive = driveFor(link))
                return drive->readLink(link);
            return unknown(link);
        }
        Result<std::unique_ptr<QIODevice>> openRead(
            const VfsUri& target, qint64 expectedSize = -1, const CancelToken& cancel = {}) override
        {
            if (const FileSystemPtr drive = driveFor(target))
                return drive->openRead(target, expectedSize, cancel);
            return unknown(target);
        }
        bool needsPassphrase(const VfsUri& target) override
        {
            const FileSystemPtr drive = driveFor(target);
            return drive && drive->needsPassphrase(target);
        }

    private:
        FileSystemPtr driveFor(const VfsUri& uri) const { return m_drives.value(uri.authority()); }
        static VfsError unknown(const VfsUri& uri)
        {
            return VfsError::make(VfsError::NotFound,
                QStringLiteral("Not in any archive being unpacked: %1").arg(uri.toString()));
        }

        QString m_scheme;
        QHash<QString, FileSystemPtr> m_drives;
    };

} // namespace

QString folderNameFor(const QString& archiveFileName, const QStringList& suffixes)
{
    QString base = archiveFileName;
    // As many as there are, and only while something is left in front of them:
    // `photos.tar.gz` loses both, `notes.txt.gz` only the one, and a file called
    // `.zip` -- or `zip` -- keeps its whole name rather than becoming nothing.
    for (;;) {
        const int dot = base.lastIndexOf(QLatin1Char('.'));
        if (dot <= 0)
            break;
        const QString suffix = base.mid(dot + 1);
        const bool known
            = std::any_of(suffixes.cbegin(), suffixes.cend(), [&suffix](const QString& candidate) {
                  return candidate.compare(suffix, Qt::CaseInsensitive) == 0;
              });
        if (!known)
            break;
        base.truncate(dot);
    }
    return base;
}

QString freeName(const QString& wanted, const std::function<bool(const QString&)>& taken)
{
    if (!taken(wanted))
        return wanted;
    // Bounded, because an answer that is "taken" for ever would otherwise spin.
    for (int n = 2; n < 10000; ++n) {
        const QString candidate = QStringLiteral("%1 (%2)").arg(wanted).arg(n);
        if (!taken(candidate))
            return candidate;
    }
    return wanted;
}

TransferTask* makeTask(const Request& request)
{
    if (request.items.isEmpty() || !request.targetFileSystem)
        return nullptr;

    TransferTask::Request copy;
    copy.sourceFileSystem = request.items.size() == 1 ? request.items.first().archive
                                                      : std::make_shared<ArchivesAsOneSource>(request.items);
    copy.targetFileSystem = request.targetFileSystem;
    copy.targetDirectory = request.targetDirectory;
    copy.mode = TransferTask::Mode::Copy;
    copy.onConflict = request.onConflict;
    copy.title = request.items.size() == 1
        ? QStringLiteral("Extract %1").arg(request.items.first().archiveName)
        : QStringLiteral("Extract %1 archives").arg(request.items.size());
    for (const Item& item : request.items) {
        // The root of an archive has no name of its own, which is exactly why it
        // is given one: it arrives as the folder, and everything in it under that.
        copy.sources.append(item.root);
        copy.arrivalNames.insert(item.root.toString(), item.folderName);
    }
    return new TransferTask(copy);
}

} // namespace mole::extraction
