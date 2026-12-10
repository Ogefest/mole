#pragma once

#include "core/vfs/FileEntry.h"
#include "core/vfs/VfsTypes.h"

#include <QList>
#include <QString>

#include <memory>

namespace mole {

/// One worker's means of reading an image: its own decoder and its own model
/// sessions, because a session is not to be shared between threads. Made by an
/// IDerivedReader, one per thread of the scan's small pool.
class IDerivedWorker
{
public:
    virtual ~IDerivedWorker() = default;

    struct Answer
    {
        /// The file was an image this could decode, at least 64 pixels on its
        /// short side. False means nothing was read and nothing is recorded.
        bool image = false;
        /// The text read from it, in reading order, a line to a line; empty is
        /// an answer. Set when text was asked for and could be read.
        bool hasText = false;
        QString text;
        /// What it shows, as a unit vector. Set when it was asked for.
        bool hasVector = false;
        QList<float> vector;
        /// Why a file that looked like an image was not read, for the log.
        QString problem;
    };

    /// Reads `entry` once and runs what is asked of it. Called on the worker's
    /// own thread. A cancelled token is honoured before the next model is run,
    /// so a cancel reaches a running image within that image's time.
    virtual Answer read(const FileEntry& entry, bool text, bool vector, const CancelToken& cancel) = 0;
};

/// What a scan derives from images, through code core cannot name: the vision
/// module and the installed models live above it. ScanReaders.cpp builds the real
/// one; the tests build one that counts. See ADR-0109 and MOLE-478.
class IDerivedReader
{
public:
    virtual ~IDerivedReader() = default;

    /// The revision of the model that reads text, or empty when nothing can --
    /// and then textUnavailable() says why, in words for the scan's summary.
    virtual QString textRevision() const = 0;
    virtual QString textUnavailable() const = 0;
    /// The same for describing images.
    virtual QString vectorRevision() const = 0;
    virtual QString vectorUnavailable() const = 0;

    /// Whether `entry` could be an image, from what costs nothing to know: its
    /// name, its size, the drive it is on. A file this says yes to is still
    /// identified by its contents before anything is decoded.
    virtual bool mayBeImage(const FileEntry& entry) const = 0;

    /// How many workers the scan should run. A few, because each one's model
    /// sessions take threads of their own.
    virtual int workers() const { return 2; }
    virtual std::unique_ptr<IDerivedWorker> makeWorker() = 0;
};

} // namespace mole
