#include "support/MoleTestMain.h"
#include "support/TestSupport.h"
#include "ui/models/TaskListModel.h"

#include "core/tasks/FolderSizesTask.h"
#include "core/tasks/TaskManager.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QSignalSpy>
#include <QThread>

#include <atomic>

using namespace mole;
using namespace mole::test;

namespace {

/// A task the test starts and stops on command, so "while something is
/// running" is a state the assertions can actually stand in.
class HeldTask final : public Task
{
public:
    explicit HeldTask(QString title)
        : Task(std::move(title))
    {
    }

    void release() { m_release.store(true); }
    using Task::setBackground;
    using Task::setProgress;
    using Task::setStatusText;

protected:
    void run() override
    {
        setStatusText(QStringLiteral("halfway"));
        setProgress(50);
        while (!m_release.load() && !isCancelRequested())
            QThread::msleep(5);
    }

private:
    std::atomic_bool m_release { false };
};

/// Housekeeping the user never asked for.
class QuietTask final : public Task
{
public:
    QuietTask()
        : Task(QStringLiteral("free space"))
    {
        setBackground(true);
    }

protected:
    void run() override { }
};

} // namespace

/// The strip's view of the task list: what is running, what has finished, and
/// what it must not show at all.
class TestTaskListModel : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();

    void reportsWhatIsRunning();
    void saysNothingWhenIdle();
    void countsWhatHasFinished();
    void hidesBackgroundHousekeeping();
    void doesNotCountHousekeepingAsRunning();
    void summaryIsNotifiedNotPolled();
    void measuringFoldersIsARowThatCanBeStopped();

private:
    std::unique_ptr<TaskManager> m_tasks;
    std::unique_ptr<TaskListModel> m_model;

    void build()
    {
        m_tasks = std::make_unique<TaskManager>();
        m_model = std::make_unique<TaskListModel>(m_tasks.get());
    }
};

void TestTaskListModel::cleanup()
{
    // This is the suite MOLE-273 was found in, and this is the whole fix for it.
    // `build()` used to reassign the manager at the top of the *next* case, which
    // destroys the old one -- but by then the harness has already written the
    // name of the test function it is entering, and a task from the previous case
    // still logging "started" from a pool thread reads that same global. Every
    // assertion passed and ThreadSanitizer failed the run every time.
    //
    // The destructor cancels and joins, and HeldTask's loop watches
    // isCancelRequested(), so nothing here waits on a task nobody released.
    //
    // And it goes first, before the model. The other order looks safer -- sever
    // the connections, then stop the tasks -- and is the one that races: a task
    // emitting from a pool thread into a receiver being destroyed on this one is
    // what ThreadSanitizer caught in tst_DriveListModel. AppController's own
    // shutdown has said so all along: the task manager, which joins its pool,
    // has to go first.
    m_tasks.reset();
    m_model.reset();
}

void TestTaskListModel::reportsWhatIsRunning()
{
    build();
    auto* held = new HeldTask(QStringLiteral("Copy notes.txt"));
    m_tasks->submit(held);

    // A count alone reads as decoration. The strip needs to say what is
    // happening, which means the model has to know.
    QVERIFY(waitFor([this] { return m_model->activeTitle() == QStringLiteral("Copy notes.txt"); }));
    QVERIFY(waitFor([this] { return m_model->activeProgress() == 50; }));
    QCOMPARE(m_model->activeStatus(), QStringLiteral("halfway"));

    held->release();
    QVERIFY(waitFor([held] { return held->isFinished(); }));
    QVERIFY(waitFor([this] { return m_model->activeTitle().isEmpty(); }));
}

void TestTaskListModel::saysNothingWhenIdle()
{
    build();
    QCOMPARE(m_model->activeTitle(), QString());
    QCOMPARE(m_model->activeStatus(), QString());
    // Unknown, not zero: an indeterminate bar reads as working, a bar at zero
    // reads as stuck.
    QCOMPARE(m_model->activeProgress(), -1);
    QCOMPARE(m_model->finishedCount(), 0);
}

void TestTaskListModel::countsWhatHasFinished()
{
    build();
    auto* held = new HeldTask(QStringLiteral("one"));
    m_tasks->submit(held);
    QVERIFY(waitFor([this] { return !m_model->activeTitle().isEmpty(); }));
    QCOMPARE(m_model->finishedCount(), 0);

    held->release();
    QVERIFY(waitFor([this] { return m_model->finishedCount() == 1; }));

    // "Clear finished" appears on this number, so it must not count the row
    // that is still going.
    auto* second = new HeldTask(QStringLiteral("two"));
    m_tasks->submit(second);
    QVERIFY(waitFor([this] { return !m_model->activeTitle().isEmpty(); }));
    QCOMPARE(m_model->finishedCount(), 1);
    second->release();
}

void TestTaskListModel::hidesBackgroundHousekeeping()
{
    build();
    m_tasks->submit(new QuietTask());
    drainEvents();

    // A free-space check every minute would push the user's own copy off the
    // strip within the hour.
    QCOMPARE(m_model->rowCount(), 0);
    QCOMPARE(m_model->activeTitle(), QString());
    QCOMPARE(m_model->finishedCount(), 0);
}

void TestTaskListModel::summaryIsNotifiedNotPolled()
{
    build();
    QSignalSpy summary(m_model.get(), &TaskListModel::activeSummaryChanged);

    auto* held = new HeldTask(QStringLiteral("Copy"));
    m_tasks->submit(held);
    QVERIFY(waitFor([&summary] { return summary.count() > 0; }));

    // Counted before releasing, or the signal being waited for has already
    // been emitted by the time the baseline is taken.
    const int beforeFinish = summary.count();
    held->release();

    // Without the signal the strip would only update when something else
    // happened to repaint it, which is how a progress bar comes to look frozen.
    QVERIFY(waitFor([&summary, beforeFinish] { return summary.count() > beforeFinish; }));
    QVERIFY(waitFor([this] { return m_model->activeTitle().isEmpty(); }));
}

void TestTaskListModel::doesNotCountHousekeepingAsRunning()
{
    build();

    auto* quiet = new HeldTask(QStringLiteral("free space"));
    quiet->setBackground(true);
    m_tasks->submit(quiet);
    QVERIFY(waitFor([quiet] { return quiet->state() == Task::State::Running; }));

    // The strip hides a background check from its list. Reporting it in
    // "1 running" would be the same information leaking back in by another
    // door -- and it made a transfer test see work that was never started.
    QCOMPARE(m_model->rowCount(), 0);
    QCOMPARE(m_model->activeCount(), 0);

    auto* real = new HeldTask(QStringLiteral("Copy"));
    m_tasks->submit(real);
    QVERIFY(waitFor([this] { return m_model->activeCount() == 1; }));

    quiet->release();
    real->release();
}

void TestTaskListModel::measuringFoldersIsARowThatCanBeStopped()
{
    // The strip read "No background work" through a measurement that ran for
    // minutes, because the task called itself housekeeping. See MOLE-555.
    build();
    // A drive that takes its time, so the walk is still going when it is stopped.
    auto slow = std::make_shared<MemoryFileSystem>();
    for (const QString& name : { QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three") })
        slow->addFile(QStringLiteral("/%1/a.bin").arg(name), QByteArray(100, 'a'));
    slow->setListDelayMs(300);
    auto* task = new FolderSizesTask(slow,
        { VfsUri::fromString(QStringLiteral("mem://slow/one")),
            VfsUri::fromString(QStringLiteral("mem://slow/two")),
            VfsUri::fromString(QStringLiteral("mem://slow/three")) });
    int measured = 0;
    connect(task, &FolderSizesTask::folderSized, task, [&measured] { ++measured; });
    m_tasks->submit(task);

    QCOMPARE(m_model->rowCount(), 1);
    QCOMPARE(m_model->index(0, 0).data(TaskListModel::TitleRole).toString(),
        QStringLiteral("Measure 3 folders"));
    QVERIFY(waitFor([task] { return task->state() == Task::State::Running; }));
    QCOMPARE(m_model->activeCount(), 1);

    m_model->cancel(0);
    QVERIFY(waitFor([task] { return task->isFinished(); }, 15000));
    QCOMPARE(task->state(), Task::State::Cancelled);
    QVERIFY2(measured < 3, "stopping the row did not stop the walk");
    // And it is still there to say it ran.
    QCOMPARE(m_model->rowCount(), 1);
    QCOMPARE(m_model->finishedCount(), 1);
}

MOLE_TEST_MAIN(TestTaskListModel)
#include "tst_TaskListModel.moc"
