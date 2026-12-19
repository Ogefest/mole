#include "support/FaultyFileSystem.h"
#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "core/tasks/ReadFileTask.h"
#include "core/tasks/TaskManager.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>

using namespace mole;
using namespace mole::test;

namespace {

QByteArray payloadOf(qsizetype size)
{
    QByteArray data(size, Qt::Uninitialized);
    for (qsizetype i = 0; i < size; ++i)
        data[i] = static_cast<char>((i * 7 + (i >> 11)) & 0xff);
    return data;
}

/// Hands every read straight to the drive's own device, and remembers the
/// largest one anybody asked for.
class ReadRecorder final : public QIODevice
{
public:
    ReadRecorder(std::unique_ptr<QIODevice> inner, std::atomic<qint64>& largest)
        : m_inner(std::move(inner))
        , m_largest(largest)
    {
        QIODevice::open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }

    bool isSequential() const override { return m_inner->isSequential(); }
    bool atEnd() const override { return m_inner->atEnd(); }

protected:
    qint64 readData(char* data, qint64 maxSize) override
    {
        qint64 seen = m_largest.load();
        while (maxSize > seen && !m_largest.compare_exchange_weak(seen, maxSize)) { }
        return m_inner->read(data, maxSize);
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    std::unique_ptr<QIODevice> m_inner;
    std::atomic<qint64>& m_largest;
};

/// A memory drive whose reads go through a ReadRecorder.
class RecordsItsReads final : public IFileSystem
{
public:
    explicit RecordsItsReads(std::shared_ptr<MemoryFileSystem> inner)
        : m_inner(std::move(inner))
    {
    }

    QString scheme() const override { return m_inner->scheme(); }
    VfsCapabilities capabilities() const override { return m_inner->capabilities(); }
    Result<FileEntryList> list(const VfsUri& dir, const CancelToken& cancel) override
    {
        return m_inner->list(dir, cancel);
    }
    Result<FileEntry> stat(const VfsUri& target) override { return m_inner->stat(target); }
    Result<void> makeDirectory(const VfsUri& target) override { return m_inner->makeDirectory(target); }
    Result<void> remove(const VfsUri& target, bool recursive, const CancelToken& cancel) override
    {
        return m_inner->remove(target, recursive, cancel);
    }
    Result<void> rename(const VfsUri& from, const VfsUri& to, const CancelToken& cancel) override
    {
        return m_inner->rename(from, to, cancel);
    }
    Result<std::unique_ptr<QIODevice>> openRead(
        const VfsUri& target, qint64 expectedSize, const CancelToken& cancel) override
    {
        Result<std::unique_ptr<QIODevice>> opened = m_inner->openRead(target, expectedSize, cancel);
        if (!opened.ok())
            return opened;
        return Result<std::unique_ptr<QIODevice>>(
            std::unique_ptr<QIODevice>(new ReadRecorder(std::move(opened.value()), m_largest)));
    }
    Result<std::unique_ptr<QIODevice>> openWrite(
        const VfsUri& target, qint64 expectedSize, const CancelToken& cancel) override
    {
        return m_inner->openWrite(target, expectedSize, cancel);
    }

    qint64 largestRead() const { return m_largest.load(); }

private:
    std::shared_ptr<MemoryFileSystem> m_inner;
    std::atomic<qint64> m_largest { 0 };
};

} // namespace

/// Fetching a file off a drive so that something on this machine can open it.
///
/// The read half of what MOLE-406 did for the write: a read that died part way
/// is not the file, and handing it on as one -- to a PDF viewer, to the image
/// loader -- is worse than saying it failed. And a file landed on the disk is
/// never held whole in memory on the way. See MOLE-521.
class TestReadFileTask : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aReadThatDiesIsNotLandedAsTheFile();
    void aReadThatDiesIsNotHandedOverAsTheContents();
    void aFileShorterThanTheDriveSaidIsNotLanded();
    void aFileOfUnknownSizeIsStillRead();
    void aLandedFileIsNeverHeldWhole();
    void aPreviewStillStopsAtItsLimit();

private:
    ReadFileTask* run(ReadFileTask* task);

    std::unique_ptr<TaskManager> m_tasks;
    std::shared_ptr<MemoryFileSystem> m_memory;
    std::unique_ptr<QTemporaryDir> m_scratch;
};

void TestReadFileTask::init()
{
    m_tasks = std::make_unique<TaskManager>();
    m_memory = std::make_shared<MemoryFileSystem>();
    m_scratch = std::make_unique<QTemporaryDir>();
    QVERIFY(m_scratch->isValid());
}

void TestReadFileTask::cleanup()
{
    m_tasks.reset();
    m_memory.reset();
    m_scratch.reset();
}

ReadFileTask* TestReadFileTask::run(ReadFileTask* task)
{
    m_tasks->submit(task);
    return waitForTask(task, 30000) ? task : nullptr;
}

void TestReadFileTask::aReadThatDiesIsNotLandedAsTheFile()
{
    m_memory->addFile(QStringLiteral("/report.pdf"), payloadOf(4000));
    auto drive = std::make_shared<FaultyFileSystem>(m_memory);
    drive->readFailsAt(1000);

    const QString landing = m_scratch->filePath(QStringLiteral("report.pdf"));
    auto* task
        = new ReadFileTask(drive, VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/report.pdf")));
    task->landAt(landing);
    QVERIFY(run(task));

    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY2(
        !task->landingFailed(), "a drive that stopped answering is the drive's failure, not this disk's");
    QVERIFY2(!QFile::exists(landing), "the first thousand bytes were landed under the file's name");
}

void TestReadFileTask::aReadThatDiesIsNotHandedOverAsTheContents()
{
    m_memory->addFile(QStringLiteral("/report.pdf"), payloadOf(4000));
    auto drive = std::make_shared<FaultyFileSystem>(m_memory);
    drive->readFailsAt(1000);

    auto* task
        = new ReadFileTask(drive, VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/report.pdf")));
    QVERIFY(run(task));
    QCOMPARE(task->state(), Task::State::Failed);
}

void TestReadFileTask::aFileShorterThanTheDriveSaidIsNotLanded()
{
    // The read ends cleanly, early: the drive said more than it delivered and
    // still says so when asked again. ADR-0027's question, asked.
    m_memory->addFile(QStringLiteral("/report.pdf"), payloadOf(4000));
    auto drive = std::make_shared<FaultyFileSystem>(m_memory);
    drive->listingOverstatesSizeBy(500);

    const QString landing = m_scratch->filePath(QStringLiteral("report.pdf"));
    auto* task
        = new ReadFileTask(drive, VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/report.pdf")));
    task->landAt(landing);
    QVERIFY(run(task));

    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY(!task->landingFailed());
    QVERIFY(!QFile::exists(landing));
}

void TestReadFileTask::aFileOfUnknownSizeIsStillRead()
{
    const QByteArray payload = payloadOf(4000);
    m_memory->addFile(QStringLiteral("/member.bin"), payload);
    auto drive = std::make_shared<FaultyFileSystem>(m_memory);
    drive->listingGivesNoSize();

    const QString landing = m_scratch->filePath(QStringLiteral("member.bin"));
    auto* task
        = new ReadFileTask(drive, VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/member.bin")));
    task->landAt(landing);
    QVERIFY(run(task));

    QCOMPARE(task->state(), Task::State::Succeeded);
    QFile landed(landing);
    QVERIFY(landed.open(QIODevice::ReadOnly));
    QCOMPARE(landed.readAll(), payload);
}

void TestReadFileTask::aLandedFileIsNeverHeldWhole()
{
    // Enter on an 8 GB image inside an archive asked for 8 GB of memory. Four
    // chunks' worth stands in for it: what matters is that no single read is
    // larger than a chunk, and that nothing is kept once it is on the disk.
    const QByteArray payload = payloadOf(4 * ReadFileTask::kChunkBytes + 123);
    m_memory->addFile(QStringLiteral("/big.iso"), payload);
    auto drive = std::make_shared<RecordsItsReads>(m_memory);

    const QString landing = m_scratch->filePath(QStringLiteral("big.iso"));
    auto* task
        = new ReadFileTask(drive, VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/big.iso")));
    task->landAt(landing);
    QVERIFY(run(task));

    QCOMPARE(task->state(), Task::State::Succeeded);
    QVERIFY2(drive->largestRead() <= ReadFileTask::kChunkBytes,
        qPrintable(QStringLiteral("one read asked for %1 bytes").arg(drive->largestRead())));
    QVERIFY2(task->contents().isEmpty(), "the whole file was held as well as landed");
    QFile landed(landing);
    QVERIFY(landed.open(QIODevice::ReadOnly));
    QCOMPARE(landed.readAll(), payload);
}

void TestReadFileTask::aPreviewStillStopsAtItsLimit()
{
    m_memory->addFile(QStringLiteral("/log.txt"), payloadOf(10000));
    auto* task = new ReadFileTask(
        m_memory, VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/log.txt")), 4096);
    QVERIFY(run(task));

    QCOMPARE(task->state(), Task::State::Succeeded);
    QCOMPARE(task->contents(), payloadOf(10000).left(4096));
    QVERIFY(task->truncated());
}

MOLE_TEST_MAIN(TestReadFileTask)

#include "tst_ReadFileTask.moc"
