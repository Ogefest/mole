#include "core/vfs/backends/LocalFileSystem.h"

#include "core/vfs/PartialWrite.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStorageInfo>

#include <filesystem>
#include <system_error>

namespace mole {
namespace {

    /// A file written under a working name and moved into place when it is
    /// closed.
    ///
    /// The rename is the only instant at which the destination changes, which is
    /// what makes an interrupted write leave the previous contents alone rather
    /// than in pieces. Its failure is the write's failure — every byte arriving
    /// and the file not being there is not a success with a caveat.
    class PartialFile final : public QFile, public ICommitsOnClose
    {
    public:
        PartialFile(IFileSystem& owner, VfsUri staging, VfsUri target)
            : QFile(staging.toLocalPath())
            , m_owner(owner)
            , m_staging(std::move(staging))
            , m_target(std::move(target))
            // Looked at now, before a byte is written, because that is the only
            // moment at which "it exists" means "the caller is overwriting
            // something it knew about" rather than "something turned up".
            , m_replacing(QFileInfo::exists(m_target.toLocalPath()))
        {
        }

        ~PartialFile() override
        {
            // Destroyed without being closed is an abandoned write — cancelled,
            // or the caller gave up. What was written is not a file anybody
            // asked for, so it goes rather than being left to be puzzled over.
            if (m_committed)
                return;

            // Settled *before* anything is done to the file, because
            // QFile::remove() closes it first and close() is virtual: the call
            // arrives back in this class, finds a write that has not committed,
            // and puts it in place — renaming a cancelled copy into the name
            // somebody asked for, which is the one outcome the working name
            // exists to prevent.
            m_committed = true;
            QFile::close();
            QFile::remove();
        }

        VfsError commitError() const override { return m_error; }

        void close() override
        {
            if (m_committed) {
                QFile::close();
                return;
            }
            m_committed = true;

            const bool flushed = flush();
            // And whether the close itself worked. On NFS, a FUSE mount or a
            // volume over quota the kernel reports ENOSPC, EDQUOT or EIO for
            // bytes it had already accepted at close(2), not at write(2), and
            // the working file is then short. Nothing read that, so it was
            // renamed over the destination as a finished write. QFile records
            // a failed close as its error; anything there now is the close's,
            // the flush's having been read already. See MOLE-524.
            unsetError();
            QFile::close();
            const bool closed = error() == QFileDevice::NoError;
            if (!flushed || !closed) {
                const QString why = closed ? QString() : errorString();
                m_error = VfsError::make(VfsError::IoError,
                    why.isEmpty()
                        ? QStringLiteral("Could not finish writing %1").arg(m_target.toLocalPath())
                        : QStringLiteral("Could not finish writing %1: %2").arg(m_target.toLocalPath(), why));
                QFile::remove();
                setErrorString(m_error.message);
                return;
            }

            m_error = commitPartialWrite(m_owner, m_staging, m_target, m_replacing);
            if (m_error.isError())
                setErrorString(m_error.message);
        }

    private:
        IFileSystem& m_owner;
        VfsUri m_staging;
        VfsUri m_target;
        bool m_replacing = false;
        VfsError m_error;
        bool m_committed = false;
    };

    /// A path in the form the platform's own calls take.
    ///
    /// std::filesystem::path is char on POSIX and wchar_t on Windows, and
    /// handing it the wrong one either mangles a non-ASCII name or does not
    /// compile. QFile::encodeName is what Qt itself uses for the first, which is
    /// UTF-8 on every system Mole builds for.
    std::filesystem::path nativePath(const QString& path)
    {
#ifdef Q_OS_WIN
        return std::filesystem::path(path.toStdWString());
#else
        return std::filesystem::path(QFile::encodeName(path).toStdString());
#endif
    }

    /// The other direction, for the one call that answers with a path rather
    /// than taking one: what a link points at.
    QString pathFromNative(const std::filesystem::path& path)
    {
#ifdef Q_OS_WIN
        return QString::fromStdWString(path.wstring());
#else
        return QFile::decodeName(QByteArray::fromStdString(path.string()));
#endif
    }

    /// What an entry is, when Qt says it is neither a file nor a directory.
    ///
    /// Asked of the platform only for the entries Qt has already said are
    /// neither, which is none of them in an ordinary folder -- a listing of five
    /// thousand files pays for this on zero of them. symlink_status() rather
    /// than status(), because a link is to be reported as a link rather than as
    /// whatever it fails to point at.
    SpecialKind specialKindOf(const QString& path)
    {
        std::error_code failed;
        const std::filesystem::file_status status = std::filesystem::symlink_status(nativePath(path), failed);
        if (failed)
            return SpecialKind::Other;

        switch (status.type()) {
        case std::filesystem::file_type::symlink:
            return SpecialKind::DanglingLink;
        case std::filesystem::file_type::fifo:
            return SpecialKind::Pipe;
        case std::filesystem::file_type::socket:
            return SpecialKind::Socket;
        case std::filesystem::file_type::block:
        case std::filesystem::file_type::character:
            return SpecialKind::Device;
        default:
            return SpecialKind::Other;
        }
    }

    FileEntry entryFromInfo(const QFileInfo& info, const VfsUri& uri)
    {
        FileEntry e;
        e.name = info.fileName();
        e.uri = uri;
        e.isDir = info.isDir();
        // isSymLink() is true for three different things on Windows: an NTFS
        // symbolic link, a junction, and a .lnk shortcut -- which is not a link
        // at all. Qt separates the questions and this asks the one it means. A
        // junction is close enough to a link to follow the same rule; a shortcut
        // is a file.
        e.isSymlink = info.isSymbolicLink() || info.isJunction();
        e.isShortcut = info.isShortcut();
        e.isHidden = info.isHidden();
        // Neither a file nor a directory: a link whose target is not there, a
        // named pipe, a socket, a device node. Qt has no question for which of
        // those it is, so the platform is asked -- and only here, where the two
        // cheap questions have already ruled out everything ordinary.
        if (!info.isFile() && !info.isDir())
            e.special = specialKindOf(info.absoluteFilePath());
        e.isReadable = info.isReadable();
        e.isWritable = info.isWritable();
        e.size = info.isDir() ? 0 : info.size();
        e.modified = info.lastModified();
        // Both are left invalid where the filesystem does not keep them, which
        // is what QFileInfo already answers: birthTime is empty on filesystems
        // with no birth time, and lastRead is the mount's business. A search by
        // either has to see the absence rather than a date that means nothing.
        e.created = info.birthTime();
        e.accessed = info.lastRead();
        e.permissions = LocalFileSystem::modeString(info.permissions());
        return e;
    }

    /// Whether two names, both of which exist, are names of the same node.
    ///
    /// This is the question a rename guard actually wants. Asking whether the
    /// destination name is taken gets "yes" for a rename of report.txt to
    /// Report.txt on any volume that does not distinguish case -- the file in
    /// the way is the file being renamed.
    ///
    /// A link is excluded rather than resolved, and that is the whole reason
    /// this is not one call to canonicalFilePath(). A symbolic link and its
    /// target share a canonical path, so renaming a link onto what it points at
    /// would look like the same node and would replace the target with the link,
    /// destroying the only copy of its contents.
    bool namesTheSameNode(const QString& first, const QString& second)
    {
        const QFileInfo a(first);
        const QFileInfo b(second);
        if (a.isSymLink() || b.isSymLink())
            return false;

        const QString canonicalA = a.canonicalFilePath();
        const QString canonicalB = b.canonicalFilePath();
        return !canonicalA.isEmpty() && canonicalA == canonicalB;
    }

    /// An earlier state of a file is a thing to read, and nothing else.
    ///
    /// The kernel refuses too -- a snapshot is mounted read-only -- but it
    /// refuses with an I/O error, which reads as a fault rather than as an
    /// answer. VersionGuard cannot say it either: it stands aside for a drive
    /// that understands versions, and this one does.
    Result<void> refuseWritingToAVersion(const VfsUri& target)
    {
        if (!target.hasVersion())
            return {};
        return Result<void>::failure(VfsError::NotSupported,
            QStringLiteral("An earlier version of a file can be read and copied, not written"));
    }

    /// The class's own mapper, reached without the class name on every line.
    VfsError::Code codeForSystemError(const std::error_code& failed)
    {
        return LocalFileSystem::codeForSystemError(failed);
    }

    VfsError errorForPath(const QString& path)
    {
        const QFileInfo info(path);
        if (!info.exists())
            return VfsError::make(VfsError::NotFound, QStringLiteral("No such file: %1").arg(path));
        if (!info.isReadable())
            return VfsError::make(VfsError::AccessDenied, QStringLiteral("Access denied: %1").arg(path));
        return VfsError::make(VfsError::IoError, QStringLiteral("I/O error on %1").arg(path));
    }

} // namespace

VfsError::Code LocalFileSystem::codeForSystemError(const std::error_code& failed)
{
    if (failed == std::errc::no_such_file_or_directory)
        return VfsError::NotFound;
    if (failed == std::errc::permission_denied || failed == std::errc::operation_not_permitted)
        return VfsError::AccessDenied;
    if (failed == std::errc::directory_not_empty)
        return VfsError::NotEmpty;
    if (failed == std::errc::is_a_directory)
        return VfsError::IsADirectory;
    if (failed == std::errc::not_a_directory)
        return VfsError::NotADirectory;
    if (failed == std::errc::file_exists)
        return VfsError::AlreadyExists;
    // EXDEV is not a fault. It is the kernel saying this particular call
    // cannot express the operation -- which is exactly what NotSupported
    // means everywhere else in the VFS, and what every caller with a slower
    // way round is already watching for.
    if (failed == std::errc::cross_device_link)
        return VfsError::NotSupported;
    return VfsError::IoError;
}

QString LocalFileSystem::modeString(QFile::Permissions permissions, HostPlatform platform)
{
    // Windows has no mode. QFileInfo::permissions() synthesises something from
    // the ACL, and written out as nine characters it reads as fact -- so it is
    // offered only where it means what it says. AlertEvaluator depends on this
    // being empty rather than invented: it treats an empty string as "this drive
    // does not report permissions" and skips the reading, and a synthesised
    // value would have an alert rule firing on a mode nobody ever set.
    if (platform == HostPlatform::Windows)
        return {};

    // "rwxr-xr--", the form everyone reads permissions in. Built from Qt's
    // owner/group/other flags rather than a raw octal number so a change is
    // legible in an alert without decoding anything.
    static constexpr QFile::Permission kBits[9]
        = { QFile::ReadOwner, QFile::WriteOwner, QFile::ExeOwner, QFile::ReadGroup, QFile::WriteGroup,
              QFile::ExeGroup, QFile::ReadOther, QFile::WriteOther, QFile::ExeOther };
    static constexpr char kLetters[9] = { 'r', 'w', 'x', 'r', 'w', 'x', 'r', 'w', 'x' };

    QString out;
    out.reserve(9);
    for (int i = 0; i < 9; ++i)
        out.append(permissions.testFlag(kBits[i]) ? QLatin1Char(kLetters[i]) : QLatin1Char('-'));
    return out;
}

VfsCapabilities LocalFileSystem::capabilities() const
{
    return VfsCapability::Read | VfsCapability::Write | VfsCapability::Create | VfsCapability::Delete
        | VfsCapability::Rename | VfsCapability::MakeDirectory | VfsCapability::RandomAccessRead
        | VfsCapability::ReportsSpace | VfsCapability::ReportsAccess | VfsCapability::Symlink;
}

Result<SpaceInfo> LocalFileSystem::space(const VfsUri& target)
{
    // QStorageInfo hits the filesystem, which is why this is behind the task
    // layer: on a hung network mount the call blocks, and blocking here would
    // freeze the window if anyone were tempted to ask from the UI thread.
    const QStorageInfo storage(target.toLocalPath());
    if (!storage.isValid() || !storage.isReady()) {
        return VfsError::make(
            VfsError::NotFound, QStringLiteral("No volume is mounted at %1").arg(target.toLocalPath()));
    }

    const qint64 total = storage.bytesTotal();
    if (total <= 0) {
        // Pseudo filesystems report zero. Saying nothing beats charting a
        // drive as 0%% full when it has no size to speak of.
        return VfsError::make(VfsError::NotSupported, QStringLiteral("This volume has no size"));
    }

    SpaceInfo info;
    info.totalBytes = total;
    info.freeBytes = std::max<qint64>(0, storage.bytesAvailable());
    return info;
}

QString LocalFileSystem::snapshotRootFor(const QString& localPath) const
{
    const auto exposesSnapshots = [](const QString& root) {
        const QString directory
            = (root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')) + snapshotDirectory();
        return QFileInfo(directory).isDir();
    };

    // Up from here, and the *nearest* ancestor wins: datasets nest, and on a
    // machine whose root filesystem is one of these -- which the machine this was
    // written on is -- every path has "/" above it. Answering with the outermost
    // would index every relative path into the wrong snapshots.
    //
    // Walked every time rather than remembered. It is a handful of stat calls,
    // and a remembered answer cannot be checked for being the nearest one without
    // doing the walk that would have found it.
    QString candidate = localPath;
    while (!candidate.isEmpty()) {
        if (exposesSnapshots(candidate))
            return candidate;
        if (candidate == QLatin1String("/"))
            break;
        const int slash = candidate.lastIndexOf(QLatin1Char('/'));
        if (slash < 0)
            break;
        candidate = slash == 0 ? QStringLiteral("/") : candidate.left(slash);
    }
    return {};
}

QStringList LocalFileSystem::snapshotsUnder(const QString& root)
{
    const QString directory
        = (root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')) + snapshotDirectory();
    QStringList names = QDir(directory).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    return names;
}

bool LocalFileSystem::isASnapshotName(const QString& snapshot)
{
    // **A version token is a directory name, not a path.** It used to be spliced
    // into a path unchecked, so `?version=../../../current` in a bookmark, a
    // session or a saved set read the *current* file while every screen said it
    // was an earlier version -- which ADR-0077 calls worse than the feature not
    // existing. Nothing here asks the disk: the shape is enough, and a name that
    // is not there simply fails to open.
    // See MOLE-359.
    if (snapshot.isEmpty() || snapshot == QLatin1String(".") || snapshot == QLatin1String(".."))
        return false;
    return !snapshot.contains(QLatin1Char('/')) && !snapshot.contains(QLatin1Char('\\'));
}

QString LocalFileSystem::insideSnapshot(
    const QString& root, const QString& snapshot, const QString& localPath)
{
    if (!isASnapshotName(snapshot))
        return {};

    QString relative = localPath.mid(root.size());
    while (relative.startsWith(QLatin1Char('/')))
        relative.remove(0, 1);

    QString out = (root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')) + snapshotDirectory()
        + QLatin1Char('/') + snapshot;
    if (!relative.isEmpty())
        out += QLatin1Char('/') + relative;
    return out;
}

QString LocalFileSystem::localPathFor(const VfsUri& uri) const
{
    const QString path = uri.toLocalPath();
    if (!uri.hasVersion() || path.isEmpty())
        return path;

    // Everything below works in '/' form, which QFile and QFileInfo accept on
    // every platform -- and no platform that has a drive letter has these.
    const QString slashed = QDir::fromNativeSeparators(path);
    const QString root = snapshotRootFor(slashed);
    if (root.isEmpty())
        return {};
    return insideSnapshot(root, uri.version(), slashed);
}

Result<AccessInfo> LocalFileSystem::access(const VfsUri& target)
{
    const QString path = localPathFor(target);
    const QFileInfo info(path);
    if (!info.exists())
        return errorForPath(path);

    const auto answer = [](bool yes) { return yes ? AccessInfo::Answer::Yes : AccessInfo::Answer::No; };

    AccessInfo out;
    // isReadable/isWritable answer for *this* process, which is the question
    // that actually matters, and they answer it on Windows too -- Qt consults
    // the ACL there rather than pretending there are mode bits.
    out.read = answer(info.isReadable());
    out.write = answer(info.isWritable());
    out.createInside = info.isDir() ? answer(info.isWritable()) : AccessInfo::Answer::No;

    // Removing an entry is governed by the *parent* directory, not by the entry
    // itself -- a read-only file in a writable folder can still be deleted.
    const QFileInfo parent(info.absolutePath());
    out.remove = answer(parent.isWritable());

    // Only the owner (or root) may change a file's permissions. Qt has no
    // portable question for it, so it is left unknown rather than guessed.
    out.owner = info.owner();
    out.group = info.group();

    // Whether there is a mode string at all is one question with one answer, and
    // the listing asks the same one. It used to be guarded here and unguarded
    // there, which is two answers about the same file.
    out.nativeText = modeString(info.permissions());

    return out;
}

Result<FileEntryList> LocalFileSystem::list(const VfsUri& dir, const CancelToken& cancel)
{
    checkNotOnTheDrawingThread("list");
    const QString path = localPathFor(dir);
    if (path.isEmpty())
        return VfsError::make(VfsError::NotSupported, QStringLiteral("Not a local uri"));

    const QFileInfo dirInfo(path);
    if (!dirInfo.exists())
        return errorForPath(path);
    if (!dirInfo.isDir())
        return VfsError::make(VfsError::NotADirectory, QStringLiteral("Not a directory: %1").arg(path));

    // A directory that cannot be opened is not an empty directory, and the only
    // moment at which the two can be told apart is before the walk: QDirIterator
    // yields nothing either way and reports nothing either way. "There is
    // nothing in it" is what a mirror empties the far end on the strength of
    // (ADR-0030), what a folder-size report puts at zero, and what a move copies
    // before removing the source. Both bits, because they are two refusals: with
    // no r the names cannot be read, and with no x nothing inside can be reached
    // even when they can.
    if (!dirInfo.isReadable() || !dirInfo.isExecutable())
        return VfsError::make(VfsError::AccessDenied, QStringLiteral("Access denied: %1").arg(path));

    FileEntryList out;
    // QDir::System is what makes a named pipe, a socket, a device node and a
    // symbolic link to something that is not there appear at all. Without it Qt
    // drops them, and an entry nothing listed is an entry a move deletes without
    // ever having copied it. What to do about one is the caller's decision; not
    // being told is not a decision. See MOLE-333.
    QDirIterator it(path, QDir::AllEntries | QDir::System | QDir::Hidden | QDir::NoDotAndDotDot,
        QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        if (cancel.isCancelled())
            return VfsError::make(VfsError::Cancelled, QStringLiteral("Listing cancelled"));

        it.next();
        const QFileInfo info = it.fileInfo();
        // The version comes with the children. child() drops it on purpose --
        // nothing hands out a version of a directory -- but inside a snapshot the
        // whole tree is that state of it, and a row pointing at the current file
        // would be the silent wrong answer this is all built to avoid.
        out.append(entryFromInfo(info, dir.child(info.fileName()).withVersion(dir.version())));
    }

    return out;
}

Result<FileEntry> LocalFileSystem::stat(const VfsUri& target)
{
    checkNotOnTheDrawingThread("stat");
    const QString path = localPathFor(target);
    if (path.isEmpty())
        return VfsError::make(VfsError::NotSupported, QStringLiteral("Not a local uri"));

    const QFileInfo info(path);
    // exists() resolves the link, so a link to something that is not there
    // answered "no such file" -- for a name that is right there in its
    // directory, and that list() has reported since MOLE-333. The two disagreed,
    // and a copy asks stat() about the sources it was handed: a dangling link
    // selected on its own was refused as missing while the same link one level
    // inside a copied tree went through. See ADR-0092.
    if (!info.exists() && !info.isSymbolicLink())
        return errorForPath(path);

    return entryFromInfo(info, target);
}

Result<void> LocalFileSystem::makeDirectory(const VfsUri& target)
{
    checkNotOnTheDrawingThread("makeDirectory");
    if (Result<void> older = refuseWritingToAVersion(target); !older.ok())
        return older;
    const QString path = target.toLocalPath();
    if (path.isEmpty())
        return Result<void>::failure(VfsError::NotSupported, QStringLiteral("Not a local uri"));
    if (QFileInfo::exists(path))
        return Result<void>::failure(VfsError::AlreadyExists, QStringLiteral("Already exists: %1").arg(path));
    if (!QDir().mkpath(path))
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Cannot create %1").arg(path));
    return {};
}

Result<QString> LocalFileSystem::readLink(const VfsUri& link)
{
    checkNotOnTheDrawingThread("readLink");
    const QString path = link.toLocalPath();
    if (path.isEmpty())
        return VfsError::make(VfsError::NotSupported, QStringLiteral("Not a local uri"));

    // std::filesystem rather than QFileInfo::symLinkTarget(), which resolves the
    // target against the link's directory and hands back an absolute path. A
    // relative link copied as an absolute one still points at the right file on
    // the machine it was copied on and at nothing anywhere else, which is the
    // failure a relative link exists to avoid. See ADR-0092.
    std::error_code failed;
    const std::filesystem::path target = std::filesystem::read_symlink(nativePath(path), failed);
    if (failed) {
        // EINVAL for a name that is a file or a folder, which is the answer this
        // call exists to give; anything else is the ordinary story about a path
        // that cannot be reached at all.
        const VfsError::Code code
            = failed == std::errc::invalid_argument ? VfsError::NotALink : codeForSystemError(failed);
        return VfsError::make(code,
            QStringLiteral("Cannot read the link %1: %2")
                .arg(path, QString::fromStdString(failed.message())));
    }
    return pathFromNative(target);
}

Result<void> LocalFileSystem::makeLink(const VfsUri& link, const QString& target)
{
    checkNotOnTheDrawingThread("makeLink");
    if (Result<void> older = refuseWritingToAVersion(link); !older.ok())
        return older;
    const QString path = link.toLocalPath();
    if (path.isEmpty())
        return Result<void>::failure(VfsError::NotSupported, QStringLiteral("Not a local uri"));
    // symlink_status() rather than exists(): a name holding a link to nothing is
    // a name that is taken, and exists() resolves the link and says it is free.
    // A status that could not be read at all is left to the call below, so the
    // message comes from the platform rather than from a guess here.
    std::error_code taken;
    const std::filesystem::file_status standing = std::filesystem::symlink_status(nativePath(path), taken);
    if (std::filesystem::exists(standing))
        return Result<void>::failure(VfsError::AlreadyExists, QStringLiteral("Already exists: %1").arg(path));

    const std::filesystem::path to = nativePath(target);
    // Windows keeps two kinds of symbolic link and wants to be told which at
    // creation time; POSIX has one and both calls do the same thing there. The
    // question is asked of the target, resolved against the link's own directory
    // the way the kernel will resolve it -- and a target that is not there yet
    // gets a file link, which is the only answer available and the right one for
    // the ordinary case of a link whose target has not been copied over yet.
    const std::filesystem::path resolved = to.is_absolute() ? to : nativePath(path).parent_path() / to;
    std::error_code unknown;
    std::error_code failed;
    if (std::filesystem::is_directory(resolved, unknown))
        std::filesystem::create_directory_symlink(to, nativePath(path), failed);
    else
        std::filesystem::create_symlink(to, nativePath(path), failed);
    if (failed) {
        return Result<void>::failure(codeForSystemError(failed),
            QStringLiteral("Cannot point %1 at %2: %3")
                .arg(path, target, QString::fromStdString(failed.message())));
    }
    return {};
}

Result<void> LocalFileSystem::remove(const VfsUri& target, bool recursive, const CancelToken& cancel)
{
    if (cancel.isCancelled())
        return Result<void>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    checkNotOnTheDrawingThread("remove");
    if (Result<void> older = refuseWritingToAVersion(target); !older.ok())
        return older;
    const QString path = target.toLocalPath();
    if (path.isEmpty())
        return Result<void>::failure(VfsError::NotSupported, QStringLiteral("Not a local uri"));

    const QFileInfo info(path);
    // A link is a name, and removing the name is the whole job. Asked whether it
    // is a directory, a link to one says yes -- so a recursive delete that looks
    // no further walks through it and empties whatever it points at, which is
    // how deleting a scratch folder takes a home directory with it. Checked
    // before existence as well, because a link whose target is gone does not
    // "exist" and still has to be removable.
    if (info.isSymLink()) {
        if (!QFile::remove(path))
            return Result<void>::failure(VfsError::IoError, QStringLiteral("Cannot remove %1").arg(path));
        return {};
    }

    if (!info.exists())
        return Result<void>::failure(VfsError::NotFound, QStringLiteral("No such file: %1").arg(path));

    if (info.isDir()) {
        QDir dir(path);
        if (recursive) {
            if (!dir.removeRecursively())
                return Result<void>::failure(
                    VfsError::IoError, QStringLiteral("Cannot remove directory %1").arg(path));
        } else {
            // Through std::filesystem for the errno. QDir::rmdir() answers only
            // yes or no, and this used to report every refusal as "Directory not
            // empty" -- so a directory somebody lacked permission on, or one on
            // a read-only mount, said the one thing that was not true. And
            // NotEmpty is a code callers act on: resolveConflict() branches on
            // it. See MOLE-373.
            std::error_code failed;
            std::filesystem::remove(std::filesystem::path(path.toStdString()), failed);
            if (failed) {
                return Result<void>::failure(codeForSystemError(failed),
                    QStringLiteral("Cannot remove directory %1: %2")
                        .arg(path, QString::fromLocal8Bit(failed.message().c_str())));
            }
        }
        return {};
    }

    if (!QFile::remove(path))
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Cannot remove %1").arg(path));
    return {};
}

Result<void> LocalFileSystem::rename(const VfsUri& from, const VfsUri& to, const CancelToken& cancel)
{
    if (cancel.isCancelled())
        return Result<void>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    checkNotOnTheDrawingThread("rename");
    if (Result<void> older = refuseWritingToAVersion(from); !older.ok())
        return older;
    if (Result<void> older = refuseWritingToAVersion(to); !older.ok())
        return older;
    const QString src = from.toLocalPath();
    const QString dst = to.toLocalPath();
    if (src.isEmpty() || dst.isEmpty())
        return Result<void>::failure(VfsError::NotSupported, QStringLiteral("Not a local uri"));
    // Something being there is only a collision when it is something else. On a
    // case-insensitive volume -- every NTFS one, and an APFS one by default --
    // renaming report.txt to Report.txt finds the file being renamed sitting in
    // its own way, and there was no way to make it happen at all.
    //
    // The check itself cannot simply go: POSIX rename() overwrites the
    // destination silently, and this is what stops a rename destroying a file
    // nobody mentioned.
    if (QFileInfo::exists(dst) && !namesTheSameNode(src, dst))
        return Result<void>::failure(VfsError::AlreadyExists, QStringLiteral("Already exists: %1").arg(dst));
    // Not QFile::rename, which does not fail when the two ends are on different
    // filesystems: for a regular file it opens the destination truncating, copies
    // it in 4 KiB blocks and removes the source. A move onto another mount -- a
    // tmpfs /tmp, a bind mount, a USB stick, any volume SystemVolumes did not
    // list as a drive of its own -- would then be a transfer with no working name
    // (ADR-0020, ADR-0021), no arrival weighing (ADR-0016), no short-read guard
    // (ADR-0027), no cancellation and no progress, leaving a truncated file under
    // the final name if the process died half way. A directory got no copy at all
    // and simply failed, as IoError, which reads as a fault rather than as an
    // answer.
    //
    // rename(2) says EXDEV for both, which becomes NotSupported -- the one kind
    // TransferTask's rename shortcut already stands down for. See MOLE-334.
    std::error_code failed;
    std::filesystem::rename(nativePath(src), nativePath(dst), failed);
    if (failed) {
        return Result<void>::failure(codeForSystemError(failed),
            QStringLiteral("Cannot rename %1 to %2: %3")
                .arg(src, dst, QString::fromStdString(failed.message())));
    }
    return {};
}

Result<void> LocalFileSystem::replace(const VfsUri& from, const VfsUri& to, const CancelToken& cancel)
{
    if (cancel.isCancelled())
        return Result<void>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    if (Result<void> older = refuseWritingToAVersion(from); !older.ok())
        return older;
    if (Result<void> older = refuseWritingToAVersion(to); !older.ok())
        return older;
    const QString src = from.toLocalPath();
    const QString dst = to.toLocalPath();
    if (src.isEmpty() || dst.isEmpty())
        return Result<void>::failure(VfsError::NotSupported, QStringLiteral("Not a local uri"));

    // One step is only on offer between two things of the same kind: no
    // filesystem puts a directory over a file, or a file over a directory, in a
    // single operation. Asked here rather than read out of an errno afterwards,
    // because the answer differs by platform and a wrong guess would fall back
    // in a case that had really failed. Where one step is not available there is
    // no atomicity to lose, so it gets the two-step every protocol backend uses.
    const QFileInfo arriving(src);
    const QFileInfo standing(dst);
    if (standing.exists() && arriving.isDir() != standing.isDir())
        return IFileSystem::replace(from, to);

    // rename(2) replaces the destination with no instant in between at which the
    // name has nothing at it, which is the entire point of this method existing.
    // std::filesystem::rename is required to behave that way, and on Windows the
    // standard library is the one on the hook for it -- so there is no #ifdef
    // here beyond the path encoding, which is wide characters there and bytes
    // everywhere else. See ADR-0087.
    std::error_code failed;
    std::filesystem::rename(nativePath(src), nativePath(dst), failed);
    if (failed) {
        // Nothing was moved and nothing was removed, so the destination is
        // whatever it was before this was called. That is the difference the
        // method exists for, and it is worth the message saying which two names
        // it was about.
        return Result<void>::failure(codeForSystemError(failed),
            QStringLiteral("Cannot put %1 in place of %2: %3")
                .arg(src, dst, QString::fromStdString(failed.message())));
    }
    return {};
}

Result<std::unique_ptr<QIODevice>> LocalFileSystem::openRead(
    const VfsUri& target, qint64, const CancelToken& cancel)
{
    if (cancel.isCancelled()) {
        return Result<std::unique_ptr<QIODevice>>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    }
    checkNotOnTheDrawingThread("openRead");
    const QString path = localPathFor(target);
    // Empty means localPathFor() could not place it: a uri asking for an earlier
    // version of a file that sits under no snapshot root. It used to fall
    // through to errorForPath(""), which answers NotFound with the message "No
    // such file: " and nothing after the colon. See MOLE-373.
    if (path.isEmpty()) {
        return VfsError::make(VfsError::NotFound,
            target.hasVersion() ? QStringLiteral("There is no snapshot of %1 to read an earlier version from")
                                      .arg(target.path())
                                : QStringLiteral("%1 is not a local path").arg(target.toString()));
    }

    // Not everything with a name is a stream of bytes. Opening a named pipe for
    // reading waits for whoever is going to write to it -- which for a search, a
    // hash or a copy is for ever -- and a device node hands back something that
    // is not a file at all. The listing has shown these since MOLE-333, so this
    // is the first point at which anything can reach one, and one refusal here
    // covers every reader above rather than each of them learning the lesson.
    const QFileInfo info(path);
    if (info.exists() && !info.isFile() && !info.isDir()) {
        return VfsError::make(VfsError::NotSupported,
            QStringLiteral("%1 is %2 and cannot be read as a file").arg(path, describe(specialKindOf(path))));
    }
    // A directory, said by name. QFile::open() fails on one and errorForPath()
    // then answered IoError, where MemoryFileSystem -- and the conformance suite
    // that holds both to the same answers -- says IsADirectory. See MOLE-373.
    if (info.isDir())
        return VfsError::make(VfsError::IsADirectory, QStringLiteral("%1 is a directory").arg(path));

    auto file = std::make_unique<QFile>(path);
    if (!file->open(QIODevice::ReadOnly))
        return errorForPath(path);
    return Result<std::unique_ptr<QIODevice>>(std::move(file));
}

Result<std::unique_ptr<QIODevice>> LocalFileSystem::openWrite(
    const VfsUri& target, qint64, const CancelToken& cancel)
{
    if (cancel.isCancelled()) {
        return Result<std::unique_ptr<QIODevice>>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    }
    checkNotOnTheDrawingThread("openWrite");
    if (Result<void> older = refuseWritingToAVersion(target); !older.ok())
        return older.error();

    // A folder is not an old version of a file, and nothing below can tell the
    // two apart: PartialFile reads QFileInfo::exists() as "the caller is
    // overwriting something it knew about", and the commit then removed the
    // directory -- which succeeds when it is empty -- and renamed the file into
    // its place. A non-empty one failed with NotEmpty and a message about rmdir.
    // A link is left to the commit path, which replaces the name rather than
    // writing through it (ADR-0092). See MOLE-336.
    if (VfsError standing = refuseWritingOntoAFolder(*this, target); standing.isError())
        return standing;

    // Under a working name until it is finished, and renamed into place at the
    // end. See ADR-0021.
    //
    // Writing straight to the destination was two faults rather than one. A
    // process killed part way through left half a file under the name somebody
    // asked for, indistinguishable from a file that was simply that size — and
    // Truncate had already destroyed whatever was there before the first byte of
    // the replacement arrived, so an interrupted overwrite lost the original as
    // well as failing to produce the new one.
    const VfsUri staging = partialWriteOf(target);
    auto file = std::make_unique<PartialFile>(*this, staging, target);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return VfsError::make(VfsError::IoError,
            QStringLiteral("Cannot write %1: %2").arg(target.toLocalPath(), file->errorString()));
    }
    return Result<std::unique_ptr<QIODevice>>(std::move(file));
}

Result<QStringList> LocalFileSystem::askWhatIsOffered(const VfsUri& target, const CancelToken&)
{
    const QString path = QDir::fromNativeSeparators(target.toLocalPath());
    if (path.isEmpty())
        return QStringList();

    // Say nothing where there is nothing. A filesystem without snapshots, or a
    // folder outside any dataset that exposes them, contributes no action at all
    // -- which is most drives on most machines, and they pay a handful of stat
    // calls once for the whole life of the mount.
    const QString root = snapshotRootFor(path);
    if (root.isEmpty())
        return QStringList();

    // And a root that is keeping none is a root with nothing to offer, which is
    // not the same thing as not being one. A dataset with the directory and no
    // snapshots in it is the ordinary state of a machine that has the feature
    // switched on and has never used it.
    if (snapshotsUnder(root).isEmpty())
        return QStringList();
    return QStringList { versionsActionId() };
}

FileActionList LocalFileSystem::actionsFor(const VfsUri& target, const FileEntry& entry)
{
    // What is on offer is about a file. A directory's earlier state is reached by
    // opening an earlier state of a file inside it, which is the same journey.
    if (entry.isDir || target.hasVersion())
        return {};

    const QString path = QDir::fromNativeSeparators(target.toLocalPath());
    if (path.isEmpty())
        return {};
    const QString root = snapshotRootFor(path);
    if (root.isEmpty())
        return {};

    // Offered only where there is something to offer, so the first snapshot that
    // has this file settles it. A file that has been there a while is in the
    // newest one and this is a single stat; a file that is in none of them costs
    // one per snapshot, once, to answer no.
    const QStringList snapshots = snapshotsUnder(root);
    for (const QString& snapshot : snapshots) {
        if (QFileInfo::exists(insideSnapshot(root, snapshot, path))) {
            return { FileAction {
                versionsActionId(), QStringLiteral("Earlier versions"), true, FileActionKind::Uris } };
        }
    }
    return {};
}

Result<FileActionOutcome> LocalFileSystem::invoke(
    const QString& id, const VfsUri& target, const CancelToken& cancel)
{
    if (id != versionsActionId())
        return IFileSystem::invoke(id, target, cancel);

    const QString path = QDir::fromNativeSeparators(target.toLocalPath());
    const QString root = path.isEmpty() ? QString() : snapshotRootFor(path);
    if (root.isEmpty()) {
        return VfsError::make(
            VfsError::NotSupported, QStringLiteral("Nothing here keeps earlier states of a file"));
    }

    QList<VfsUri> found;
    for (const QString& snapshot : snapshotsUnder(root)) {
        // Reaching into a snapshot can be slow the first time, because the
        // filesystem may have work to do before it answers. Polled between
        // snapshots rather than trusted to be quick.
        if (cancel.isCancelled())
            return VfsError::make(VfsError::Cancelled, QStringLiteral("Cancelled"));
        if (QFileInfo::exists(insideSnapshot(root, snapshot, path)))
            found.append(target.withVersion(snapshot));
    }

    if (found.isEmpty()) {
        return VfsError::make(VfsError::NotFound,
            QStringLiteral("No snapshot here keeps an earlier state of %1").arg(target.fileName()));
    }
    return FileActionOutcome::fromUris(found);
}

Result<QStringList> LocalFileSystem::entriesWithActions(const VfsUri& dir, const CancelToken& cancel)
{
    const QString path = QDir::fromNativeSeparators(dir.toLocalPath());
    const QString root = path.isEmpty() ? QString() : snapshotRootFor(path);
    if (root.isEmpty())
        return QStringList();

    // One pass per snapshot, not one per file. That is what makes the marks
    // possible at all: a folder of five thousand files costs as many readdirs as
    // there are snapshots, which is a number nobody has five thousand of.
    QSet<QString> named;
    for (const QString& snapshot : snapshotsUnder(root)) {
        if (cancel.isCancelled())
            return VfsError::make(VfsError::Cancelled, QStringLiteral("Cancelled"));

        const QDir inside(insideSnapshot(root, snapshot, path));
        if (!inside.exists())
            continue;
        const QStringList entries
            = inside.entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDir::NoSort);
        for (const QString& name : entries)
            named.insert(name);
    }

    QStringList out(named.begin(), named.end());
    out.sort();
    return out;
}

FileSystemPtr LocalFileSystemFactory::create(const QVariantMap&, QString*)
{
    return std::make_shared<LocalFileSystem>();
}

} // namespace mole
