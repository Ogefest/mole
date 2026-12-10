#pragma once

#include "core/index/DerivedReader.h"
#include "core/index/IndexDatabase.h"

#include <QElapsedTimer>
#include <QHash>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace mole {

/// The part of a scan that reads images: a queue the walk fills, a small pool of
/// workers that empty it, and results written back through the index's
/// serialised writer in batches. So the walk never waits on a model and a model
/// never waits on the walk. See MOLE-478.
///
/// A file is offered once, and costs nothing when its last result of the current
/// model is for the same size and modification time -- which covers an
/// incremental scan, a full rescan and a scan resumed after one was cancelled,
/// because results are keyed by the file and not by the scan (ADR-0109).
/// Everything finished is written before the pipeline stops, cancelled or not.
class DerivedPipeline
{
public:
    struct Totals
    {
        /// Images queued so far, and how many of them are done.
        qint64 queued = 0;
        qint64 done = 0;
        /// Of those, how many were read for text and how many described.
        qint64 read = 0;
        qint64 described = 0;
        /// Offered files that turned out not to be images this could read.
        qint64 notImages = 0;
        /// Seconds left at the pace so far, or -1 until a hundred images have
        /// been timed.
        qint64 secondsLeft = -1;
    };

    /// `text` and `vector` are what is to be derived; the reader must have a
    /// revision for each that is asked.
    DerivedPipeline(IndexDatabase* index, qint64 volumeId, std::shared_ptr<IDerivedReader> reader, bool text,
        bool vector, CancelToken cancel);
    ~DerivedPipeline();

    DerivedPipeline(const DerivedPipeline&) = delete;
    DerivedPipeline& operator=(const DerivedPipeline&) = delete;

    /// Reads what is already done and starts the workers.
    [[nodiscard]] Result<void> start();

    /// From the walk: queues `entry` when it may be an image that has no
    /// current result of what is asked.
    void offer(const FileEntry& entry);

    /// No more offers. Waits for the queue to empty -- or for the cancel, which
    /// stops each worker after the image it is on -- calling `tick` about every
    /// 100 ms, and writes what is left. Answers the first write that failed.
    [[nodiscard]] Result<void> finish(const std::function<void(const Totals&)>& tick);

    /// Stops the workers after the image each is on, whatever is queued: for a
    /// scan that failed, which has no use for the rest. What is finished is still
    /// written. Call before finish().
    void stop() { m_stop = true; m_wake.notify_all(); }

    Totals totals() const;

private:
    struct Job
    {
        FileEntry entry;
        bool text = false;
        bool vector = false;
    };

    void work();
    void write(QList<DerivedResult>& batch);

    IndexDatabase* m_index;
    qint64 m_volumeId;
    std::shared_ptr<IDerivedReader> m_reader;
    bool m_text;
    bool m_vector;
    CancelToken m_cancel;
    QString m_textRevision;
    QString m_vectorRevision;
    QHash<QString, DerivedStamp> m_textDone;
    QHash<QString, DerivedStamp> m_vectorDone;

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    std::deque<Job> m_queue;
    int m_busy = 0;
    bool m_closed = false;
    std::vector<std::thread> m_threads;
    VfsError m_writeError;

    std::atomic<qint64> m_queued { 0 };
    std::atomic<qint64> m_done { 0 };
    std::atomic<qint64> m_read { 0 };
    std::atomic<qint64> m_described { 0 };
    std::atomic<qint64> m_notImages { 0 };
    QElapsedTimer m_clock;
    /// When the first image was taken, in the clock's milliseconds, or -1. The
    /// pace is counted from there: a slow walk before the first image is not time
    /// the images cost.
    std::atomic<qint64> m_firstImageAt { -1 };
    std::atomic<bool> m_stop { false };
};

} // namespace mole
