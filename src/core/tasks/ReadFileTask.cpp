#include "core/tasks/ReadFileTask.h"

#include "core/platform/Staging.h"

#include <QSaveFile>

#include <algorithm>

namespace mole {

ReadFileTask::ReadFileTask(FileSystemPtr fileSystem, VfsUri target, qint64 maxBytes, QObject* parent)
    : Task(QStringLiteral("Read %1").arg(target.fileName()), parent)
    , m_fileSystem(std::move(fileSystem))
    , m_target(std::move(target))
    , m_maxBytes(maxBytes)
{
    noteRunsOn(m_fileSystem);
}

bool ReadFileTask::readInto(QIODevice& stream, qint64 limit, QByteArray& out)
{
    // read(char*, n) rather than readAll() or read(qint64): those answer with
    // whatever arrived before the read failed and say nothing about it, so a
    // 40 MB PDF whose connection dropped at 12 MB reached the viewer as a 12 MB
    // file. See MOLE-521.
    QByteArray piece(static_cast<qsizetype>(kChunkBytes), Qt::Uninitialized);
    while (limit < 0 || out.size() < limit) {
        if (isCancelRequested())
            return false;
        const qint64 want = limit < 0 ? kChunkBytes : std::min<qint64>(kChunkBytes, limit - out.size());
        const qint64 got = stream.read(piece.data(), want);
        if (got < 0) {
            fail(VfsError::make(VfsError::IoError,
                QStringLiteral("%1 stopped after %2 bytes: %3")
                    .arg(m_target.fileName())
                    .arg(out.size())
                    .arg(stream.errorString())));
            return false;
        }
        if (got == 0) {
            if (stream.atEnd() || !stream.isSequential() || !stream.waitForReadyRead(30000))
                break;
            continue;
        }
        out.append(piece.constData(), got);
    }
    return true;
}

bool ReadFileTask::arrivedWhole(qint64 listed, qint64 arrived)
{
    if (listed < 0 || arrived >= listed)
        return true;
    // Fewer bytes than the drive said, with no error. A file that really did
    // shrink is answered by asking again; a read that stopped early is not.
    const Result<FileEntry> now = m_fileSystem->stat(m_target);
    if (now.ok() && now.value().size == arrived)
        return true;
    fail(VfsError::make(VfsError::IoError,
        QStringLiteral("%1: the drive said %2 bytes and %3 arrived")
            .arg(m_target.fileName())
            .arg(listed)
            .arg(arrived)));
    return false;
}

void ReadFileTask::landWhole(QIODevice& stream, qint64 listed)
{
    // Straight to the disk, a piece at a time, and never whole in memory. The
    // same all-or-nothing as staging::writeWhole(): under a working name, moved
    // into place only when every byte is there, so a failure leaves nothing at
    // the path. See MOLE-521 and ADR-0020.
    QSaveFile file(m_landAt);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_landingFailed = true;
        fail(VfsError::make(
            VfsError::IoError, QStringLiteral("Cannot write %1: %2").arg(m_landAt, file.errorString())));
        return;
    }

    QByteArray piece;
    qint64 arrived = 0;
    for (;;) {
        piece.clear();
        if (!readInto(stream, kChunkBytes, piece)) {
            file.cancelWriting();
            return;
        }
        if (piece.isEmpty())
            break;
        arrived += piece.size();
        if (Result<void> written = staging::writeWholeTo(file, piece, m_landAt); !written.ok()) {
            file.cancelWriting();
            m_landingFailed = true;
            fail(written.error());
            return;
        }
        if (piece.size() < kChunkBytes && stream.atEnd())
            break;
    }
    stream.close();

    if (!arrivedWhole(listed, arrived)) {
        file.cancelWriting();
        return;
    }
    if (!file.commit()) {
        m_landingFailed = true;
        fail(VfsError::make(VfsError::IoError,
            QStringLiteral("Cannot finish writing %1: %2").arg(m_landAt, file.errorString())));
        return;
    }

    setProgress(100);
    setStatusText(QStringLiteral("%1 bytes").arg(arrived));
}

void ReadFileTask::run()
{
    if (!m_fileSystem) {
        fail(VfsError::make(
            VfsError::NotFound, QStringLiteral("Nothing is mounted for %1").arg(m_target.toString())));
        return;
    }

    // What the drive says the file is, so a whole read that comes up short can
    // be told from one that reached the end. Unknown (-1) is read as it comes.
    qint64 listed = -1;
    if (m_maxBytes < 0) {
        if (const Result<FileEntry> stat = m_fileSystem->stat(m_target); stat.ok() && !stat.value().isDir)
            listed = stat.value().size;
    }

    Result<std::unique_ptr<QIODevice>> device = m_fileSystem->openRead(m_target, -1, cancelToken());
    if (!device.ok()) {
        fail(device.error());
        return;
    }

    QIODevice* stream = device.value().get();
    if (m_maxBytes < 0 && !m_landAt.isEmpty()) {
        landWhole(*stream, listed);
        return;
    }

    if (!readInto(*stream, m_maxBytes, m_contents))
        return;
    // One extra byte tells us whether there was more, without reading it all.
    if (m_maxBytes >= 0)
        m_truncated = !stream->atEnd();
    stream->close();
    if (m_maxBytes < 0 && !arrivedWhole(listed, m_contents.size()))
        return;

    // On this thread, and checked. Both were the point of MOLE-406: a truncated
    // copy handed on as if it were the file is worse than a failure, because the
    // program it is handed to has no way to tell.
    if (!m_landAt.isEmpty()) {
        if (Result<void> landed = staging::writeWhole(m_landAt, m_contents); !landed.ok()) {
            // Recorded before failing, because the error itself cannot say which
            // end it came from: a local write and a remote read both answer
            // IoError. See landingFailed() and MOLE-395.
            m_landingFailed = true;
            fail(landed.error());
            return;
        }
    }

    setProgress(100);
    setStatusText(QStringLiteral("%1 bytes").arg(m_contents.size()));
}

} // namespace mole
