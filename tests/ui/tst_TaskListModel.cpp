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
    /// Ends it as a failure, with a reason.
    void breakDown(const QString& why)
    {
        m_why = why;
        m_release.store(true);
    }
    using Task::isCancelRequested;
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
        if (!m_why.isEmpty())
            fail({ VfsError::IoError, m_why });
    }

private:
    QString m_why;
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
    void aTaskThatEndsMovesToTheFrontOfWhatHasFinished();
    void housekeepingIsInNeitherHalf();
    void stoppingATaskStopsThatOneAndNotItsNeighbour();
    void cancelAllStopsWhatIsListedAndNothingElse();
    void failuresAreCountedUntilTheyHaveBeenSeen();

private:
    /// Submits a task that runs until it is told not to, and waits for it to.
    HeldTask* running(const QString& title)
    {
        auto* task = new HeldTask(title);
        m_tasks->submit(task);
        return waitFor([task] { return task->state() == Task::State::Running; }) ? task : nullptr;
    }
    static QStringList titlesIn(const TaskHalfModel* half)
    {
        QStringList titles;
        for (int row = 0; row < half->rowCount(); ++row)
            titles.append(half->index(row, 0).data(TaskListModel::TitleRole).toString());
        return titles;
    }
    static QString idOf(const TaskHalfModel* half, int row)
    {
        return half->index(row, 0).data(TaskListModel::TaskIdRole).toString();
    }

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

    m_model->cancelTask(m_model->index(0, 0).data(TaskListModel::TaskIdRole).toString());
    QVERIFY(waitFor([task] { return task->isFinished(); }, 15000));
    QCOMPARE(task->state(), Task::State::Cancelled);
    QVERIFY2(measured < 3, "stopping the row did not stop the walk");
    // And it is still there to say it ran.
    QCOMPARE(m_model->rowCount(), 1);
    QCOMPARE(m_model->finishedCount(), 1);
}

/// Running work and finished work are two lists, and a row goes from one to the
/// other by finishing. See MOLE-556.
void TestTaskListModel::aTaskThatEndsMovesToTheFrontOfWhatHasFinished()
{
    build();
    HeldTask* one = running(QStringLiteral("one"));
    HeldTask* two = running(QStringLiteral("two"));
    HeldTask* three = running(QStringLiteral("three"));
    QVERIFY(one && two && three);
    // Oldest first, so a new one does not push a row out from under the pointer.
    QCOMPARE(titlesIn(m_model->running()),
        QStringList({ QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three") }));
    QCOMPARE(m_model->finished()->count(), 0);

    QSignalSpy counted(m_model->finished(), &TaskHalfModel::countChanged);
    two->release();
    QVERIFY(waitFor([this] { return m_model->finished()->count() == 1; }));
    QVERIFY(counted.count() > 0);
    QCOMPARE(titlesIn(m_model->running()), QStringList({ QStringLiteral("one"), QStringLiteral("three") }));

    // In the order they ended, which is not the order they started in: what just
    // ended is what somebody opens this list to find.
    one->release();
    QVERIFY(waitFor([this] { return m_model->finished()->count() == 2; }));
    QCOMPARE(titlesIn(m_model->finished()), QStringList({ QStringLiteral("one"), QStringLiteral("two") }));
    QCOMPARE(m_model->running()->count(), 1);

    m_model->clearFinished();
    QCOMPARE(m_model->finished()->count(), 0);
    QCOMPARE(titlesIn(m_model->running()), QStringList { QStringLiteral("three") });
}

void TestTaskListModel::housekeepingIsInNeitherHalf()
{
    build();
    auto* quiet = new HeldTask(QStringLiteral("free space"));
    quiet->setBackground(true);
    m_tasks->submit(quiet);
    QVERIFY(waitFor([quiet] { return quiet->state() == Task::State::Running; }));
    QCOMPARE(m_model->running()->count(), 0);
    quiet->release();
    QVERIFY(waitFor([quiet] { return quiet->isFinished(); }));
    drainEvents();
    QCOMPARE(m_model->finished()->count(), 0);
}

/// `cancel(int row)` took a row of the whole list. Handed a row of the running
/// ones it stopped a different task -- a stop button stopping the wrong copy --
/// so a task is named by its id now, and the call that took a row is gone.
void TestTaskListModel::stoppingATaskStopsThatOneAndNotItsNeighbour()
{
    build();
    HeldTask* older = running(QStringLiteral("older"));
    QVERIFY(older);
    older->release();
    QVERIFY(waitFor([this] { return m_model->finished()->count() == 1; }));
    HeldTask* first = running(QStringLiteral("first"));
    HeldTask* second = running(QStringLiteral("second"));
    QVERIFY(first && second);

    m_model->cancelTask(idOf(m_model->running(), 1));
    QVERIFY(waitFor([second] { return second->isFinished(); }));
    QCOMPARE(second->state(), Task::State::Cancelled);
    QCOMPARE(first->state(), Task::State::Running);

    // A row that has already gone names nothing.
    m_model->cancelTask(QStringLiteral("no such task"));
    m_model->cancelTask(QString());
    QCOMPARE(first->state(), Task::State::Running);
}

void TestTaskListModel::cancelAllStopsWhatIsListedAndNothingElse()
{
    build();
    auto* quiet = new HeldTask(QStringLiteral("free space"));
    quiet->setBackground(true);
    m_tasks->submit(quiet);
    HeldTask* one = running(QStringLiteral("one"));
    HeldTask* two = running(QStringLiteral("two"));
    QVERIFY(one && two);
    QVERIFY(waitFor([quiet] { return quiet->state() == Task::State::Running; }));

    m_model->cancelAll();
    QVERIFY(waitFor([one, two] { return one->isFinished() && two->isFinished(); }));
    // A button under a list of two rows stops those two. This one was never on
    // the list, and nobody looking at it could have known they were stopping it.
    QVERIFY(!quiet->isCancelRequested());
    QCOMPARE(quiet->state(), Task::State::Running);
    quiet->release();
}

void TestTaskListModel::failuresAreCountedUntilTheyHaveBeenSeen()
{
    build();
    QCOMPARE(m_model->unseenFailures(), 0);
    HeldTask* fine = running(QStringLiteral("fine"));
    HeldTask* broken = running(QStringLiteral("broken"));
    HeldTask* worse = running(QStringLiteral("worse"));
    QVERIFY(fine && broken && worse);
    QSignalSpy told(m_model.get(), &TaskListModel::unseenFailuresChanged);

    fine->release();
    broken->breakDown(QStringLiteral("no room"));
    QVERIFY(waitFor([this] { return m_model->finished()->count() == 2; }));
    QCOMPARE(m_model->unseenFailures(), 1);
    QCOMPARE(told.count(), 1);

    m_model->markFailuresSeen();
    QCOMPARE(m_model->unseenFailures(), 0);
    worse->breakDown(QStringLiteral("no room"));
    QVERIFY(waitFor([this] { return m_model->unseenFailures() == 1; }));

    // Cleared out of the list is nothing left to go and look at.
    m_model->clearFinished();
    QCOMPARE(m_model->unseenFailures(), 0);
}

MOLE_TEST_MAIN(TestTaskListModel)
#include "tst_TaskListModel.moc"
