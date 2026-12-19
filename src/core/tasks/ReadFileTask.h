#pragma once

#include "core/tasks/Task.h"
#include "core/vfs/IFileSystem.h"

namespace mole {

/// Pulls (part of) a file's bytes off any backend, off the UI thread.
///
/// Previews use this so that opening a 2 GB log over SFTP reads the first few
/// kilobytes instead of the whole thing.
class ReadFileTask final : public Task
{
    Q_OBJECT

public:
    /// The most read from the drive in one call. A whole file landed on the
    /// local disk goes through in pieces this size rather than being held, so
    /// Enter on an 8 GB image inside an archive does not ask for 8 GB of
    /// memory. See MOLE-521.
    static constexpr qint64 kChunkBytes = 1024 * 1024;

    /// `maxBytes` of -1 reads the whole file.
    ReadFileTask(FileSystemPtr fileSystem, VfsUri target, qint64 maxBytes = -1, QObject* parent = nullptr);

    /// Also write what was read to this local path, on the task's own thread.
    ///
    /// The read was moved onto a worker "so that opening a 200 MB file out of a
    /// zip does not stall the window", and then both callers wrote the same
    /// bytes back out in the finished handler -- on the thread that draws. A
    /// write of 200 MB to /tmp, or to a MOLE_STAGING_DIR on a network share, is
    /// a stall of the same order the task was avoiding; and neither of them
    /// looked at whether it worked. Asked for here, the write happens where the
    /// read did and its failure is the task's failure. See MOLE-406.
    ///
    /// Call before submitting. An empty path writes nothing, which is what a
    /// caller that only wants the bytes gets.
    void landAt(QString path) { m_landAt = std::move(path); }
    /// Where the bytes were written, once the task has succeeded.
    const QString& landedAt() const { return m_landAt; }

    /// Valid once finished() has been delivered. Empty when the whole file was
    /// landed with landAt(): it went straight to the disk, and neither caller
    /// that lands one reads it. See MOLE-521.
    const QByteArray& contents() const { return m_contents; }
    /// True when the file was longer than maxBytes.
    bool truncated() const { return m_truncated; }

    /// **Which end failed**, once the task has failed: the read off the drive, or
    /// the write of the local copy `landAt()` asked for.
    ///
    /// Both come back as `VfsError::IoError` and they mean opposite things to a
    /// caller. `FileLauncher` reports a failure to the shell, which marks a drive
    /// unreachable on an I/O error -- so a full `/tmp` told the reader their
    /// server had gone. The task is the only thing that knows which side it was.
    /// See MOLE-395 and MOLE-406.
    bool landingFailed() const { return m_landingFailed; }

protected:
    void run() override;

private:
    /// Reads up to `limit` bytes (-1 for all of them) into `out`, a piece at a
    /// time. False, with the task failed, when the drive's read failed.
    bool readInto(QIODevice& stream, qint64 limit, QByteArray& out);
    /// The whole file, written to landAt() as it arrives.
    void landWhole(QIODevice& stream, qint64 listed);
    /// ADR-0027's question, for a whole-file read that came up short of the
    /// size the drive gave: did the file really shrink, or did the read stop?
    /// False, with the task failed, for the second.
    bool arrivedWhole(qint64 listed, qint64 arrived);

    FileSystemPtr m_fileSystem;
    VfsUri m_target;
    qint64 m_maxBytes = -1;
    QString m_landAt;
    QByteArray m_contents;
    bool m_truncated = false;
    bool m_landingFailed = false;
};

} // namespace mole
