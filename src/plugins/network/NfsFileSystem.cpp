#include "plugins/network/NfsFileSystem.h"

#include "core/vfs/PartialWrite.h"
#include "core/vfs/PathWords.h"

#include <QDateTime>
#include <QHash>
#include <QIODevice>

#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <nfsc/libnfs.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace mole {
namespace {

    constexpr QChar kSeparator = QLatin1Char('/');

    /// How long one remote procedure call may take before the connection is
    /// declared dead. libnfs takes milliseconds and rounds to whole seconds.
    ///
    /// The same twenty seconds the HTTP transport gives a socket, and for the
    /// same reason: it is long enough that a busy server is not mistaken for a
    /// dead one, and short enough that a dead one does not hold a copy open all
    /// afternoon. Without it libnfs waits for the kernel, which on a silently
    /// dropped connection means minutes.
    constexpr int kRpcPatienceMs = 20000;

    /// How many mounted connections to keep for a server nothing is using.
    /// Mounting is two round trips, so throwing every connection away would make
    /// a directory walk pay for one per directory; keeping all of them would hold
    /// a socket open for every file that was ever read at once.
    constexpr int kIdleMountsKept = 4;

    /// A single read is asked for a megabyte at a time. libnfs's read returns
    /// `int`, and a caller that asks for more than a protocol read can carry gets
    /// a short answer anyway -- so the limit is stated here rather than left to be
    /// discovered.
    constexpr qint64 kReadChunkBytes = 1 << 20;

    /// libnfs 6.0 swapped the last two arguments of its read and write, and it
    /// swapped them into POSIX order: `(buf, count)` where 5.x took
    /// `(count, buf)`. Both are still called `nfs_read`, so there is no version to
    /// test for and nothing at all to notice until a compiler with the other
    /// header refuses the call -- which is how this was found: everything here is
    /// built against 5.0 and the current Fedora carries 6.0.
    ///
    /// Asked of the declaration rather than of a version macro. libnfs has no
    /// header macro that moves with this, and a version number read out of
    /// pkg-config would put the answer in the build system for a question the
    /// compiler can answer exactly. The template parameters are what makes it
    /// work: a discarded `if constexpr` branch is only left uninstantiated inside
    /// a template. See MOLE-389.
    /// Whether this libnfs takes its read arguments in POSIX order, which is what
    /// separates 6.x from 5.x. See NfsFileSystem::libraryReadsTheLoginName().
    template<typename Context, typename Handle>
    constexpr bool readsInPosixOrder()
    {
        return requires(Context context, Handle handle, void* buffer, size_t count) {
            nfs_read(context, handle, buffer, count);
        };
    }

    template<typename Context, typename Handle>
    int nfsRead(Context context, Handle handle, char* data, uint64_t want)
    {
        if constexpr (requires { nfs_read(context, handle, static_cast<void*>(data), size_t(want)); })
            return nfs_read(context, handle, data, want);
        else
            return nfs_read(context, handle, want, data);
    }

    template<typename Context, typename Handle>
    int nfsWrite(Context context, Handle handle, const char* data, uint64_t want)
    {
        if constexpr (requires { nfs_write(context, handle, static_cast<const void*>(data), size_t(want)); })
            return nfs_write(context, handle, data, want);
        else
            return nfs_write(context, handle, want, data);
    }

    /// Whether this is the server answering a question about a file, rather than
    /// the connection underneath failing.
    ///
    /// The difference decides whether the context can be used again. libnfs keeps
    /// one TCP connection per context, and once that has gone every later call on
    /// it answers with the same failure -- so a broken one has to be closed
    /// rather than handed back to the pool, or the drive stays broken until Mole
    /// is restarted.
    bool isAnAnswerRatherThanABrokenConnection(int code)
    {
        switch (code) {
        case ENOENT:
        case EEXIST:
        case EACCES:
        case EPERM:
        case ENOTEMPTY:
        case ENOTDIR:
        case EISDIR:
        case EINVAL:
        case ENOSPC:
        case EDQUOT:
        case EROFS:
        case ENAMETOOLONG:
        case EXDEV:
            return true;
        default:
            return false;
        }
    }

    /// libnfs answers with a negative errno and keeps a sentence about what
    /// actually happened on the context. Both are worth having: the errno is what
    /// the interface can act on, the sentence is what a person can.
    VfsError errorFromNfs(int rc, nfs_context* context, const QString& what)
    {
        const int code = rc < 0 ? -rc : rc;
        const char* said = context ? nfs_get_error(context) : nullptr;
        const QString detail
            = said && *said ? QString::fromUtf8(said) : QString::fromLocal8Bit(std::strerror(code));

        switch (code) {
        case ENOENT:
            return VfsError::make(VfsError::NotFound, QStringLiteral("%1: there is nothing there").arg(what));
        case EACCES:
        case EPERM:
            return VfsError::make(VfsError::AccessDenied,
                QStringLiteral("%1: the export does not allow that (%2)").arg(what, detail));
        case EEXIST:
            return VfsError::make(
                VfsError::AlreadyExists, QStringLiteral("%1: there is already something there").arg(what));
        case ENOTEMPTY:
            return VfsError::make(
                VfsError::NotEmpty, QStringLiteral("%1: the directory is not empty").arg(what));
        case ENOTDIR:
            return VfsError::make(
                VfsError::NotADirectory, QStringLiteral("%1: that is not a directory").arg(what));
        case EISDIR:
            return VfsError::make(
                VfsError::IsADirectory, QStringLiteral("%1: that is a directory").arg(what));
        case ENOSPC:
        case EDQUOT:
            return VfsError::make(VfsError::IoError, QStringLiteral("%1: the export is full").arg(what));
        case ECONNREFUSED:
        case EHOSTUNREACH:
        case ENETUNREACH:
        case ETIMEDOUT:
        case ECONNRESET:
        case EPIPE:
            return VfsError::make(VfsError::NetworkError,
                QStringLiteral("%1: the server did not answer (%2)").arg(what, detail));
        default:
            break;
        }
        return VfsError::make(VfsError::IoError, QStringLiteral("%1: %2").arg(what, detail));
    }

    /// Mounted connections nothing is using, one bag per server-and-export.
    struct MountPool
    {
        std::mutex guard;
        std::vector<nfs_context*> idle;
    };

    std::mutex& poolsGuard()
    {
        static std::mutex only;
        return only;
    }

    /// Deliberately never destroyed, and a raw `new` rather than a plain static for
    /// that reason: the pools it holds outlive every lease, and a hash destroyed at
    /// static-destruction time would throw away the only handle to them while a task
    /// thread could still be holding one. Keeping the handle in the data segment is
    /// also what makes the intent legible to LeakSanitizer, whose check runs after
    /// static destructors -- a destroyed hash left the pools genuinely unreachable
    /// and reported as leaked, together with any idle context they still held.
    QHash<QString, MountPool*>& pools()
    {
        static auto* all = new QHash<QString, MountPool*>;
        return *all;
    }

    /// The pool for one mount. Pools themselves are never freed -- there is one
    /// per server-and-export a session ever touched, and a stable address is what
    /// lets a lease hand its context back without holding a lock the whole time.
    MountPool& poolFor(const QString& key)
    {
        const std::lock_guard<std::mutex> lock(poolsGuard());
        MountPool*& pool = pools()[key];
        if (!pool)
            pool = new MountPool;
        return *pool;
    }

    nfs_context* mountFresh(const NfsSettings& settings, VfsError* failure)
    {
        // Before the call, because there is nothing to check after it: on
        // libnfs 6.0 in a session with no login name, nfs_init_context() strdup()s
        // a null pointer and the process is gone. See MOLE-411.
        if (const VfsError refused = NfsFileSystem::whyThereIsNoNfsHere(
                NfsFileSystem::sessionHasALoginName(), NfsFileSystem::libraryReadsTheLoginName());
            refused.isError()) {
            if (failure)
                *failure = refused;
            return nullptr;
        }

        nfs_context* context = nfs_init_context();
        if (!context) {
            if (failure)
                *failure = VfsError::make(
                    VfsError::IoError, QStringLiteral("there is no memory for another NFS connection"));
            return nullptr;
        }

        nfs_set_timeout(context, kRpcPatienceMs);
        // One reconnect, not endless: a connection that dropped once is worth
        // rebuilding, and a server that keeps dropping it should be reported
        // rather than retried behind the caller's back for ever.
        nfs_set_autoreconnect(context, 1);
        // Left at the ids this process runs as unless somebody says otherwise --
        // see the note on NfsSettings for why this is not authentication.
        if (settings.uid >= 0)
            nfs_set_uid(context, settings.uid);
        if (settings.gid >= 0)
            nfs_set_gid(context, settings.gid);

        const QByteArray host = settings.host.toUtf8();
        const QByteArray exported = settings.exportPath.toUtf8();
        const int rc = nfs_mount(context, host.constData(), exported.constData());
        if (rc < 0) {
            // The whole error, code included. This kept only the message and
            // every caller then reported NetworkError -- so an export that
            // refuses this client (EACCES) read as "the server did not answer",
            // and the sidebar treated a permissions problem as an unreachable
            // drive. See MOLE-373.
            if (failure) {
                *failure = errorFromNfs(rc, context, QStringLiteral("Mounting %1").arg(settings.exportPath));
                // A mount that failed without a diagnosis is a server that is
                // not answering: there is no file yet to have an I/O error on,
                // and libnfs answers a refused connection with an empty error
                // string. A mount refused with EACCES keeps its own code, which
                // is the whole point of carrying one -- that is the export
                // saying no rather than the network failing.
                if (failure->code == VfsError::IoError)
                    failure->code = VfsError::NetworkError;
            }
            nfs_destroy_context(context);
            return nullptr;
        }
        return context;
    }

} // namespace

QString NfsSettings::mountKey() const
{
    // Everything the mount depends on, and nothing that does not: two drives
    // rooted at different folders inside one export are the same connection.
    return QStringLiteral("%1\n%2\n%3\n%4").arg(host, exportPath).arg(uid).arg(gid);
}

NfsFileSystem::Mount::Mount(const NfsSettings& settings)
    : m_key(settings.mountKey())
{
    MountPool& pool = poolFor(m_key);
    {
        const std::lock_guard<std::mutex> lock(pool.guard);
        if (!pool.idle.empty()) {
            m_context = pool.idle.back();
            pool.idle.pop_back();
            return;
        }
    }
    m_context = mountFresh(settings, &m_failure);
}

NfsFileSystem::Mount::~Mount()
{
    giveBack();
}

NfsFileSystem::Mount::Mount(Mount&& other) noexcept
    : m_key(std::move(other.m_key))
    , m_context(other.m_context)
    , m_reusable(other.m_reusable)
    , m_failure(std::move(other.m_failure))
{
    other.m_context = nullptr;
}

NfsFileSystem::Mount& NfsFileSystem::Mount::operator=(Mount&& other) noexcept
{
    if (this == &other)
        return *this;
    giveBack();
    m_key = std::move(other.m_key);
    m_context = other.m_context;
    m_reusable = other.m_reusable;
    m_failure = std::move(other.m_failure);
    other.m_context = nullptr;
    return *this;
}

void NfsFileSystem::Mount::giveBack()
{
    if (!m_context)
        return;
    nfs_context* context = m_context;
    m_context = nullptr;

    if (m_reusable) {
        MountPool& pool = poolFor(m_key);
        const std::lock_guard<std::mutex> lock(pool.guard);
        if (pool.idle.size() < size_t(kIdleMountsKept)) {
            pool.idle.push_back(context);
            return;
        }
    }
    nfs_destroy_context(context);
}

bool NfsFileSystem::sessionHasALoginName()
{
    // `getlogin()` and nothing else, because that is the one libnfs reads.
    // USER and LOGNAME are set in most of the places this crashes and make no
    // difference; getpwuid(getuid()) names the account there too, and libnfs
    // does not ask it. See MOLE-411.
    const char* name = getlogin();
    return name != nullptr && *name != '\0';
}

bool NfsFileSystem::libraryReadsTheLoginName()
{
    // **Asked of the declaration, like nfsRead() above, because libnfs publishes
    // no version anybody can read.** `nfs_get_version()` is the NFS protocol
    // version of a connected share, there is no LIBNFS_VERSION macro, and a
    // number out of pkg-config would put the answer in the build system for a
    // question the compiler can settle exactly. What separates the two families
    // is the argument order of nfs_read: 6.x takes POSIX order.
    //
    // So this says "6.x" where the fault is known in 6.0.x. That is deliberate
    // and it is the conservative direction: a 6.1 that fixes rpc_set_username
    // would be refused here for no reason, and the refusal names the version
    // family so whoever sees it can narrow this line -- where the other error
    // would be a segfault nobody can catch.
    //
    // Through a template, for the reason nfsRead() is one: a requires-expression
    // in an ordinary function is checked where it is written, and a call the
    // other header refuses is a compiler error rather than a false answer. Naming
    // the two handle types as parameters is what defers it to instantiation.
    return readsInPosixOrder<nfs_context*, nfsfh*>();
}

VfsError NfsFileSystem::whyThereIsNoNfsHere(bool haveLoginName, bool libraryReadsIt)
{
    if (haveLoginName || !libraryReadsIt)
        return {};

    // The sentence says all three things somebody needs: what is missing, which
    // library does this, and what to do about it. A refusal that only says
    // "unavailable" sends whoever reads it looking at their server.
    return VfsError::make(VfsError::NotSupported,
        QStringLiteral("NFS is unavailable in this session: libnfs 6.x reads the login name from "
                       "getlogin(), which answers nothing here -- in a container, under a service, "
                       "or in any session with no terminal -- and crashes rather than saying so. Run "
                       "Mole from a login session, or build against libnfs 5.x."));
}

void NfsFileSystem::forgetPooledMounts()
{
    QList<MountPool*> known;
    {
        const std::lock_guard<std::mutex> lock(poolsGuard());
        known = pools().values();
    }
    for (MountPool* pool : known) {
        const std::lock_guard<std::mutex> lock(pool->guard);
        for (nfs_context* context : pool->idle)
            nfs_destroy_context(context);
        pool->idle.clear();
    }
}

namespace {

    /// A file on the export, as a QIODevice.
    ///
    /// It holds its connection for as long as it is open, which is the point: the
    /// handle inside is only meaningful to the context it was opened on, and the
    /// thread that reads a file is not always the one that opened it.
    class NfsFile final : public QIODevice, public ICommitsOnClose
    {
    public:
        /// `drive` is held for as long as the device, as every device a backend
        /// hands out holds its drive: a write commits through it on close, and
        /// a holder that keeps the device and closes it after an unmount used to
        /// commit through a destroyed object. Empty for a drive that is not
        /// owned by a shared_ptr -- a stack instance in a test -- where its own
        /// scope is the answer. See MOLE-529 and MOLE-364.
        NfsFile(
            FileSystemPtr drive, NfsFileSystem::Mount mount, struct nfsfh* handle, qint64 size, QString what)
            : m_drive(std::move(drive))
            , m_mount(std::move(mount))
            , m_handle(handle)
            , m_size(size)
            , m_what(std::move(what))
        {
        }

        /// A write goes under a working name and is renamed into place when it is
        /// closed. Without it an abandoned write -- a cancelled copy, or a caller
        /// that gave up -- leaves a partial file under the name somebody asked
        /// for, indistinguishable from a file that is simply that size. Same rule
        /// as the local disk: ADR-0020 and ADR-0021.
        /// `replacing` is whether the destination was already there when the
        /// write began, which is the one thing the commit cannot work out for
        /// itself. See commitPartialWrite().
        void commitOnCloseTo(NfsFileSystem& owner, VfsUri staging, VfsUri target, bool replacing)
        {
            m_owner = &owner;
            m_staging = std::move(staging);
            m_target = std::move(target);
            // Kept as well as the uri, because the destructor unlinks the
            // working name on its own connection: an abandoned write has to tidy
            // up without reaching for a drive that may already be going away.
            m_stagingPath = owner.pathFor(m_staging);
            m_replacing = replacing;
            m_commits = true;
        }

        ~NfsFile() override
        {
            closeHandle();
            // Destroyed without being closed is an abandoned write, and what was
            // written is not a file anybody asked for.
            if (m_commits && !m_committed)
                discardStaging();
        }

        VfsError commitError() const override { return m_commitFailure; }

        void close() override
        {
            QIODevice::close();
            closeHandle();
            if (m_commits && !m_committed)
                commit();
        }

        bool isSequential() const override { return false; }
        qint64 size() const override { return m_size >= 0 ? m_size : QIODevice::size(); }

        bool seek(qint64 position) override
        {
            if (position < 0 || !m_handle)
                return false;
            uint64_t landed = 0;
            const int rc = nfs_lseek(m_mount.context(), m_handle, position, SEEK_SET, &landed);
            if (rc < 0) {
                note(rc);
                return false;
            }
            return QIODevice::seek(position);
        }

        /// Meaningful once a read has answered -1.
        VfsError failure() const { return m_failure; }

    protected:
        qint64 readData(char* data, qint64 maxSize) override
        {
            if (maxSize <= 0 || !m_handle)
                return maxSize <= 0 ? 0 : -1;
            const uint64_t want = uint64_t(qMin(maxSize, kReadChunkBytes));
            const int got = nfsRead(m_mount.context(), m_handle, data, want);
            if (got < 0) {
                note(got);
                return -1;
            }
            return got;
        }

        qint64 writeData(const char* data, qint64 size) override
        {
            if (size <= 0 || !m_handle)
                return size <= 0 ? 0 : -1;
            const uint64_t want = uint64_t(qMin(size, kReadChunkBytes));
            const int put = nfsWrite(m_mount.context(), m_handle, data, want);
            if (put < 0) {
                note(put);
                return -1;
            }
            return put;
        }

    private:
        /// Records a failure and, when it was the connection rather than the
        /// file, makes sure this one is not handed to the next caller.
        void note(int rc)
        {
            m_failure = errorFromNfs(rc, m_mount.context(), m_what);
            setErrorString(m_failure.message);
            if (!isAnAnswerRatherThanABrokenConnection(rc < 0 ? -rc : rc))
                m_mount.abandon();
        }

        void closeHandle()
        {
            if (!m_handle)
                return;
            nfs_close(m_mount.context(), m_handle);
            m_handle = nullptr;
        }

        /// Puts the finished bytes under the name that was asked for.
        ///
        /// Through the shared helper, which is the whole point: this used to
        /// call nfs_rename() straight away, and an NFS rename replaces what is
        /// there. A destination that appeared *while the write was in flight* is
        /// data nobody asked this write to touch, and it was being destroyed --
        /// on an export, where two people writing the same name is the
        /// ordinary case rather than the exotic one. See ADR-0020 and MOLE-346.
        void commit()
        {
            m_committed = true;
            if (!m_mount.ok()) {
                m_commitFailure = VfsError::make(
                    VfsError::IoError, QStringLiteral("%1: the connection was lost").arg(m_what));
                return;
            }
            m_commitFailure = commitPartialWrite(*m_owner, m_staging, m_target, m_replacing);
        }

        void discardStaging()
        {
            m_committed = true;
            if (m_mount.ok())
                nfs_unlink(m_mount.context(), m_stagingPath.toUtf8().constData());
        }

        /// Never dereferenced; m_owner is. Declared first so it is let go of
        /// last, after the connection. See the constructor.
        FileSystemPtr m_drive;
        NfsFileSystem::Mount m_mount;
        struct nfsfh* m_handle = nullptr;
        qint64 m_size = -1;
        QString m_what;
        VfsError m_failure;
        bool m_commits = false;
        bool m_committed = false;
        bool m_replacing = false;
        NfsFileSystem* m_owner = nullptr;
        VfsUri m_staging;
        VfsUri m_target;
        QString m_stagingPath;
        VfsError m_commitFailure;
    };

} // namespace

NfsFileSystem::NfsFileSystem(QString scheme, NfsSettings settings)
    : m_scheme(std::move(scheme))
    , m_settings(std::move(settings))
{
}

NfsFileSystem::~NfsFileSystem() = default;

VfsCapabilities NfsFileSystem::capabilities() const
{
    // No ReportsSpace: libnfs will answer statvfs, and an export's free space is
    // the server's whole filesystem rather than what this drive may use, which is
    // a number read as fact and wrong more often than not.
    return VfsCapability::Read | VfsCapability::Write | VfsCapability::Create | VfsCapability::Delete
        | VfsCapability::Rename | VfsCapability::MakeDirectory | VfsCapability::RandomAccessRead;
}

QString NfsFileSystem::pathFor(const VfsUri& uri) const
{
    QString root = m_settings.remoteRoot;
    root = withoutAnyTrailingSlash(root);
    while (root.startsWith(kSeparator))
        root.remove(0, 1);

    QString path = uri.path();
    while (path.startsWith(kSeparator))
        path.remove(0, 1);

    // Absolute and inside the export, which is the only shape libnfs takes: the
    // export is the root, and there is no way to name anything above it.
    QString joined;
    if (!root.isEmpty())
        joined += kSeparator + root;
    if (!path.isEmpty())
        joined += kSeparator + path;
    return joined.isEmpty() ? QString(kSeparator) : joined;
}

Result<FileEntryList> NfsFileSystem::list(const VfsUri& dir, const CancelToken& cancel)
{
    Mount mount(m_settings);
    if (!mount.ok())
        return Result<FileEntryList>(mount.failure());

    const QString what = QStringLiteral("Listing %1").arg(dir.path());
    const QByteArray path = pathFor(dir).toUtf8();
    struct nfsdir* handle = nullptr;
    const int opened = nfs_opendir(mount.context(), path.constData(), &handle);
    if (opened < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-opened))
            mount.abandon();
        return Result<FileEntryList>(errorFromNfs(opened, mount.context(), what));
    }

    // What a directory entry did not answer for itself. READDIRPLUS brings the
    // attributes back with the names, so an ordinary listing is one round trip
    // and this stays empty -- but a server that only offers plain READDIR
    // answers with names alone, and a listing without sizes or dates is half a
    // listing. Those are looked up afterwards rather than inside the loop.
    QList<int> incomplete;
    FileEntryList entries;

    while (struct nfsdirent* entry = nfs_readdir(mount.context(), handle)) {
        if (cancel.isCancelled()) {
            nfs_closedir(mount.context(), handle);
            return Result<FileEntryList>::failure(VfsError::Cancelled, QStringLiteral("cancelled"));
        }

        const QString name = QString::fromUtf8(entry->name);
        if (name == QLatin1String(".") || name == QLatin1String(".."))
            continue;

        FileEntry made;
        made.name = name;
        made.uri = dir.child(name);

        const mode_t mode = mode_t(entry->mode);
        if (mode == 0 || S_ISLNK(mode)) {
            // A link is followed, so a link to a directory reads as a directory
            // -- and it is *also* marked as a link, which this never did. A
            // walker that was not asked to follow links has no other way to
            // decline, so every NFS link was descended into. See MOLE-373.
            made.isSymlink = S_ISLNK(mode);
            entries.append(made);
            incomplete.append(int(entries.size()) - 1);
            continue;
        }
        // Sockets, pipes and devices are not files and nothing in a file manager
        // can do anything with them.
        if (!S_ISREG(mode) && !S_ISDIR(mode))
            continue;

        made.isDir = S_ISDIR(mode);
        made.size = made.isDir ? 0 : qint64(entry->size);
        made.modified = QDateTime::fromSecsSinceEpoch(qint64(entry->mtime.tv_sec));
        entries.append(made);
    }
    nfs_closedir(mount.context(), handle);

    for (const int index : std::as_const(incomplete)) {
        if (cancel.isCancelled())
            return Result<FileEntryList>::failure(VfsError::Cancelled, QStringLiteral("cancelled"));

        FileEntry& made = entries[index];
        struct nfs_stat_64 details
        {
        };
        const QByteArray childPath = pathFor(made.uri).toUtf8();

        // The name itself first, for the entries a plain-READDIR server said
        // nothing about: without it a link is indistinguishable from what it
        // points at, and there is no second chance to ask.
        if (!made.isSymlink) {
            struct nfs_stat_64 itself
            {
            };
            if (nfs_lstat64(mount.context(), childPath.constData(), &itself) == 0)
                made.isSymlink = S_ISLNK(mode_t(itself.nfs_mode));
        }

        if (nfs_stat64(mount.context(), childPath.constData(), &details) == 0) {
            made.isDir = S_ISDIR(mode_t(details.nfs_mode));
            made.size = made.isDir ? 0 : qint64(details.nfs_size);
            made.modified = QDateTime::fromSecsSinceEpoch(qint64(details.nfs_mtime));
        } else if (made.isSymlink) {
            // A link whose target is gone. Following it fails, and this used to
            // leave the entry exactly as an empty file: no size, no date, and
            // nothing to say it is a link to nothing. A copy would then try to
            // read it. See MOLE-373.
            made.size = kUnknownSize;
            made.isReadable = false;
        }
    }
    return Result<FileEntryList>(entries);
}

Result<FileEntry> NfsFileSystem::stat(const VfsUri& target)
{
    Mount mount(m_settings);
    if (!mount.ok())
        return Result<FileEntry>(mount.failure());

    const QByteArray path = pathFor(target).toUtf8();
    struct nfs_stat_64 details
    {
    };
    const int rc = nfs_stat64(mount.context(), path.constData(), &details);
    if (rc < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-rc))
            mount.abandon();
        return Result<FileEntry>(
            errorFromNfs(rc, mount.context(), QStringLiteral("Looking at %1").arg(target.path())));
    }

    FileEntry entry;
    entry.uri = target;
    entry.name = target.fileName();
    entry.isDir = S_ISDIR(mode_t(details.nfs_mode));
    entry.size = entry.isDir ? 0 : qint64(details.nfs_size);
    entry.modified = QDateTime::fromSecsSinceEpoch(qint64(details.nfs_mtime));
    return Result<FileEntry>(entry);
}

Result<void> NfsFileSystem::makeDirectory(const VfsUri& target)
{
    Mount mount(m_settings);
    if (!mount.ok())
        return mount.failure();

    const QByteArray path = pathFor(target).toUtf8();
    const int rc = nfs_mkdir(mount.context(), path.constData());
    if (rc < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-rc))
            mount.abandon();
        return errorFromNfs(rc, mount.context(), QStringLiteral("Creating %1").arg(target.path()));
    }
    return {};
}

Result<void> NfsFileSystem::remove(const VfsUri& target, bool recursive, const CancelToken& cancel)
{
    if (cancel.isCancelled())
        return Result<void>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));

    // The name itself first. stat() follows links -- openRead() and the listing
    // rely on a link to a file reading as the file -- so a link to a directory
    // read as a directory: it was listed *through*, everything under its
    // target was removed, and the rmdir on the link was then refused. Deleting
    // projects/ where projects/current points at another tree on the export
    // emptied that other tree. A link is unlinked and never listed, at the top
    // and inside the recursion, as the local disk does. See MOLE-525 and
    // ADR-0092.
    {
        Mount mount(m_settings);
        if (!mount.ok())
            return mount.failure();
        const QByteArray path = pathFor(target).toUtf8();
        struct nfs_stat_64 itself {};
        if (nfs_lstat64(mount.context(), path.constData(), &itself) == 0
            && S_ISLNK(mode_t(itself.nfs_mode))) {
            const int rc = nfs_unlink(mount.context(), path.constData());
            if (rc < 0) {
                if (!isAnAnswerRatherThanABrokenConnection(-rc))
                    mount.abandon();
                return errorFromNfs(rc, mount.context(), QStringLiteral("Removing %1").arg(target.path()));
            }
            return {};
        }
    }

    const Result<FileEntry> what = stat(target);
    if (!what.ok())
        return Result<void>(what.error());

    if (what.value().isDir && recursive) {
        // Depth first, because a directory cannot go until what is in it has.
        const Result<FileEntryList> inside = list(target, cancel);
        if (!inside.ok())
            return Result<void>(inside.error());
        for (const FileEntry& child : inside.value()) {
            const Result<void> gone = remove(child.uri, true, cancel);
            if (!gone.ok())
                return gone;
        }
    }

    Mount mount(m_settings);
    if (!mount.ok())
        return mount.failure();

    const QByteArray path = pathFor(target).toUtf8();
    const int rc = what.value().isDir ? nfs_rmdir(mount.context(), path.constData())
                                      : nfs_unlink(mount.context(), path.constData());
    if (rc < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-rc))
            mount.abandon();
        return errorFromNfs(rc, mount.context(), QStringLiteral("Removing %1").arg(target.path()));
    }
    return {};
}

Result<void> NfsFileSystem::rename(const VfsUri& from, const VfsUri& to, const CancelToken& cancel)
{
    if (cancel.isCancelled())
        return Result<void>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    Mount mount(m_settings);
    if (!mount.ok())
        return mount.failure();

    const QByteArray fromPath = pathFor(from).toUtf8();
    const QByteArray toPath = pathFor(to).toUtf8();

    // Refused rather than allowed to replace, which is what every other backend
    // here does and what the conformance suite requires: a rename that silently
    // overwrites is how a bulk rename destroys a file nobody mentioned. NFS,
    // being POSIX, will replace if it is let -- so the check is ours to make.
    // Somebody who means to replace calls replace(), just below.
    struct nfs_stat_64 already
    {
    };
    // Asked of the name and not of what it points at: a dangling link there
    // followed to nothing and read as "nothing there", and was replaced. See
    // MOLE-525.
    if (nfs_lstat64(mount.context(), toPath.constData(), &already) == 0) {
        return VfsError::make(VfsError::AlreadyExists,
            QStringLiteral("Renaming %1: there is already something called %2")
                .arg(from.path(), to.fileName()));
    }

    const int rc = nfs_rename(mount.context(), fromPath.constData(), toPath.constData());
    if (rc < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-rc))
            mount.abandon();
        return errorFromNfs(
            rc, mount.context(), QStringLiteral("Renaming %1 to %2").arg(from.path(), to.fileName()));
    }
    return {};
}

Result<void> NfsFileSystem::replace(const VfsUri& from, const VfsUri& to, const CancelToken& cancel)
{
    if (cancel.isCancelled())
        return Result<void>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    // One call, and no window in which the name has nothing at it. The default
    // is remove-then-rename, which is all a protocol without an atomic replace
    // can offer -- and NFS, being POSIX, has one: a rename over an existing name
    // replaces it outright. So this override is not an optimisation, it is the
    // instant between the two calls not existing. See ADR-0087.
    Mount mount(m_settings);
    if (!mount.ok())
        return mount.failure();

    const QByteArray fromPath = pathFor(from).toUtf8();
    const QByteArray toPath = pathFor(to).toUtf8();
    const int rc = nfs_rename(mount.context(), fromPath.constData(), toPath.constData());
    if (rc < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-rc))
            mount.abandon();
        return errorFromNfs(
            rc, mount.context(), QStringLiteral("Replacing %1 with %2").arg(to.path(), from.fileName()));
    }
    return {};
}

Result<std::unique_ptr<QIODevice>> NfsFileSystem::openRead(
    const VfsUri& target, qint64 expectedSize, const CancelToken& cancel)
{
    if (cancel.isCancelled()) {
        return Result<std::unique_ptr<QIODevice>>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    }
    Mount mount(m_settings);
    if (!mount.ok())
        return Result<std::unique_ptr<QIODevice>>(mount.failure());

    const QString what = QStringLiteral("Reading %1").arg(target.path());
    const QByteArray path = pathFor(target).toUtf8();
    struct nfsfh* handle = nullptr;
    const int rc = nfs_open(mount.context(), path.constData(), O_RDONLY, &handle);
    if (rc < 0) {
        if (!isAnAnswerRatherThanABrokenConnection(-rc))
            mount.abandon();
        return Result<std::unique_ptr<QIODevice>>(errorFromNfs(rc, mount.context(), what));
    }

    // Always asked, even when the caller said how big the file is, because it is
    // also the only thing that will refuse a directory. NFS has no open: libnfs
    // looks the name up and hands back a handle, and a directory answers that
    // lookup as readily as a file does -- so an unchecked read of a directory
    // succeeds here and then answers every read with EISDIR, which arrives as a
    // failed copy rather than as a refused one.
    struct nfs_stat_64 details
    {
    };
    const int described = nfs_fstat64(mount.context(), handle, &details);
    if (described == 0 && S_ISDIR(mode_t(details.nfs_mode))) {
        nfs_close(mount.context(), handle);
        return Result<std::unique_ptr<QIODevice>>::failure(
            VfsError::IsADirectory, QStringLiteral("%1: that is a directory").arg(what));
    }

    // Nothing is staged and nothing is held: the export is read through as it is
    // read from, so a file larger than the local disk is a file this can read.
    // That is what ADR-0014 asks of every backend.
    qint64 length = expectedSize;
    if (length < 0 && described == 0)
        length = qint64(details.nfs_size);

    auto file = std::make_unique<NfsFile>(sharedSelf(), std::move(mount), handle, length, what);
    if (!file->open(QIODevice::ReadOnly))
        return Result<std::unique_ptr<QIODevice>>::failure(VfsError::IoError, file->errorString());
    return Result<std::unique_ptr<QIODevice>>(std::unique_ptr<QIODevice>(file.release()));
}

Result<std::unique_ptr<QIODevice>> NfsFileSystem::openWrite(
    const VfsUri& target, qint64, const CancelToken& cancel)
{
    if (cancel.isCancelled()) {
        return Result<std::unique_ptr<QIODevice>>::failure(VfsError::Cancelled, QStringLiteral("Cancelled"));
    }
    Mount mount(m_settings);
    if (!mount.ok())
        return Result<std::unique_ptr<QIODevice>>(mount.failure());

    const QString what = QStringLiteral("Writing %1").arg(target.path());
    const VfsUri staging = partialWriteOf(target);
    const QString stagingPath = pathFor(staging);
    const QByteArray path = stagingPath.toUtf8();
    // A folder standing at the destination is refused before a byte goes over
    // the wire: it is not an old version of the file and there is nothing to
    // weigh up. The same call answers whether this is an overwrite, which only
    // an answer from before the write began can tell from a file that turned up
    // while this one was in flight. See MOLE-336.
    bool replacing = false;
    if (VfsError folder = refuseWritingOntoAFolder(*this, target, &replacing); folder.isError())
        return folder;

    struct nfsfh* handle = nullptr;
    int rc = nfs_open2(mount.context(), path.constData(), O_WRONLY | O_CREAT | O_TRUNC, 0644, &handle);
    if (rc < 0) {
        // Older libnfs will not create through open, and answers as if the file
        // were simply not there. Creating it is the same request said the other
        // way round, so it is worth one more call before giving up.
        if (-rc == ENOENT)
            rc = nfs_creat(mount.context(), path.constData(), 0644, &handle);
        if (rc < 0) {
            if (!isAnAnswerRatherThanABrokenConnection(-rc))
                mount.abandon();
            return Result<std::unique_ptr<QIODevice>>(errorFromNfs(rc, mount.context(), what));
        }
    }

    auto file = std::make_unique<NfsFile>(sharedSelf(), std::move(mount), handle, -1, what);
    file->commitOnCloseTo(*this, staging, target, replacing);
    if (!file->open(QIODevice::WriteOnly))
        return Result<std::unique_ptr<QIODevice>>::failure(VfsError::IoError, file->errorString());
    return Result<std::unique_ptr<QIODevice>>(std::unique_ptr<QIODevice>(file.release()));
}

// ---- the factory -----------------------------------------------------------

QList<ConnectionField> NfsFileSystemFactory::connectionFields() const
{
    QList<ConnectionField> fields;

    ConnectionField host;
    host.key = QStringLiteral("host");
    host.label = QStringLiteral("Server");
    host.help = QStringLiteral("Name or address of the machine holding the export");
    fields.append(host);

    ConnectionField exported;
    exported.key = QStringLiteral("export");
    exported.label = QStringLiteral("Export");
    exported.help = QStringLiteral("The export path as the server publishes it, for example /srv/media");
    fields.append(exported);

    ConnectionField root;
    root.key = QStringLiteral("root");
    root.label = QStringLiteral("Folder inside the export");
    root.required = false;
    root.advanced = true;
    fields.append(root);

    ConnectionField uid;
    uid.key = QStringLiteral("uid");
    uid.label = QStringLiteral("User id to claim");
    uid.help = QStringLiteral("Leave empty to use this machine's own. NFS trusts whatever is claimed here, "
                              "so it decides what the export will allow -- it is not a password");
    uid.required = false;
    uid.advanced = true;
    fields.append(uid);

    ConnectionField gid;
    gid.key = QStringLiteral("gid");
    gid.label = QStringLiteral("Group id to claim");
    gid.required = false;
    gid.advanced = true;
    fields.append(gid);

    return fields;
}

NfsSettings NfsFileSystemFactory::settingsFrom(const QVariantMap& config)
{
    NfsSettings settings;
    settings.host = config.value(QStringLiteral("host")).toString().trimmed();
    settings.exportPath = config.value(QStringLiteral("export")).toString().trimmed();
    settings.remoteRoot = config.value(QStringLiteral("root")).toString();

    // An export pasted the way `showmount` prints it -- `server:/srv/media` --
    // is what people have in front of them, so it is taken rather than refused.
    if (settings.exportPath.contains(QLatin1Char(':'))) {
        const QString pasted = settings.exportPath;
        if (settings.host.isEmpty())
            settings.host = pasted.section(QLatin1Char(':'), 0, 0).trimmed();
        settings.exportPath = pasted.section(QLatin1Char(':'), 1);
    }
    while (settings.exportPath.endsWith(kSeparator) && settings.exportPath.size() > 1)
        settings.exportPath.chop(1);
    if (!settings.exportPath.isEmpty() && !settings.exportPath.startsWith(kSeparator))
        settings.exportPath.prepend(kSeparator);

    bool ok = false;
    const int uid = config.value(QStringLiteral("uid")).toString().trimmed().toInt(&ok);
    settings.uid = ok ? uid : -1;
    const int gid = config.value(QStringLiteral("gid")).toString().trimmed().toInt(&ok);
    settings.gid = ok ? gid : -1;
    return settings;
}

FileSystemPtr NfsFileSystemFactory::create(const QVariantMap& config, QString* errorOut)
{
    const NfsSettings settings = settingsFrom(config);
    if (settings.host.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("An NFS drive needs a server");
        return nullptr;
    }
    if (settings.exportPath.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("An NFS drive needs an export");
        return nullptr;
    }
    return std::make_shared<NfsFileSystem>(QStringLiteral("nfs"), settings);
}

} // namespace mole
