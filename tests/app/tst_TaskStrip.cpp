#include "support/MoleTestMain.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/Palette.h"
#include "ui/models/TaskListModel.h"

#include "core/tasks/TaskManager.h"

#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <memory>

using namespace mole;
using namespace mole::test;

/// The task strip as somebody meets it: what it opens on, what a tab may hide,
/// and whether the button that stops a task is one that can be hit. What the two
/// lists hold is the model's, and tst_TaskListModel's. See MOLE-556.
class TestTaskStrip : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void theStopButtonsAreBigEnoughAndApart();
    void aTitleHasTheRoomThereIs();
    void theWholeRowLightsUpWithItsButton();
    void stoppingARowStopsThatTask();
    void itOpensOnWhatIsRunning();
    void aTaskEndingDoesNotChangeTheTab();
    void aFailureBehindTheOtherTabIsMarkedUntilItIsLookedAt();
    void aFinishedRowSaysHowItEndedAndHasNoButton();
    void theOneBulkActionBelongsToTheTab();
    void collapsedTheTitleTakesTheRoomThatIsThere();

private:
    /// A task that runs until it is released, stopped, or told to fail.
    struct Held
    {
        ScriptedTask* task = nullptr;
        std::shared_ptr<std::atomic_bool> release = std::make_shared<std::atomic_bool>(false);
        std::shared_ptr<std::atomic_bool> breakDown = std::make_shared<std::atomic_bool>(false);
    };
    Held start(const QString& title);
    void open();
    /// Clicks a tab of the open strip.
    void show(const QString& tab);
    /// What is on the screen under a name, top to bottom.
    QList<QQuickItem*> shown(const QString& name) const;
    /// The same, once there are `count` of them: a list makes its rows when it is
    /// next laid out, which is not when the model changed. Empty when there never
    /// are, so the size is still the thing to assert.
    QList<QQuickItem*> shown(const QString& name, int count) const;
    /// Whether the one item under `name` comes to say `text`.
    bool says(const QString& name, const QString& text) const;
    /// Whether nothing comes to be on the screen under `name`.
    bool noneShown(const QString& name) const
    {
        return m_harness->until([&] { return shown(name).isEmpty(); });
    }

    std::unique_ptr<QmlAppHarness> m_harness;
};

void TestTaskStrip::init()
{
    m_harness = std::make_unique<QmlAppHarness>();
    QString error;
    QVERIFY2(m_harness->start({}, &error), qPrintable(error));
}

void TestTaskStrip::cleanup()
{
    m_harness.reset();
}

TestTaskStrip::Held TestTaskStrip::start(const QString& title)
{
    Held held;
    held.task
        = new ScriptedTask(title, [release = held.release, breakDown = held.breakDown](ScriptedTask& self) {
              while (!release->load() && !breakDown->load() && !self.isCancelRequested())
                  QThread::msleep(2);
              if (breakDown->load())
                  self.fail({ VfsError::IoError, QStringLiteral("There is no room left on the drive") });
          });
    m_harness->app()->services().tasks->submit(held.task);
    m_harness->until([&held] { return held.task->state() == Task::State::Running; });
    return held;
}

void TestTaskStrip::open()
{
    QQuickItem* expander = m_harness->item(QStringLiteral("taskStripExpander"));
    QVERIFY(expander);
    QVERIFY(m_harness->clickOn(expander));
    m_harness->settle(4);
}

void TestTaskStrip::show(const QString& tab)
{
    QQuickItem* item = m_harness->item(tab);
    QVERIFY(item && item->isVisible());
    QVERIFY(m_harness->clickOn(item));
    m_harness->settle(4);
}

QList<QQuickItem*> TestTaskStrip::shown(const QString& name) const
{
    QList<QQuickItem*> out;
    for (QQuickItem* item : m_harness->items(name)) {
        if (item->isVisible())
            out.append(item);
    }
    std::sort(out.begin(), out.end(), [](const QQuickItem* a, const QQuickItem* b) {
        return a->mapToScene({}).y() < b->mapToScene({}).y();
    });
    return out;
}

QList<QQuickItem*> TestTaskStrip::shown(const QString& name, int count) const
{
    const bool there = m_harness->until([&] { return shown(name).size() == count; });
    return there ? shown(name) : QList<QQuickItem*> {};
}

bool TestTaskStrip::says(const QString& name, const QString& text) const
{
    return m_harness->until([&] {
        const QList<QQuickItem*> found = shown(name);
        return found.size() == 1 && found.first()->property("text").toString() == text;
    });
}

/// It was a bare × of 28 pixels, two pixels from the × of the next row, at the far
/// end of the window from the title it belonged to.
void TestTaskStrip::theStopButtonsAreBigEnoughAndApart()
{
    start(QStringLiteral("one"));
    start(QStringLiteral("two"));
    start(QStringLiteral("three"));
    open();

    const QList<QQuickItem*> buttons = shown(QStringLiteral("stopTask"), 3);
    QCOMPARE(buttons.size(), 3);
    const QQuickItem* list = m_harness->item(QStringLiteral("taskStripList"));
    QVERIFY(list);
    const qreal listBottom = list->mapToScene(QPointF(0, list->height())).y();
    qreal bottomOfLast = list->mapToScene({}).y() - 6;
    for (const QQuickItem* button : buttons) {
        QVERIFY(button->height() >= m_harness->app()->minimumTarget());
        QVERIFY(button->width() >= 64);
        const qreal top = button->mapToScene({}).y();
        QVERIFY2(top - bottomOfLast >= 6,
            qPrintable(QStringLiteral("%1 px between two buttons").arg(top - bottomOfLast)));
        bottomOfLast = top + button->height();
        // An outline at rest, so it is a button before the pointer gets there.
        const auto* ground = button->property("background").value<QQuickItem*>();
        QVERIFY(ground);
        const QObject* border = ground->property("border").value<QObject*>();
        QVERIFY(border && border->property("width").toInt() >= 1);
    }
    // And three of them without scrolling.
    QVERIFY(bottomOfLast <= listBottom);
}

void TestTaskStrip::aTitleHasTheRoomThereIs()
{
    start(QStringLiteral(
        "Copy “Photographs from the summer of 2019, the ones with the boat in them” to archive"));
    open();
    const QList<QQuickItem*> titles = shown(QStringLiteral("taskTitle"), 1);
    QCOMPARE(titles.size(), 1);
    QVERIFY2(titles.first()->implicitWidth() > 220, "the title is not long enough to prove anything");
    QVERIFY(!titles.first()->property("truncated").toBool());

    // And when it does run out, it is cut rather than pushed over its neighbours.
    start(QString(400, QLatin1Char('m')));
    m_harness->settle(4);
    const QList<QQuickItem*> both = shown(QStringLiteral("taskTitle"), 2);
    QCOMPARE(both.size(), 2);
    QVERIFY(both.last()->property("truncated").toBool());
    const QQuickItem* stop = shown(QStringLiteral("stopTask")).last();
    QVERIFY(both.last()->mapToScene(QPointF(both.last()->width(), 0)).x() < stop->mapToScene({}).x());
    QVERIFY(stop->mapToScene(QPointF(stop->width(), 0)).x() <= m_harness->window()->width());
}

void TestTaskStrip::theWholeRowLightsUpWithItsButton()
{
    start(QStringLiteral("one"));
    start(QStringLiteral("two"));
    open();
    const QList<QQuickItem*> rows = shown(QStringLiteral("runningTask"), 2);
    const QList<QQuickItem*> buttons = shown(QStringLiteral("stopTask"), 2);
    QCOMPARE(rows.size(), 2);

    for (const QString& theme : Palette::themeNames()) {
        m_harness->app()->setTheme(theme);
        const QColor hover = m_harness->app()->colour()->hover();
        // Not the strip's tint, on which `hover` cannot be told from nothing.
        const QQuickItem* body = m_harness->item(QStringLiteral("taskStripBody"));
        QCOMPARE(body->property("color").value<QColor>(), m_harness->app()->colour()->panel());

        m_harness->moveTo(m_harness->centreOf(buttons.at(1)));
        QVERIFY(m_harness->until([&] { return rows.at(1)->property("color").value<QColor>() == hover; }));
        QVERIFY(buttons.at(1)->property("hovered").toBool());
        QVERIFY(rows.at(0)->property("color").value<QColor>() != hover);

        m_harness->moveTo(rows.at(0)->mapToScene(QPointF(40, rows.at(0)->height() / 2)).toPoint());
        QVERIFY(m_harness->until([&] { return rows.at(0)->property("color").value<QColor>() == hover; }));
        QVERIFY(m_harness->until([&] { return rows.at(1)->property("color").value<QColor>() != hover; }));
    }
}

void TestTaskStrip::stoppingARowStopsThatTask()
{
    // One already finished, which is what made a row of this list a different row
    // of the list the button used to count in.
    const Held older = start(QStringLiteral("older"));
    older.release->store(true);
    QVERIFY(m_harness->until([&] { return older.task->isFinished(); }));
    const Held first = start(QStringLiteral("first"));
    const Held second = start(QStringLiteral("second"));
    open();

    const QList<QQuickItem*> buttons = shown(QStringLiteral("stopTask"), 2);
    QCOMPARE(buttons.size(), 2);
    QVERIFY(m_harness->clickOn(buttons.at(1)));
    QVERIFY(m_harness->until([&] { return second.task->isFinished(); }));
    QCOMPARE(second.task->state(), Task::State::Cancelled);
    QCOMPARE(first.task->state(), Task::State::Running);
}

void TestTaskStrip::itOpensOnWhatIsRunning()
{
    const Held one = start(QStringLiteral("one"));
    start(QStringLiteral("two"));
    one.release->store(true);
    QVERIFY(m_harness->until([&] { return one.task->isFinished(); }));

    open();
    QVERIFY(says(QStringLiteral("taskTitle"), QStringLiteral("two")));
    QCOMPARE(m_harness->item(QStringLiteral("runningTab"))->property("text").toString(),
        QStringLiteral("Running 1"));
    QCOMPARE(m_harness->item(QStringLiteral("finishedTab"))->property("text").toString(),
        QStringLiteral("Finished 1"));
    show(QStringLiteral("finishedTab"));
    QVERIFY(says(QStringLiteral("taskTitle"), QStringLiteral("one")));

    // Shut on the finished ones and opened again: running, every time.
    open();
    QVERIFY(noneShown(QStringLiteral("taskTitle")));
    open();
    QVERIFY(says(QStringLiteral("taskTitle"), QStringLiteral("two")));
}

void TestTaskStrip::aTaskEndingDoesNotChangeTheTab()
{
    const Held one = start(QStringLiteral("one"));
    open();
    QVERIFY(noneShown(QStringLiteral("taskStripEmpty")));
    one.release->store(true);
    QVERIFY(m_harness->until([&] { return one.task->isFinished(); }));
    m_harness->settle(4);

    // The last of them, so the list is empty and says so rather than turning into
    // the other one under the pointer.
    QVERIFY(says(QStringLiteral("taskStripEmpty"), QStringLiteral("Nothing running")));
    QVERIFY(m_harness->item(QStringLiteral("runningTab"))->property("current").toBool());

    // And the same the other way about: work starting does not bring it forward.
    show(QStringLiteral("finishedTab"));
    start(QStringLiteral("two"));
    m_harness->settle(4);
    QVERIFY(m_harness->item(QStringLiteral("finishedTab"))->property("current").toBool());
    QVERIFY(says(QStringLiteral("taskTitle"), QStringLiteral("one")));
}

void TestTaskStrip::aFailureBehindTheOtherTabIsMarkedUntilItIsLookedAt()
{
    const Held fine = start(QStringLiteral("fine"));
    const Held one = start(QStringLiteral("one"));
    const Held two = start(QStringLiteral("two"));
    const Held three = start(QStringLiteral("three"));
    open();
    fine.release->store(true);
    QVERIFY(m_harness->until([&] { return fine.task->isFinished(); }));
    m_harness->settle(4);
    QVERIFY2(shown(QStringLiteral("failureMark")).isEmpty(), "a task that ended well is nothing to mark");

    one.breakDown->store(true);
    two.breakDown->store(true);
    QVERIFY(m_harness->until([&] { return one.task->isFinished() && two.task->isFinished(); }));
    m_harness->settle(4);
    QVERIFY(says(QStringLiteral("failureMark"), QStringLiteral("2 failed")));
    QCOMPARE(shown(QStringLiteral("failureMark")).first()->property("color").value<QColor>(),
        m_harness->app()->colour()->bad());

    show(QStringLiteral("finishedTab"));
    QVERIFY(noneShown(QStringLiteral("failureMark")));

    // One that fails in front of somebody has been seen, there and back again.
    three.breakDown->store(true);
    QVERIFY(m_harness->until([&] { return three.task->isFinished(); }));
    m_harness->settle(4);
    QVERIFY(noneShown(QStringLiteral("failureMark")));
    show(QStringLiteral("runningTab"));
    QVERIFY(noneShown(QStringLiteral("failureMark")));
}

void TestTaskStrip::aFinishedRowSaysHowItEndedAndHasNoButton()
{
    const Held stopped = start(QStringLiteral("stopped"));
    const Held failed = start(QStringLiteral("failed"));
    const Held done = start(QStringLiteral("done"));
    // One at a time, because the list is in the order they end.
    stopped.task->requestCancel();
    QVERIFY(m_harness->until([&] { return stopped.task->isFinished(); }));
    failed.breakDown->store(true);
    QVERIFY(m_harness->until([&] { return failed.task->isFinished(); }));
    done.release->store(true);
    QVERIFY(m_harness->until([&] { return done.task->isFinished(); }));
    open();
    show(QStringLiteral("finishedTab"));

    const QList<QQuickItem*> outcomes = shown(QStringLiteral("taskOutcome"), 3);
    QCOMPARE(outcomes.size(), 3);
    QCOMPARE(outcomes.at(0)->property("text").toString(), QStringLiteral("Done"));
    QCOMPARE(outcomes.at(1)->property("text").toString(),
        QStringLiteral("Failed — There is no room left on the drive"));
    QCOMPARE(outcomes.at(1)->property("color").value<QColor>(), m_harness->app()->colour()->bad());
    QCOMPARE(outcomes.at(2)->property("text").toString(), QStringLiteral("Cancelled"));
    QVERIFY(outcomes.at(2)->property("color").value<QColor>() != m_harness->app()->colour()->bad());
    QVERIFY(noneShown(QStringLiteral("stopTask")));
}

void TestTaskStrip::theOneBulkActionBelongsToTheTab()
{
    const Held one = start(QStringLiteral("one"));
    const Held two = start(QStringLiteral("two"));
    one.release->store(true);
    QVERIFY(m_harness->until([&] { return one.task->isFinished(); }));
    m_harness->settle(4);
    // Shut, there is no list for either of them to be about.
    QVERIFY(noneShown(QStringLiteral("cancelAllTasks")));
    QVERIFY(noneShown(QStringLiteral("clearFinishedTasks")));

    open();
    QVERIFY(noneShown(QStringLiteral("clearFinishedTasks")));
    const QList<QQuickItem*> cancelAll = shown(QStringLiteral("cancelAllTasks"), 1);
    QCOMPARE(cancelAll.size(), 1);
    QVERIFY(m_harness->clickOn(cancelAll.first()));
    QVERIFY(m_harness->until([&] { return two.task->isFinished(); }));

    show(QStringLiteral("finishedTab"));
    QVERIFY(noneShown(QStringLiteral("cancelAllTasks")));
    const QList<QQuickItem*> clear = shown(QStringLiteral("clearFinishedTasks"), 1);
    QCOMPARE(clear.size(), 1);
    QVERIFY(m_harness->clickOn(clear.first()));
    QVERIFY(m_harness->until([this] { return m_harness->app()->tasks()->rowCount() == 0; }));
    m_harness->settle(4);
    QVERIFY(says(QStringLiteral("taskStripEmpty"), QStringLiteral("Nothing finished")));
}

void TestTaskStrip::collapsedTheTitleTakesTheRoomThatIsThere()
{
    start(QStringLiteral(
        "Copy “Photographs from the summer of 2019, the ones with the boat in them” to archive"));
    m_harness->settle(4);
    const QQuickItem* title = m_harness->item(QStringLiteral("activeTaskTitle"));
    QVERIFY(title && title->isVisible());
    QVERIFY2(title->implicitWidth() > 320, "the title is not long enough to prove anything");
    QVERIFY(!title->property("truncated").toBool());
}

MOLE_TEST_MAIN_GUI(TestTaskStrip)
#include "tst_TaskStrip.moc"
