#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "core/rename/RenamePlan.h"
#include "core/rename/RenameTask.h"
#include "core/tasks/TaskManager.h"
#include "core/vfs/VfsManager.h"
#include "core/vfs/backends/LocalFileSystem.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QDir>
#include <QFile>
#include <QTest>

#include <functional>

using namespace mole;
using namespace mole::test;

namespace {

/// A memory drive whose renames are first put to a test's question: an error
/// to answer with, or nothing to let the rename through.
class DriveThatJudgesRenames final : public IFileSystem
{
public:
    using Judge = std::function<std::optional<VfsError>(const VfsUri& from, const VfsUri& to)>;
    /// Told about a rename once it has happened.
    using Witness = std::function<void(const VfsUri& from, const VfsUri& to)>;

    DriveThatJudgesRenames(std::shared_ptr<MemoryFileSystem> inner, Judge judge, Witness witness = {})
        : m_inner(std::move(inner))
        , m_judge(std::move(judge))
        , m_witness(std::move(witness))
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
        if (const std::optional<VfsError> refused = m_judge(from, to))
            return Result<void>(*refused);
        Result<void> renamed = m_inner->rename(from, to, cancel);
        if (renamed.ok() && m_witness)
            m_witness(from, to);
        return renamed;
    }
    Result<std::unique_ptr<QIODevice>> openRead(
        const VfsUri& target, qint64 expectedSize, const CancelToken& cancel) override
    {
        return m_inner->openRead(target, expectedSize, cancel);
    }
    Result<std::unique_ptr<QIODevice>> openWrite(
        const VfsUri& target, qint64 expectedSize, const CancelToken& cancel) override
    {
        return m_inner->openWrite(target, expectedSize, cancel);
    }

private:
    std::shared_ptr<MemoryFileSystem> m_inner;
    Judge m_judge;
    Witness m_witness;
};

} // namespace

/// Carrying out a batch of renames, where the order is the whole problem.
///
/// A rename onto a name that is still taken is refused, so a batch whose rows
/// pass names between them -- a swap, a chain of shifts, a photo set being
/// renumbered -- cannot simply be done in the order it was listed. The plan
/// already decides that such a batch is legal, on the grounds that every name is
/// free by the end of it. This is the half that has to make that true.
class TestRenameTask : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aSwapEndsWithBothFilesUnderTheOtherName();
    void aChainShiftsEveryFileAlongWithoutOverwritingOne();
    void aLongerCycleUnwindsToo();
    void aRowThatFailsIsNamedAndTheRestStillGo();
    void nothingIsLeftUnderAWorkingName();
    void aSwapWhoseSecondHalfIsRefusedPutsTheFirstBack();
    void aSwapCancelledOnceTheFirstIsParkedPutsItBack();

private:
    /// Renames every `from -> to` pair in one batch, over the temp tree.
    RenameTask* rename(const QList<QPair<QString, QString>>& pairs);
    QByteArray contentsOf(const QString& name) const;

    std::unique_ptr<TaskManager> m_tasks;
    std::unique_ptr<VfsManager> m_vfs;
    std::unique_ptr<TempTree> m_tree;
};

void TestRenameTask::init()
{
    m_tree = std::make_unique<TempTree>();
    QVERIFY(m_tree->isValid());

    m_vfs = std::make_unique<VfsManager>();
    Mount mount;
    mount.id = QStringLiteral("local");
    mount.root = VfsUri::fromLocalPath(QStringLiteral("/"));
    mount.fileSystem = std::make_shared<LocalFileSystem>();
    m_vfs->addMount(mount);

    m_tasks = std::make_unique<TaskManager>();
}

void TestRenameTask::cleanup()
{
    m_tasks.reset();
    m_vfs.reset();
    m_tree.reset();
}

RenameTask* TestRenameTask::rename(const QList<QPair<QString, QString>>& pairs)
{
    QList<RenamePlan::Entry> entries;
    for (const auto& [from, to] : pairs) {
        RenamePlan::Entry entry;
        entry.source = m_tree->rootUri().child(from);
        entry.originalName = from;
        entry.newName = to;
        entries.append(entry);
    }

    auto* task = new RenameTask(m_vfs.get(), entries);
    m_tasks->submit(task);
    return waitForTask(task, 30000) ? task : nullptr;
}

QByteArray TestRenameTask::contentsOf(const QString& name) const
{
    QFile file(m_tree->absolute(name));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

void TestRenameTask::aSwapEndsWithBothFilesUnderTheOtherName()
{
    // Two files trading names. Done in the order they were listed, the first
    // rename is refused because the second file is still standing on the name --
    // and the batch ends with nothing renamed and two failures, for a batch the
    // plan said was fine.
    QVERIFY(m_tree->writeFile(QStringLiteral("a.txt"), QByteArray("was a")));
    QVERIFY(m_tree->writeFile(QStringLiteral("b.txt"), QByteArray("was b")));

    RenameTask* task = rename({ { QStringLiteral("a.txt"), QStringLiteral("b.txt") },
        { QStringLiteral("b.txt"), QStringLiteral("a.txt") } });
    QVERIFY(task != nullptr);
    QVERIFY2(task->failures().isEmpty(), qPrintable(task->failures().join(QStringLiteral("; "))));
    QCOMPARE(task->renamedCount(), 2);

    QCOMPARE(contentsOf(QStringLiteral("a.txt")), QByteArray("was b"));
    QCOMPARE(contentsOf(QStringLiteral("b.txt")), QByteArray("was a"));
}

void TestRenameTask::aChainShiftsEveryFileAlongWithoutOverwritingOne()
{
    // Renumbering: every file takes the next one's name. Done in the listed
    // order each rename lands on an occupied name; done in reverse it works.
    // Nothing may be overwritten on the way, whichever order it picks.
    QVERIFY(m_tree->writeFile(QStringLiteral("1.txt"), QByteArray("one")));
    QVERIFY(m_tree->writeFile(QStringLiteral("2.txt"), QByteArray("two")));
    QVERIFY(m_tree->writeFile(QStringLiteral("3.txt"), QByteArray("three")));

    RenameTask* task = rename({ { QStringLiteral("1.txt"), QStringLiteral("2.txt") },
        { QStringLiteral("2.txt"), QStringLiteral("3.txt") },
        { QStringLiteral("3.txt"), QStringLiteral("4.txt") } });
    QVERIFY(task != nullptr);
    QVERIFY2(task->failures().isEmpty(), qPrintable(task->failures().join(QStringLiteral("; "))));
    QCOMPARE(task->renamedCount(), 3);

    QCOMPARE(contentsOf(QStringLiteral("2.txt")), QByteArray("one"));
    QCOMPARE(contentsOf(QStringLiteral("3.txt")), QByteArray("two"));
    QCOMPARE(contentsOf(QStringLiteral("4.txt")), QByteArray("three"));
    QVERIFY2(!QFile::exists(m_tree->absolute(QStringLiteral("1.txt"))), "the first name is given up");
}

void TestRenameTask::aLongerCycleUnwindsToo()
{
    // Three files going round: a to b, b to c, c to a. There is no order that
    // avoids an occupied name, so one of them has to stand somewhere else for a
    // moment.
    QVERIFY(m_tree->writeFile(QStringLiteral("a.txt"), QByteArray("was a")));
    QVERIFY(m_tree->writeFile(QStringLiteral("b.txt"), QByteArray("was b")));
    QVERIFY(m_tree->writeFile(QStringLiteral("c.txt"), QByteArray("was c")));

    RenameTask* task = rename({ { QStringLiteral("a.txt"), QStringLiteral("b.txt") },
        { QStringLiteral("b.txt"), QStringLiteral("c.txt") },
        { QStringLiteral("c.txt"), QStringLiteral("a.txt") } });
    QVERIFY(task != nullptr);
    QVERIFY2(task->failures().isEmpty(), qPrintable(task->failures().join(QStringLiteral("; "))));
    QCOMPARE(task->renamedCount(), 3);

    QCOMPARE(contentsOf(QStringLiteral("b.txt")), QByteArray("was a"));
    QCOMPARE(contentsOf(QStringLiteral("c.txt")), QByteArray("was b"));
    QCOMPARE(contentsOf(QStringLiteral("a.txt")), QByteArray("was c"));
}

void TestRenameTask::aRowThatFailsIsNamedAndTheRestStillGo()
{
    // A file that went away between the preview and the commit. Stopping there
    // would leave the batch half applied with no record of where; the row is
    // named and the others are carried out.
    QVERIFY(m_tree->writeFile(QStringLiteral("here.txt"), QByteArray("here")));
    QVERIFY(m_tree->writeFile(QStringLiteral("also.txt"), QByteArray("also")));

    QList<RenamePlan::Entry> entries;
    for (const auto& pair : { std::pair { QStringLiteral("gone.txt"), QStringLiteral("gone-new.txt") },
             std::pair { QStringLiteral("here.txt"), QStringLiteral("here-new.txt") },
             std::pair { QStringLiteral("also.txt"), QStringLiteral("also-new.txt") } }) {
        RenamePlan::Entry entry;
        entry.source = m_tree->rootUri().child(pair.first);
        entry.originalName = pair.first;
        entry.newName = pair.second;
        entries.append(entry);
    }

    auto* task = new RenameTask(m_vfs.get(), entries);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QCOMPARE(task->renamedCount(), 2);
    QCOMPARE(task->failures().size(), 1);
    QVERIFY2(
        task->failures().first().contains(QStringLiteral("gone.txt")), qPrintable(task->failures().first()));
    QCOMPARE(contentsOf(QStringLiteral("here-new.txt")), QByteArray("here"));
    QCOMPARE(contentsOf(QStringLiteral("also-new.txt")), QByteArray("also"));
}

void TestRenameTask::nothingIsLeftUnderAWorkingName()
{
    // The temporary name a cycle needs is a real file for a moment. If a batch
    // ever ended with one still on disk, the user would be left with a file
    // called something they did not ask for and no way to know which.
    QVERIFY(m_tree->writeFile(QStringLiteral("a.txt"), QByteArray("was a")));
    QVERIFY(m_tree->writeFile(QStringLiteral("b.txt"), QByteArray("was b")));

    QVERIFY(rename({ { QStringLiteral("a.txt"), QStringLiteral("b.txt") },
        { QStringLiteral("b.txt"), QStringLiteral("a.txt") } }));

    const QStringList entries = QDir(m_tree->path()).entryList(QDir::Files | QDir::Hidden, QDir::Name);
    QCOMPARE(entries, QStringList({ QStringLiteral("a.txt"), QStringLiteral("b.txt") }));
}

namespace {

/// Runs a swap of /a.txt and /b.txt on a memory drive whose renames `judge`
/// decides, and answers what the folder holds afterwards with each file's
/// contents.
QMap<QString, QByteArray> swapOnAJudgedDrive(const DriveThatJudgesRenames::Judge& judge, TaskManager& tasks,
    RenameTask** taskOut, const DriveThatJudgesRenames::Witness& witness = {},
    const std::function<void(RenameTask*)>& onCreated = {})
{
    auto memory = std::make_shared<MemoryFileSystem>();
    memory->addFile(QStringLiteral("/a.txt"), QByteArray("was a"));
    memory->addFile(QStringLiteral("/b.txt"), QByteArray("was b"));

    VfsManager vfs;
    Mount mount;
    mount.id = QStringLiteral("memory");
    mount.root = VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/"));
    mount.fileSystem = std::make_shared<DriveThatJudgesRenames>(memory, judge, witness);
    vfs.addMount(mount);

    QList<RenamePlan::Entry> entries;
    for (const auto& [from, to] : { std::pair { QStringLiteral("a.txt"), QStringLiteral("b.txt") },
             std::pair { QStringLiteral("b.txt"), QStringLiteral("a.txt") } }) {
        RenamePlan::Entry entry;
        entry.source = VfsUri(QStringLiteral("mem"), QString(), QLatin1Char('/') + from);
        entry.originalName = from;
        entry.newName = to;
        entries.append(entry);
    }
    auto* task = new RenameTask(&vfs, entries);
    if (onCreated)
        onCreated(task);
    tasks.submit(task);
    *taskOut = waitForTask(task, 30000) ? task : nullptr;

    QMap<QString, QByteArray> found;
    const Result<FileEntryList> listed
        = memory->list(VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/")), CancelToken {});
    for (const FileEntry& entry : listed.value()) {
        Result<std::unique_ptr<QIODevice>> open = memory->openRead(entry.uri);
        found.insert(entry.name, open.ok() ? open.value()->readAll() : QByteArray());
    }
    return found;
}

} // namespace

/// A swap whose second rename is refused.
///
/// The first file was parked under its new name plus .mole-renaming to break
/// the cycle; the second could not move, so the first could not take its name
/// either -- and stayed under the parking name, with nothing saying where it had
/// gone. It goes back to the name it started with. See MOLE-530.
void TestRenameTask::aSwapWhoseSecondHalfIsRefusedPutsTheFirstBack()
{
    RenameTask* task = nullptr;
    const QMap<QString, QByteArray> found = swapOnAJudgedDrive(
        [](const VfsUri& from, const VfsUri&) -> std::optional<VfsError> {
            if (from.fileName() == QLatin1String("b.txt"))
                return VfsError::make(VfsError::AccessDenied, QStringLiteral("refused"));
            return std::nullopt;
        },
        *m_tasks, &task);
    QVERIFY(task);

    QCOMPARE(found.value(QStringLiteral("a.txt")), QByteArray("was a"));
    QCOMPARE(found.value(QStringLiteral("b.txt")), QByteArray("was b"));
    QCOMPARE(found.size(), 2);
    QVERIFY(!task->failures().isEmpty());
}

/// The same swap, cancelled as the first file is parked. The task returned
/// with the file under the parking name. See MOLE-530.
void TestRenameTask::aSwapCancelledOnceTheFirstIsParkedPutsItBack()
{
    RenameTask* task = nullptr;
    RenameTask* running = nullptr;
    const QMap<QString, QByteArray> found = swapOnAJudgedDrive(
        [](const VfsUri&, const VfsUri&) -> std::optional<VfsError> { return std::nullopt; }, *m_tasks, &task,
        [&running](const VfsUri&, const VfsUri& to) {
            if (to.fileName().endsWith(QLatin1String(".mole-renaming")))
                running->requestCancel();
        },
        [&running](RenameTask* created) { running = created; });
    QVERIFY(task);

    QCOMPARE(found.value(QStringLiteral("a.txt")), QByteArray("was a"));
    QCOMPARE(found.value(QStringLiteral("b.txt")), QByteArray("was b"));
    QCOMPARE(found.size(), 2);
}

MOLE_TEST_MAIN(TestRenameTask)

#include "tst_RenameTask.moc"
