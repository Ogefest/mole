#include "core/index/DerivedPipeline.h"

#include "core/diagnostics/Diagnostics.h"

#include <QThread>

#include <chrono>

namespace mole {
namespace {

    /// Results written together. Large enough that a scan of thousands of images
    /// is not a transaction per image (ADR-0065), small enough that a cancel or a
    /// crash loses little that was finished.
    constexpr int kBatch = 32;
    /// Images timed before a time left is said. Fewer, and the first slow image
    /// -- a cold disk, a model loading -- would say hours.
    constexpr qint64 kTimedBeforeEstimate = 100;

} // namespace

DerivedPipeline::DerivedPipeline(IndexDatabase* index, qint64 volumeId, std::shared_ptr<IDerivedReader> reader,
    bool text, bool vector, CancelToken cancel)
    : m_index(index)
    , m_volumeId(volumeId)
    , m_reader(std::move(reader))
    , m_text(text)
    , m_vector(vector)
    , m_cancel(std::move(cancel))
{
}

DerivedPipeline::~DerivedPipeline()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_closed = true;
    }
    m_wake.notify_all();
    for (std::thread& thread : m_threads) {
        if (thread.joinable())
            thread.join();
    }
}

Result<void> DerivedPipeline::start()
{
    if (m_text) {
        m_textRevision = m_reader->textRevision();
        Result<QHash<QString, DerivedStamp>> stamps
            = m_index->derivedStamps(m_volumeId, DerivedKind::Text, m_textRevision);
        if (!stamps.ok())
            return Result<void>::failure(stamps.error().code, stamps.error().message);
        m_textDone = stamps.value();
    }
    if (m_vector) {
        m_vectorRevision = m_reader->vectorRevision();
        Result<QHash<QString, DerivedStamp>> stamps
            = m_index->derivedStamps(m_volumeId, DerivedKind::Vector, m_vectorRevision);
        if (!stamps.ok())
            return Result<void>::failure(stamps.error().code, stamps.error().message);
        m_vectorDone = stamps.value();
    }
    m_clock.start();
    const int workers = std::max(1, m_reader->workers());
    for (int i = 0; i < workers; ++i)
        m_threads.emplace_back([this] { work(); });
    return {};
}

void DerivedPipeline::offer(const FileEntry& entry)
{
    if (entry.isDir || !m_reader->mayBeImage(entry))
        return;
    const QString path = entry.uri.path();
    const DerivedStamp now { entry.size, entry.modified.isValid() ? entry.modified.toSecsSinceEpoch() : 0 };
    const auto stale = [&](const QHash<QString, DerivedStamp>& done) {
        const auto found = done.constFind(path);
        return found == done.constEnd() || *found != now;
    };
    Job job;
    job.entry = entry;
    job.text = m_text && stale(m_textDone);
    job.vector = m_vector && stale(m_vectorDone);
    if (!job.text && !job.vector)
        return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(std::move(job));
    }
    ++m_queued;
    m_wake.notify_one();
}

void DerivedPipeline::write(QList<DerivedResult>& batch)
{
    if (batch.isEmpty())
        return;
    Result<void> written = m_index->writeDerived(batch);
    batch.clear();
    if (!written.ok()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_writeError.isError())
            m_writeError = written.error();
    }
}

void DerivedPipeline::work()
{
    std::unique_ptr<IDerivedWorker> worker = m_reader->makeWorker();
    QList<DerivedResult> batch;
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait_for(lock, std::chrono::milliseconds(100),
                [this] { return !m_queue.empty() || m_closed || m_stop || m_cancel.isCancelled(); });
            if (m_cancel.isCancelled() || m_stop || m_writeError.isError())
                break;
            if (m_queue.empty()) {
                if (m_closed)
                    break;
                continue;
            }
            job = std::move(m_queue.front());
            m_queue.pop_front();
            ++m_busy;
            if (m_firstImageAt < 0)
                m_firstImageAt = m_clock.elapsed();
        }

        const IDerivedWorker::Answer answer = worker ? worker->read(job.entry, job.text, job.vector, m_cancel)
                                                     : IDerivedWorker::Answer {};
        if (answer.image) {
            const qint64 modified = job.entry.modified.isValid() ? job.entry.modified.toSecsSinceEpoch() : 0;
            if (job.text && answer.hasText) {
                batch.append(DerivedResult { m_volumeId, job.entry.uri.path(), job.entry.size, modified,
                    DerivedKind::Text, m_textRevision, answer.text, {} });
                ++m_read;
            }
            if (job.vector && answer.hasVector) {
                batch.append(DerivedResult { m_volumeId, job.entry.uri.path(), job.entry.size, modified,
                    DerivedKind::Vector, m_vectorRevision, {}, answer.vector });
                ++m_described;
            }
        } else {
            ++m_notImages;
            if (!answer.problem.isEmpty())
                qCInfo(taskLog).noquote() << job.entry.uri.toString() << "was not read:" << answer.problem;
        }
        ++m_done;
        if (batch.size() >= kBatch)
            write(batch);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_busy;
        }
        m_idle.notify_all();
    }
    // Whatever was finished is kept, cancelled or not: that is what keying the
    // results by the file is for.
    write(batch);
    m_idle.notify_all();
}

Result<void> DerivedPipeline::finish(const std::function<void(const Totals&)>& tick)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_closed = true;
    }
    m_wake.notify_all();
    while (true) {
        std::unique_lock<std::mutex> lock(m_mutex);
        const bool drained = m_queue.empty() && m_busy == 0;
        if (drained || m_stop || m_cancel.isCancelled() || m_writeError.isError())
            break;
        m_idle.wait_for(lock, std::chrono::milliseconds(100));
        lock.unlock();
        if (tick)
            tick(totals());
    }
    for (std::thread& thread : m_threads) {
        if (thread.joinable())
            thread.join();
    }
    m_threads.clear();
    if (tick)
        tick(totals());
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_writeError.isError())
        return Result<void>::failure(m_writeError.code, m_writeError.message);
    return {};
}

DerivedPipeline::Totals DerivedPipeline::totals() const
{
    Totals out;
    out.queued = m_queued;
    out.done = m_done;
    out.read = m_read;
    out.described = m_described;
    out.notImages = m_notImages;
    if (out.done >= kTimedBeforeEstimate && m_clock.isValid() && m_firstImageAt >= 0) {
        // The pace of the pool as a whole: wall time since the first image over
        // images done, which is what the remaining ones will cost with the same
        // workers.
        const double perImage = double(m_clock.elapsed() - m_firstImageAt) / 1000.0 / double(out.done);
        out.secondsLeft = qint64(perImage * double(out.queued - out.done) + 0.5);
    }
    return out;
}

} // namespace mole
