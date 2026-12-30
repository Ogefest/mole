#include "plugins/builtin/BrowserFeature.h"
#include "plugins/builtin/BuiltinPlugin.h"
#include "support/FaultyFileSystem.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/models/BrowserPaneController.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"

#include "core/CoreMetaTypes.h"
#include "core/tasks/TaskManager.h"
#include "core/tasks/TransferTask.h"
#include "core/vfs/VfsManager.h"
#include "core/vfs/VfsUri.h"
#include "core/vfs/backends/LocalFileSystem.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

using namespace mole;
using namespace mole::test;

/// Drives the real QML through real key events.
///
/// The model-level tests already prove the controllers move a cursor; what
/// they cannot prove is that a keystroke ever reaches them. That gap is where
/// the arrow keys quietly stopped working, so this suite exists to close it.
class TestKeyboardNavigation : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void focusSurvivesWindowReactivation();
    void downArrowMovesTheCursor();
    void upArrowMovesBack();
    void cursorStopsAtBothEnds();
    void homeAndEndJump();
    void enterOpensTheFolderUnderTheCursor();
    void backspaceGoesUp();
    void insertTicksAndAdvances();
    void spaceTicksAndAdvancesAsInsertDoes();
    void pathBarOwnsTheKeyboardWhileEditing();
    void typingInThePathBarStillWorks();
    void enterWorksEvenWhenARowHoldsFocus();
    void listHasFocusOnStartup();
    void enterStillOpensFoldersAfterReactivation();
    void switchingTabsPutsTheKeyboardBackOnTheList();
    void enterWorksWhenFocusIsOutsideThePane();
    void typingIsNeverStolenByTheFallback();
    void searchTabStartsWhereTheUserIs();
    void ctrlGFocusesThePathBar();
    void cursorStaysInStepAfterAClick();
    void enterOpensTheRightRowAfterNavigating();
    void ctrlArrowsNavigateHistory();
    void theKeyboardKeepsWorkingWhileAnErrorIsOnScreen();
    void deleteAsksWithTheFilesNamed();
    void f7MakesAFolderAndGivesTheKeyboardBack();
    void thePaletteMakesAFolderThroughTheSameDialog();
    void thePaletteRenamesThroughTheSameDialog();
    void thePaletteDeletesThroughTheSameDialog();
    void thePaletteCopiesAndMovesTheWayTheKeysDo();
    void theOperationsAreGreyedOutWhereTheyCannotRun();
    void ctrlVPastesIntoTheFolderInFront();
    void ctrlVAsksAboutANameThatIsTaken();
    void ctrlVInAFieldIsTheFieldsOwn();
    void pasteIsGreyedOutWhereThereIsNothingToPasteOrNowhereToPutIt();
    void thePalettesIconsAreDrawnInTheThemesColour();
    void typingStartsFilteringWithoutAShortcut();
    void modifiedKeysDoNotStartFiltering();
    void f3OpensAPreviewAndReusesTheTab();
    void f3OnAFolderOpensItInstead();
    void f3PreviewsTheResultUnderTheCursor();
    void f3OnAFolderInTheResultsOpensIt();
    void previewArrowsStepThroughTheFolder();
    void typingInAPreviewOpensTheFindBarHoldingWhatWasTyped();
    void copyingFromAPreviewTakesTheTextAndNotTheLineNumbers();
    void newTabShortcutOpensATab();
    void theKeyBesideAMenuEntryIsTheKeyThatOpensThatTab();
    void f4MenuWalksIntoSubmenusWithTheKeyboard();

    void f3AndCtrlUpWorkWithTheKeyboardOutsideThePane();

    void gridArrowsMoveInTwoDimensions();
    void gridArrowsMoveOneEntryWhenOnlyOneColumnFits();
    void pagingMovesByWhatIsVisibleRatherThanFifteen();
    void ctrlArrowsStillNavigateHistoryInTheGrid();
    void theGalleryIsTheSamePaneWithBiggerTiles();

private:
    BrowserPaneController* pane() const;
    BrowserController* browser() const;
    /// Puts the tab in grid mode and waits for the tiles to have a size, since a
    /// key sent before the grid is laid out measures nothing.
    bool showTiles();
    /// How many tiles fit across right now, the way the pane works it out.
    int gridColumns() const;
    /// Whether the menu offers the action `id` as something that would work.
    bool isEnabled(const QString& id) const;
    /// How many copies have been queued, finished ones included.
    int copiesSoFar() const;
    /// Adds `files` entries so a page is smaller than the folder.
    bool fillFolder(int files);
    /// Opens a search tab over the temporary tree, runs `query` to the end and
    /// leaves the tab current. Null if anything went wrong.
    QObject* searchFor(const QString& query);
    /// QObject::findChild does not follow the visual tree that Loader and
    /// SplitView build, so walk the item tree instead.
    static QQuickItem* findItem(QQuickItem* root, const QString& objectName);
    QQuickItem* findItem(const QString& objectName) const;
    /// A Menu is a Popup, not an Item, so it never appears in the visual tree
    /// that findItem walks.
    QObject* findObject(const QString& objectName) const;
    void pressKey(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    /// Presses a key and hands back once `landed` holds, answering whether it
    /// did. **The shape every assertion after a keystroke needs**: this file
    /// pressed a key, slept 100 ms and asserted, so on a loaded runner the model
    /// had a duration to react in rather than a condition to reach -- and a
    /// suite that runs on every push is exactly the loaded runner the no-clock
    /// rule is written for. See MOLE-400 and ADR-0086.
    bool pressKeyUntil(
        Qt::Key key, const std::function<bool()>& landed, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    void settle();

    PrivateProfile m_profile;
    std::unique_ptr<TempTree> m_tree;
    std::unique_ptr<AppController> m_app;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow* m_window = nullptr;
    /// Whether asking for a frame produces one, so a machine with no working
    /// surface pays the guard in settle() once rather than on every keystroke.
    bool m_framesArrive = true;
};

/// Whether a preview tab for `uri` is the current one, tab and file together.
///
/// **The two are separate moments.** The tab appears as soon as F3 is handled and
/// the uri reaches its controller a queued delivery later, so a wait on the tab
/// count alone reads an empty uri -- once in a while on an idle machine, and
/// reliably under load, which is the worst kind of test there is. Four cases here
/// made the same claim and three of them were written the shorter way. See
/// MOLE-400 and MOLE-402.
static bool previewIsOpenOn(TabsModel* tabs, int expectedCount, const QString& uri)
{
    QObject* opened = tabs->currentController();
    return tabs->rowCount() == expectedCount && opened && opened->property("currentUri").toString() == uri;
}

void TestKeyboardNavigation::initTestCase()
{
    QVERIFY(m_profile.isValid());
}

void TestKeyboardNavigation::init()
{
    // Each test gets a fresh profile: otherwise the session written by the
    // previous one would restore tabs pointing at a temporary tree that has
    // since been deleted.
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_SESSION_PATH")));

    m_tree = std::make_unique<TempTree>();
    QVERIFY(m_tree->isValid());
    // Directories sort first, so rows 0..2 are the folders in name order.
    QVERIFY(m_tree->makeDirs(QStringLiteral("alpha")));
    QVERIFY(m_tree->makeDirs(QStringLiteral("beta")));
    QVERIFY(m_tree->makeDirs(QStringLiteral("gamma")));
    QVERIFY(m_tree->writeFile(QStringLiteral("alpha/inside.txt")));
    QVERIFY(m_tree->writeFile(QStringLiteral("one.txt")));
    QVERIFY(m_tree->writeFile(QStringLiteral("two.txt")));

    m_app = std::make_unique<AppController>();
    std::vector<std::unique_ptr<IPlugin>> builtIns;
    builtIns.push_back(std::make_unique<BuiltinPlugin>(m_tree->rootUri().toString()));

    QString error;
    QVERIFY2(m_app->initialise(std::move(builtIns), &error), qPrintable(error));

    m_engine = std::make_unique<QQmlApplicationEngine>();
    m_engine->rootContext()->setContextProperty(QStringLiteral("App"), m_app.get());
    m_engine->load(QUrl(QStringLiteral("qrc:/qt/qml/Mole/ui/Main.qml")));

    QVERIFY2(!m_engine->rootObjects().isEmpty(), "the user interface failed to load");
    m_window = qobject_cast<QQuickWindow*>(m_engine->rootObjects().first());
    QVERIFY(m_window);
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window));

    // Wait for the initial listing so the cursor has rows to move over.
    QVERIFY(waitFor([this] { return pane() && pane()->files()->rowCount() == 5; }, 10000));
    settle();
}

void TestKeyboardNavigation::cleanup()
{
    m_engine.reset();
    m_window = nullptr;
    m_app.reset();
    m_tree.reset();
}

BrowserPaneController* TestKeyboardNavigation::pane() const
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->currentController());
    return browser ? browser->activePane() : nullptr;
}

QQuickItem* TestKeyboardNavigation::findItem(QQuickItem* root, const QString& objectName)
{
    if (!root)
        return nullptr;
    if (root->objectName() == objectName)
        return root;
    const QList<QQuickItem*> children = root->childItems();
    for (QQuickItem* child : children) {
        if (QQuickItem* found = findItem(child, objectName))
            return found;
    }
    return nullptr;
}

QQuickItem* TestKeyboardNavigation::findItem(const QString& objectName) const
{
    return findItem(m_window->contentItem(), objectName);
}

void TestKeyboardNavigation::settle()
{
    // **Drained rather than slept**, the way QmlAppHarness::settle() is: what a
    // keystroke leaves behind is posted events and queued signal deliveries, and
    // those are finished when the queue is empty rather than 100 ms later. One
    // frame after them, because a layout pass runs on the way to a frame and
    // anything that reads an item's position needs one. See MOLE-400.
    for (int round = 0; round < 3; ++round) {
        QCoreApplication::sendPostedEvents();
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    if (m_window && m_window->isVisible() && m_framesArrive) {
        bool swapped = false;
        const QMetaObject::Connection watch = QObject::connect(
            m_window, &QQuickWindow::frameSwapped, m_window, [&swapped] { swapped = true; });
        m_window->requestUpdate();
        QElapsedTimer guard;
        guard.start();
        while (!swapped && guard.elapsed() < 500)
            QCoreApplication::processEvents(QEventLoop::AllEvents);
        QObject::disconnect(watch);
        m_framesArrive = swapped;
    }
}

void TestKeyboardNavigation::pressKey(Qt::Key key, Qt::KeyboardModifiers modifiers)
{
    QTest::keyClick(m_window, key, modifiers);
    settle();
}

bool TestKeyboardNavigation::pressKeyUntil(
    Qt::Key key, const std::function<bool()>& landed, Qt::KeyboardModifiers modifiers)
{
    QTest::keyClick(m_window, key, modifiers);
    return waitFor(landed, 10000);
}

/// Names a new folder in whatever dialog is open for one, and accepts it.
static void nameTheFolder(QQuickWindow* window, const QString& name)
{
    for (const QChar c : name)
        QTest::keyClick(window, c.toLatin1());
    QTest::keyClick(window, Qt::Key_Return);
}

/// Whether the keyboard is in a text field that is neither the path bar nor the
/// palette's input -- which, once F7 or the palette has run, is the new-folder
/// dialog's. A Popup is not a child of the window, so it is found this way.
static bool aNameIsBeingAskedFor(QQuickWindow* window)
{
    QQuickItem* focused = window->activeFocusItem();
    if (!focused)
        return false;
    const QString name = focused->objectName();
    return QString::fromLatin1(focused->metaObject()->className()).contains(QLatin1String("TextField"))
        && name != QLatin1String("pathField") && name != QLatin1String("commandPaletteInput");
}

void TestKeyboardNavigation::f7MakesAFolderAndGivesTheKeyboardBack()
{
    // F7 is a window Shortcut now, running the same action as the menu entry, so
    // it is checked here that it still does what it always did. See MOLE-509.
    QVERIFY2(pressKeyUntil(Qt::Key_F7, [this] { return aNameIsBeingAskedFor(m_window); }),
        "F7 asks for a folder name");
    nameTheFolder(m_window, QStringLiteral("bykey"));
    QVERIFY(waitFor([this] { return QFileInfo(m_tree->absolute(QStringLiteral("bykey"))).isDir(); }, 10000));
    // And in the listing, which arrives later on a slow lane and would move the
    // cursor under the key press below if it landed after it.
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 6; }, 10000));
    QVERIFY(waitFor([this] { return !aNameIsBeingAskedFor(m_window); }, 10000));
    settle();
    const int before = pane()->currentIndex();
    pressKey(before == 0 ? Qt::Key_Down : Qt::Key_Up);
    QVERIFY2(pane()->currentIndex() != before, "the list has the keyboard again");
}

void TestKeyboardNavigation::thePaletteMakesAFolderThroughTheSameDialog()
{
    // Somebody who does not know F7 types "folder" into the palette. It reaches
    // the same dialog in the active pane -- not a second copy -- and the folder
    // is made exactly as F7 makes it. The palette took the keyboard on the way,
    // and the pane has to have it back at the end.
    pressKey(Qt::Key_R, Qt::ControlModifier);
    QQuickItem* list = nullptr;
    QVERIFY(waitFor(
        [this, &list] { return (list = findItem(QStringLiteral("commandPaletteList"))) != nullptr; }, 10000));
    for (const QChar c : QStringLiteral("new folder"))
        QTest::keyClick(m_window, c.toLatin1());
    QVERIFY(waitFor([list] { return list->property("count").toInt() >= 1; }, 10000));
    QTest::keyClick(m_window, Qt::Key_Return);

    QVERIFY2(waitFor([this] { return aNameIsBeingAskedFor(m_window); }, 10000),
        "the palette opens the pane's own new-folder dialog");
    nameTheFolder(m_window, QStringLiteral("bypalette"));
    QVERIFY(
        waitFor([this] { return QFileInfo(m_tree->absolute(QStringLiteral("bypalette"))).isDir(); }, 10000));
    // And in the listing, which arrives later on a slow lane and would move the
    // cursor under the key press below if it landed after it.
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 6; }, 10000));
    QVERIFY(waitFor([this] { return !aNameIsBeingAskedFor(m_window); }, 10000));
    settle();

    const int before = pane()->currentIndex();
    pressKey(before == 0 ? Qt::Key_Down : Qt::Key_Up);
    QVERIFY2(pane()->currentIndex() != before, "the list has the keyboard again after the dialog closes");
}

void TestKeyboardNavigation::focusSurvivesWindowReactivation()
{
    QVERIFY(m_window->activeFocusItem() != nullptr);

    // Alt-tabbing away and back must not leave the keyboard dead.
    m_window->setVisible(false);
    // Gone before it comes back, waited for by the window rather than by 50 ms:
    // hiding is what the reactivation is being asked about, so a run where it
    // had not happened yet would be testing nothing at all.
    QVERIFY(waitFor([this] { return !m_window->isExposed(); }, 5000));
    m_window->setVisible(true);
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    settle();

    const int before = pane()->currentIndex();
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == before + 1; }));
    QCOMPARE(pane()->currentIndex(), before + 1);
}

void TestKeyboardNavigation::downArrowMovesTheCursor()
{
    QCOMPARE(pane()->currentIndex(), 0);

    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == 1; }));
    QCOMPARE(pane()->currentIndex(), 1);

    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == 2; }));
    QCOMPARE(pane()->currentIndex(), 2);
}

void TestKeyboardNavigation::upArrowMovesBack()
{
    pressKey(Qt::Key_Down);
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == 2; }));
    QCOMPARE(pane()->currentIndex(), 2);

    QVERIFY(pressKeyUntil(Qt::Key_Up, [&] { return pane()->currentIndex() == 1; }));
    QCOMPARE(pane()->currentIndex(), 1);
}

void TestKeyboardNavigation::cursorStopsAtBothEnds()
{
    // Nothing to wait for: what is being asserted is that Up at the top does
    // *not* move, and a condition that already holds is no wait at all. The
    // drained settle is what makes this meaningful -- it says the queue is
    // empty, so nothing is still on its way.
    pressKey(Qt::Key_Up);
    QCOMPARE(pane()->currentIndex(), 0);

    for (int i = 0; i < 10; ++i)
        QTest::keyClick(m_window, Qt::Key_Down);
    settle();

    // Five entries, so the last row is 4 and it must not run off the end.
    QCOMPARE(pane()->currentIndex(), 4);
}

void TestKeyboardNavigation::homeAndEndJump()
{
    QVERIFY(pressKeyUntil(Qt::Key_End, [&] { return pane()->currentIndex() == 4; }));
    QCOMPARE(pane()->currentIndex(), 4);

    QVERIFY(pressKeyUntil(Qt::Key_Home, [&] { return pane()->currentIndex() == 0; }));
    QCOMPARE(pane()->currentIndex(), 0);
}

void TestKeyboardNavigation::enterOpensTheFolderUnderTheCursor()
{
    // Row 0 is "alpha", the first directory.
    QCOMPARE(pane()->files()->nameAt(0), QStringLiteral("alpha"));

    pressKey(Qt::Key_Return);
    QVERIFY(waitFor(
        [this] {
            return pane()->currentUri() == m_tree->rootUri().child(QStringLiteral("alpha")).toString();
        },
        10000));

    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 1; }));
    QCOMPARE(pane()->files()->nameAt(0), QStringLiteral("inside.txt"));
}

void TestKeyboardNavigation::backspaceGoesUp()
{
    pressKey(Qt::Key_Return); // into alpha/
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 1; }, 10000));

    pressKey(Qt::Key_Backspace);
    QVERIFY(waitFor([this] { return pane()->currentUri() == m_tree->rootUri().toString(); }, 10000));
}

void TestKeyboardNavigation::insertTicksAndAdvances()
{
    QVERIFY(pressKeyUntil(Qt::Key_Insert, [&] { return pane()->files()->selectionCount() == 1; }));
    QCOMPARE(pane()->files()->selectionCount(), 1);
    QCOMPARE(pane()->currentIndex(), 1);

    QVERIFY(pressKeyUntil(Qt::Key_Insert, [&] { return pane()->files()->selectionCount() == 2; }));
    QCOMPARE(pane()->files()->selectionCount(), 2);
    QCOMPARE(pane()->currentIndex(), 2);
}

/// `Space` used to tick and stay, so ticking a run of rows took two keys each.
/// The first rows of the tree are folders, and a folder is ticked like a file. See
/// MOLE-554.
void TestKeyboardNavigation::spaceTicksAndAdvancesAsInsertDoes()
{
    FileListModel* files = pane()->files();
    QVERIFY(files->isDirAt(0));
    for (int pressed = 1; pressed <= 3; ++pressed) {
        QVERIFY(pressKeyUntil(Qt::Key_Space, [&] { return files->selectionCount() == pressed; }));
        QCOMPARE(files->selectionCount(), pressed);
        QCOMPARE(pane()->currentIndex(), pressed);
    }

    // On a ticked row it unticks, and still moves on.
    pane()->cursorToStart();
    QVERIFY(pressKeyUntil(Qt::Key_Space, [&] { return files->selectionCount() == 2; }));
    QCOMPARE(pane()->currentIndex(), 1);

    // At the end there is nowhere to go: the row is ticked and the cursor stays.
    pane()->cursorToEnd();
    const int last = files->rowCount() - 1;
    QCOMPARE(pane()->currentIndex(), last);
    QVERIFY(last > 3);
    QVERIFY(pressKeyUntil(Qt::Key_Space, [&] { return files->selectionCount() == 3; }));
    QCOMPARE(pane()->currentIndex(), last);
}

void TestKeyboardNavigation::pathBarOwnsTheKeyboardWhileEditing()
{
    // Typing a destination means the path bar has the keyboard and nothing
    // else may act on it. Enter there navigates to what was typed -- it must
    // not also open whatever row the cursor happens to sit on, which is what
    // made the Ctrl+G flow open files nobody asked for.
    QQuickItem* pathField = findItem(QStringLiteral("pathField"));
    QVERIFY(pathField);
    pathField->forceActiveFocus();
    settle();
    QVERIFY(pathField->hasActiveFocus());

    const QString before = pane()->currentUri();
    const int cursorBefore = pane()->currentIndex();

    // Asserted after a drain rather than waited for: the claim is that the list
    // did not move while the path bar had the keyboard.
    pressKey(Qt::Key_Down);
    QCOMPARE(pane()->currentIndex(), cursorBefore);

    pressKey(Qt::Key_Return);
    settle();
    QCOMPARE(pane()->currentUri(), before);

    // Escape hands the keyboard back and the list responds again.
    QVERIFY(pressKeyUntil(Qt::Key_Escape, [&] { return !pathField->hasActiveFocus(); }));
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == cursorBefore + 1; }));
    QCOMPARE(pane()->currentIndex(), cursorBefore + 1);
}

void TestKeyboardNavigation::typingInThePathBarStillWorks()
{
    // The other half of the same rule: keys that a focused text field really
    // does want must not be stolen from it.
    QQuickItem* pathField = findItem(QStringLiteral("pathField"));
    QVERIFY(pathField);
    pathField->forceActiveFocus();
    settle();

    const QString before = pathField->property("text").toString();
    QTest::keyClick(m_window, Qt::Key_X);
    QTest::keyClick(m_window, Qt::Key_Y);
    settle();

    QCOMPARE(pathField->property("text").toString(), before + QStringLiteral("xy"));
}

void TestKeyboardNavigation::enterWorksEvenWhenARowHoldsFocus()
{
    // ListView gives the keyboard to its current delegate, and ItemDelegate is
    // a button underneath -- a focused button swallows Return. That is exactly
    // what stopped Enter opening folders while every other key kept working.
    QQuickItem* focused = m_window->activeFocusItem();
    QVERIFY(focused);
    QVERIFY2(QString::fromLatin1(focused->metaObject()->className()).contains(QStringLiteral("ItemDelegate")),
        "the view is expected to focus its current row; the fix makes that harmless");

    pressKey(Qt::Key_Return);
    QVERIFY2(waitFor(
                 [this] {
                     return pane()->currentUri()
                         == m_tree->rootUri().child(QStringLiteral("alpha")).toString();
                 },
                 5000),
        "Enter opens the folder under the cursor");
}

void TestKeyboardNavigation::listHasFocusOnStartup()
{
    // The path field is the first focusable control in the pane, so without a
    // deliberate default the window manager hands it the keyboard and Enter
    // ends up re-submitting the path instead of opening the folder.
    QQuickItem* focused = m_window->activeFocusItem();
    QVERIFY(focused);

    QStringList chain;
    for (QQuickItem* item = focused; item; item = item->parentItem()) {
        QString name = QString::fromLatin1(item->metaObject()->className());
        name.remove(QRegularExpression(QStringLiteral("_QMLTYPE_.*")));
        if (!item->objectName().isEmpty())
            name += QStringLiteral("[%1]").arg(item->objectName());
        chain.prepend(name);
    }
    qInfo().noquote() << "focus chain:" << chain.join(QStringLiteral(" > "));

    QQuickItem* pathField = findItem(QStringLiteral("pathField"));
    QVERIFY(pathField);
    QVERIFY2(!pathField->hasActiveFocus(), "the file list, not the path bar, owns the keyboard");
}

void TestKeyboardNavigation::enterStillOpensFoldersAfterReactivation()
{
    // Alt-tabbing away and back is when focus quietly moves somewhere else.
    m_window->setVisible(false);
    // Gone before it comes back, waited for by the window rather than by 50 ms:
    // hiding is what the reactivation is being asked about, so a run where it
    // had not happened yet would be testing nothing at all.
    QVERIFY(waitFor([this] { return !m_window->isExposed(); }, 5000));
    m_window->setVisible(true);
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
    settle();

    QCOMPARE(pane()->files()->nameAt(0), QStringLiteral("alpha"));
    pressKey(Qt::Key_Return);

    QVERIFY2(waitFor(
                 [this] {
                     return pane()->currentUri()
                         == m_tree->rootUri().child(QStringLiteral("alpha")).toString();
                 },
                 5000),
        "Enter must still open the folder under the cursor");
}

void TestKeyboardNavigation::switchingTabsPutsTheKeyboardBackOnTheList()
{
    QQuickItem* pathField = findItem(QStringLiteral("pathField"));
    QVERIFY(pathField);
    pathField->forceActiveFocus();
    settle();
    QVERIFY(pathField->hasActiveFocus());

    // Leaving the tab and coming back has to reset the keyboard to the list,
    // or Enter stays swallowed by the path bar for the rest of the session.
    const int second = m_app->tabs()->openTab(QStringLiteral("mole.commander"));
    QVERIFY(second >= 0);
    settle();
    m_app->tabs()->setCurrentIndex(0);
    settle();
    settle();

    QVERIFY2(!pathField->hasActiveFocus(), "focus must return to the list");

    pressKey(Qt::Key_Return);
    QVERIFY2(waitFor(
                 [this] {
                     return pane()->currentUri()
                         == m_tree->rootUri().child(QStringLiteral("alpha")).toString();
                 },
                 5000),
        "Enter must open the folder once focus is back on the list");
}

void TestKeyboardNavigation::enterWorksWhenFocusIsOutsideThePane()
{
    // Focus parked on the sidebar, which is nowhere near the file list.
    //
    // Arrows are deliberately left alone here: a focused list drives itself,
    // and taking that away would be wrong. Enter is the one that matters --
    // the sidebar wants nothing to do with it, so the window catches it.
    QQuickItem* drives = findItem(QStringLiteral("driveList"));
    QVERIFY(drives);
    drives->forceActiveFocus();
    settle();

    QCOMPARE(pane()->files()->nameAt(0), QStringLiteral("alpha"));
    pressKey(Qt::Key_Return);
    QVERIFY2(waitFor(
                 [this] {
                     return pane()->currentUri()
                         == m_tree->rootUri().child(QStringLiteral("alpha")).toString();
                 },
                 5000),
        "Enter must open the folder even when focus sits elsewhere");

    pressKey(Qt::Key_Backspace);
    QVERIFY(waitFor([this] { return pane()->currentUri() == m_tree->rootUri().toString(); }, 5000));
}

void TestKeyboardNavigation::typingIsNeverStolenByTheFallback()
{
    // The other half of the rule: a text input keeps every key it wants,
    // including Enter and the arrows.
    QQuickItem* pathField = findItem(QStringLiteral("pathField"));
    QVERIFY(pathField);
    pathField->forceActiveFocus();
    settle();

    const QString before = pathField->property("text").toString();
    QTest::keyClick(m_window, Qt::Key_Z);
    settle();
    QCOMPARE(pathField->property("text").toString(), before + QStringLiteral("z"));
}

void TestKeyboardNavigation::searchTabStartsWhereTheUserIs()
{
    // Walk somewhere first, then ask for a search.
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->currentController());
    QVERIFY(browser);
    const QString target = m_tree->rootUri().child(QStringLiteral("alpha")).toString();
    browser->navigateActive(target);
    QVERIFY(waitFor([browser] { return !browser->activePane()->isLoading(); }));

    const int row = m_app->openFeatureTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);

    QObject* search = m_app->tabs()->controllerAt(row);
    QVERIFY(search);
    QCOMPARE(search->property("rootUri").toString(), target);
}

void TestKeyboardNavigation::ctrlGFocusesThePathBar()
{
    QQuickItem* pathField = findItem(QStringLiteral("pathField"));
    QVERIFY(pathField);
    QVERIFY(!pathField->hasActiveFocus());

    pressKey(Qt::Key_G, Qt::ControlModifier);
    QVERIFY2(pathField->hasActiveFocus(), "Ctrl+G must put the cursor in the path bar");
    // Selected, so typing replaces rather than appends to the current path.
    QVERIFY(!pathField->property("selectedText").toString().isEmpty());
}

void TestKeyboardNavigation::cursorStaysInStepAfterAClick()
{
    // Clicking used to assign the view's currentIndex directly, which breaks
    // the QML binding to the controller for good. Everything after that came
    // out of step.
    QQuickItem* fileList = findItem(QStringLiteral("fileList"));
    QVERIFY(fileList);

    pane()->setCurrentIndex(2);
    settle();
    QCOMPARE(fileList->property("currentIndex").toInt(), 2);

    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == 3; }));
    QCOMPARE(pane()->currentIndex(), 3);
    QCOMPARE(fileList->property("currentIndex").toInt(), 3);
}

void TestKeyboardNavigation::enterOpensTheRightRowAfterNavigating()
{
    // The reported symptom: after moving around, Enter opened whatever had
    // been selected earlier rather than the row under the cursor.
    pane()->setCurrentIndex(2); // "gamma"
    settle();
    QCOMPARE(pane()->files()->nameAt(2), QStringLiteral("gamma"));

    // Go somewhere and come back, which resets the model underneath the view.
    pressKey(Qt::Key_Return);
    QVERIFY(waitFor(
        [this] {
            return pane()->currentUri() == m_tree->rootUri().child(QStringLiteral("gamma")).toString();
        },
        5000));

    pressKey(Qt::Key_Backspace);
    QVERIFY(waitFor(
        [this] {
            return pane()->currentUri() == m_tree->rootUri().toString() && pane()->files()->rowCount() == 5;
        },
        5000));

    // Stepping up lands back on the folder just left, so walking a tree feels
    // like walking rather than restarting at the top of each level.
    QVERIFY(waitFor([this] { return pane()->currentIndex() == 2; }, 5000));
    QCOMPARE(pane()->files()->nameAt(pane()->currentIndex()), QStringLiteral("gamma"));

    // Aim one row further down and open that instead. This is the actual
    // subject: Enter must open what the cursor is on, not what it used to be on.
    QVERIFY(pressKeyUntil(Qt::Key_Up, [&] { return pane()->currentIndex() == 1; }));
    QCOMPARE(pane()->currentIndex(), 1);
    QCOMPARE(pane()->files()->nameAt(1), QStringLiteral("beta"));

    pressKey(Qt::Key_Return);
    QVERIFY2(waitFor(
                 [this] {
                     return pane()->currentUri()
                         == m_tree->rootUri().child(QStringLiteral("beta")).toString();
                 },
                 5000),
        "Enter must open the row under the cursor, not an earlier one");
}

void TestKeyboardNavigation::ctrlArrowsNavigateHistory()
{
    const QString root = m_tree->rootUri().toString();
    const QString alpha = m_tree->rootUri().child(QStringLiteral("alpha")).toString();

    pressKey(Qt::Key_Return); // into alpha/
    QVERIFY(waitFor([this, alpha] { return pane()->currentUri() == alpha; }, 5000));

    // Ctrl + arrows do what the three toolbar buttons do.
    pressKey(Qt::Key_Left, Qt::ControlModifier);
    QVERIFY(waitFor([this, root] { return pane()->currentUri() == root; }, 5000));

    pressKey(Qt::Key_Right, Qt::ControlModifier);
    QVERIFY(waitFor([this, alpha] { return pane()->currentUri() == alpha; }, 5000));

    pressKey(Qt::Key_Up, Qt::ControlModifier);
    QVERIFY(waitFor([this, root] { return pane()->currentUri() == root; }, 5000));

    // A bare Up still moves the cursor rather than navigating.
    //
    // The listing first: `currentUri` is the folder the pane is *pointed at*,
    // and the rows arrive after it. A cursor set into a listing that is still
    // filling is a cursor the listing then resets, so this pressed Up from row 0
    // and got row 0 -- on a loaded machine, where the rows had not landed yet,
    // and never here. See MOLE-425.
    QVERIFY(waitFor([this] { return !pane()->isLoading() && pane()->files()->rowCount() == 5; }, 5000));
    pane()->setCurrentIndex(2);
    QVERIFY(waitFor([this] { return pane()->currentIndex() == 2; }, 5000));
    QVERIFY(pressKeyUntil(Qt::Key_Up, [&] { return pane()->currentIndex() == 1; }));
    QCOMPARE(pane()->currentIndex(), 1);
    QCOMPARE(pane()->currentUri(), root);
}

void TestKeyboardNavigation::typingStartsFilteringWithoutAShortcut()
{
    // No shortcut to remember: the first printable keystroke opens the filter
    // and goes into it, so nothing the user typed is lost.
    QCOMPARE(pane()->files()->rowCount(), 5);

    pressKey(Qt::Key_B); // "beta"
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 1; }, 3000));
    QCOMPARE(pane()->files()->nameAt(0), QStringLiteral("beta"));

    QQuickItem* filter = findItem(QStringLiteral("filterField"));
    QVERIFY(filter);
    QVERIFY2(filter->hasActiveFocus(), "the keyboard must move into the filter");
    QCOMPARE(filter->property("text").toString(), QStringLiteral("b"));

    // Escape puts everything back.
    pressKey(Qt::Key_Escape);
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 5; }, 3000));
}

void TestKeyboardNavigation::modifiedKeysDoNotStartFiltering()
{
    // Ctrl+D must add a bookmark, not type a "d" into a filter.
    pressKey(Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(pane()->files()->rowCount(), 5);

    QQuickItem* filter = findItem(QStringLiteral("filterField"));
    QVERIFY(filter);
    QVERIFY(!filter->hasActiveFocus());
}

void TestKeyboardNavigation::f3OpensAPreviewAndReusesTheTab()
{
    // Cursor onto a file rather than a folder.
    const int row = pane()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("one.txt")).toString());
    QVERIFY(row >= 0);
    pane()->setCurrentIndex(row);
    settle();

    const int before = m_app->tabs()->rowCount();
    const QString one = m_tree->rootUri().child(QStringLiteral("one.txt")).toString();

    // **The tab and the file it is showing are two moments**, which the fixed
    // settle hid: the tab appears as soon as F3 is handled and the uri reaches
    // its controller a queued delivery later. Waiting on the tab count alone
    // read an empty uri. So the condition is what the test is actually about.
    QVERIFY(pressKeyUntil(Qt::Key_F3, [&] { return previewIsOpenOn(m_app->tabs(), before + 1, one); }));
    QCOMPARE(m_app->tabs()->rowCount(), before + 1);
    QCOMPARE(m_app->tabs()->currentController()->property("currentUri").toString(), one);

    // A second F3 reuses the tab instead of piling one up per file.
    m_app->tabs()->setCurrentIndex(0);
    settle();
    pane()->setCurrentIndex(
        pane()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("two.txt")).toString()));
    settle();
    const QString two = m_tree->rootUri().child(QStringLiteral("two.txt")).toString();
    QVERIFY(pressKeyUntil(Qt::Key_F3, [&] {
        QObject* opened = m_app->tabs()->currentController();
        return opened && opened->property("currentUri").toString() == two;
    }));

    QCOMPARE(m_app->tabs()->rowCount(), before + 1);
    QCOMPARE(m_app->tabs()->currentController()->property("currentUri").toString(), two);
}

void TestKeyboardNavigation::typingInAPreviewOpensTheFindBarHoldingWhatWasTyped()
{
    // The gesture, end to end: Ctrl+F is a search of the folder in a new tab, so
    // the way into finding a word in what is on screen is the one this
    // application already uses in whichever pane has focus -- start typing. See
    // MOLE-308.
    const int row = pane()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("one.txt")).toString());
    QVERIFY(row >= 0);
    pane()->setCurrentIndex(row);
    settle();
    pressKey(Qt::Key_F3);
    // Built once the file has been read, which is on another thread.
    QVERIFY2(waitFor([this] { return findItem(QStringLiteral("findBar")) != nullptr; }, 10000),
        "a text preview has a find bar");
    QQuickItem* bar = findItem(QStringLiteral("findBar"));
    QVERIFY2(!bar->isVisible(), "the bar is not there until somebody looks for something");

    QQuickItem* body = findItem(QStringLiteral("previewText"));
    QVERIFY(body);
    body->forceActiveFocus();
    settle();

    pressKey(Qt::Key_E);

    QQuickItem* field = findItem(QStringLiteral("findField"));
    QVERIFY(field);
    QVERIFY2(bar->isVisible(), "typing did not open the bar");
    QVERIFY2(field->hasActiveFocus(), "the keyboard did not move into the bar");
    // The first keystroke is not lost: it is what the reader was looking for.
    QCOMPARE(field->property("text").toString(), QStringLiteral("e"));

    // Escape closes it and leaves no highlighting behind.
    pressKey(Qt::Key_Escape);
    settle();
    QVERIFY2(!bar->isVisible(), "Escape left the bar open");
    QVERIFY(field->property("text").toString().isEmpty());
}

void TestKeyboardNavigation::copyingFromAPreviewTakesTheTextAndNotTheLineNumbers()
{
    // A reader copying a block out of a log must not get the numbers with it,
    // which is why the gutter is beside the text rather than in it. See MOLE-309.
    const int row = pane()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("one.txt")).toString());
    QVERIFY(row >= 0);
    pane()->setCurrentIndex(row);
    settle();
    pressKey(Qt::Key_F3);
    QVERIFY2(waitFor([this] { return findItem(QStringLiteral("lineNumbers")) != nullptr; }, 10000),
        "an unpaged text file has a gutter");
    QQuickItem* gutter = findItem(QStringLiteral("lineNumbers"));
    QVERIFY2(gutter->isVisible(), "the gutter is there for a file held whole");

    QQuickItem* body = findItem(QStringLiteral("previewText"));
    QVERIFY(body);
    body->forceActiveFocus();
    settle();
    pressKey(Qt::Key_A, Qt::ControlModifier);
    settle();

    const QString selected = body->property("selectedText").toString();
    QVERIFY2(!selected.isEmpty(), "selecting everything selected nothing");
    // Exactly the text, and no number in front of any line: the gutter is a
    // separate item, so there is nothing for a selection to reach.
    QCOMPARE(selected, body->property("text").toString());
    QVERIFY2(!selected.startsWith(QStringLiteral("1")), qPrintable(selected.left(20)));
}

void TestKeyboardNavigation::f3OnAFolderOpensItInstead()
{
    // Held onto, because pane() asks the *current* tab for its pane and the
    // second half of this test opens a preview -- at which point the current tab
    // is not a browser and pane() is null.
    BrowserPaneController* browser = pane();
    QVERIFY(browser);

    // Folders sort first, so row 0 is one. Nothing to preview there, and a key
    // that does nothing cannot be told apart from a key that is broken.
    QCOMPARE(browser->currentIndex(), 0);
    QVERIFY(browser->files()->isDirAt(0));

    const int tabsBefore = m_app->tabs()->rowCount();
    pressKey(Qt::Key_F3);

    QVERIFY2(waitFor([browser] { return browser->currentUri().endsWith(QStringLiteral("/alpha")); }, 5000),
        "F3 on a folder opens it, the same as Return");
    QCOMPARE(m_app->tabs()->rowCount(), tabsBefore);

    // And on a file it is still a preview: a tab opens and the listing stays put.
    QVERIFY(waitFor([browser] { return browser->files()->rowCount() == 1; }, 5000));
    const QString here = browser->currentUri();
    QVERIFY(pressKeyUntil(Qt::Key_F3, [&] { return m_app->tabs()->rowCount() == tabsBefore + 1; }));
    QCOMPARE(m_app->tabs()->rowCount(), tabsBefore + 1);
    QCOMPARE(browser->currentUri(), here);
}

QObject* TestKeyboardNavigation::searchFor(const QString& query)
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return nullptr;
    QObject* search = m_app->tabs()->controllerAt(row);
    if (!search)
        return nullptr;
    search->setProperty("rootUri", m_tree->rootUri().toString());
    search->setProperty("queryText", query);
    if (!QMetaObject::invokeMethod(search, "start"))
        return nullptr;
    if (!waitFor([search] { return !search->property("running").toBool(); }, 10000))
        return nullptr;
    settle();
    return search;
}

// F3 is a window shortcut, so it never reaches the item holding the keyboard --
// which is why the results list had a handler for it that could not run. The
// window resolved the key through activePane, and only a browser tab has one.
// See MOLE-204.
void TestKeyboardNavigation::f3PreviewsTheResultUnderTheCursor()
{
    QObject* search = searchFor(QStringLiteral("one"));
    QVERIFY(search);
    auto* found = search->property("results").value<FileListModel*>();
    QVERIFY(found);
    QVERIFY(waitFor([found] { return found->rowCount() == 1; }, 5000));

    QQuickItem* list = findItem(QStringLiteral("searchResults"));
    QVERIFY2(list, "the results list has to be on screen for its cursor to mean anything");
    QVERIFY(waitFor([list] { return list->property("currentIndex").toInt() == 0; }, 5000));

    const int before = m_app->tabs()->rowCount();
    pressKey(Qt::Key_F3);

    const QString one = m_tree->rootUri().child(QStringLiteral("one.txt")).toString();
    QVERIFY2(waitFor([this, before, one] { return previewIsOpenOn(m_app->tabs(), before + 1, one); }, 5000),
        "F3 in a search result has to preview the row under the cursor");
    QCOMPARE(m_app->tabs()->currentController()->property("currentUri").toString(), one);
}

void TestKeyboardNavigation::f3OnAFolderInTheResultsOpensIt()
{
    QObject* search = searchFor(QStringLiteral("alpha"));
    QVERIFY(search);
    auto* found = search->property("results").value<FileListModel*>();
    QVERIFY(found);
    QVERIFY(waitFor([found] { return found->rowCount() == 1; }, 5000));
    QVERIFY2(found->isDirAt(0), "this test is about a folder in the results");

    QQuickItem* list = findItem(QStringLiteral("searchResults"));
    QVERIFY(list);
    QVERIFY(waitFor([list] { return list->property("currentIndex").toInt() == 0; }, 5000));

    // A folder has nothing to preview, so F3 opens it -- the same as Return, and
    // the same as F3 on a folder in a listing.
    pressKey(Qt::Key_F3);
    QVERIFY2(
        waitFor([this] { return pane() && pane()->currentUri().endsWith(QStringLiteral("/alpha")); }, 5000),
        "F3 on a folder in the results has to open it");
}

void TestKeyboardNavigation::previewArrowsStepThroughTheFolder()
{
    m_app->previewFile(m_tree->rootUri().child(QStringLiteral("one.txt")).toString());
    settle();

    QObject* preview = m_app->tabs()->currentController();
    QVERIFY(preview);

    // The neighbours load in the background; the arrows need them.
    QVERIFY(waitFor([preview] { return preview->property("siblingCount").toInt() >= 2; }, 5000));

    // Files only, in name order: one.txt then two.txt. Folders are skipped
    // because stepping into one from a preview means nothing.
    QCOMPARE(preview->property("fileName").toString(), QStringLiteral("one.txt"));
    QVERIFY(preview->property("canGoNext").toBool());
    QVERIFY(!preview->property("canGoPrevious").toBool());

    QMetaObject::invokeMethod(preview, "next");
    settle();
    QCOMPARE(preview->property("fileName").toString(), QStringLiteral("two.txt"));
    QVERIFY(preview->property("canGoPrevious").toBool());

    QMetaObject::invokeMethod(preview, "previous");
    settle();
    QCOMPARE(preview->property("fileName").toString(), QStringLiteral("one.txt"));

    // Stepping past the end is a no-op, not a crash.
    QMetaObject::invokeMethod(preview, "previous");
    settle();
    QCOMPARE(preview->property("fileName").toString(), QStringLiteral("one.txt"));
}

void TestKeyboardNavigation::newTabShortcutOpensATab()
{
    const int before = m_app->tabs()->rowCount();
    QVERIFY(pressKeyUntil(
        Qt::Key_T, [&] { return m_app->tabs()->rowCount() == before + 1; }, Qt::ControlModifier));
    QCOMPARE(m_app->tabs()->rowCount(), before + 1);
}

void TestKeyboardNavigation::theKeyBesideAMenuEntryIsTheKeyThatOpensThatTab()
{
    // **The label and the accelerator, held against each other by pressing it.**
    // The shell used to keep its own hash of feature id to key text for these
    // three labels, so the menu could advertise a key that opened something else
    // -- which is what MOLE-396 was reported for, and it left no test behind.
    // The window declares each key now, and this is the assertion that the
    // declaration is the one that fires: whatever the menu prints beside "New …
    // tab", pressing it opens a tab of that kind. See MOLE-416.
    const QVariantList sections = m_app->buildMenu();
    QVERIFY2(!sections.isEmpty(), "the menu is empty, so this case is holding nothing");

    int checked = 0;
    for (const QVariant& section : sections) {
        const QVariantList entries = section.toMap().value(QStringLiteral("actions")).toList();
        for (const QVariant& row : entries) {
            const QVariantMap entry = row.toMap();
            const QString feature = entry.value(QStringLiteral("opensFeature")).toString();
            const QString label = entry.value(QStringLiteral("shortcut")).toString();
            // The entries that open a kind of tab from nothing, which is what
            // these three keys do. "Preview this file" also names a feature and
            // is not one of them: it opens what the cursor is on, so pressing F3
            // with every tab closed correctly opens nothing. See ADR-0032.
            if (!entry.value(QStringLiteral("id")).toString().startsWith(QStringLiteral("mole.file.newTab."))
                || feature.isEmpty() || label.isEmpty()) {
                continue;
            }

            // The label as a key, read by the same class that binds it. A label
            // that is not a key sequence at all fails here rather than being
            // skipped: the menu would be printing something nobody can press.
            const QKeySequence sequence(label, QKeySequence::NativeText);
            QVERIFY2(sequence.count() == 1,
                qPrintable(QStringLiteral("%1 is printed beside \"%2\" and is not one key")
                               .arg(label, entry.value(QStringLiteral("title")).toString())));

            while (m_app->tabs()->rowCount() > 0)
                m_app->tabs()->closeTab(0);
            settle();

            const QKeyCombination combination = sequence[0];
            QTest::keyClick(m_window, combination.key(), combination.keyboardModifiers());
            QVERIFY2(waitFor([this, feature] { return m_app->tabs()->rowOfFeature(feature) >= 0; }, 10000),
                qPrintable(QStringLiteral("the menu says %1 opens \"%2\", and it did not")
                               .arg(label, entry.value(QStringLiteral("title")).toString())));
            ++checked;
        }
    }

    // The three that open a kind of tab. A menu that stopped carrying keys
    // beside them would otherwise pass this without pressing anything.
    QVERIFY2(checked >= 3,
        qPrintable(
            QStringLiteral("only %1 menu entries advertise a key for the tab they open").arg(checked)));
}

QObject* TestKeyboardNavigation::findObject(const QString& objectName) const
{
    if (QObject* root = m_engine->rootObjects().value(0))
        return root->findChild<QObject*>(objectName);
    return nullptr;
}

void TestKeyboardNavigation::f4MenuWalksIntoSubmenusWithTheKeyboard()
{
    // `opened` rather than `visible`, and waited for: the enter transition runs
    // after the popup is shown, and a menu mid-animation has not got the
    // keyboard yet.
    const auto isOpen = [](QObject* target) {
        return waitFor([target] { return target->property("opened").toBool(); }, 3000);
    };
    const auto isClosed = [](QObject* target) {
        return waitFor([target] { return !target->property("opened").toBool(); }, 3000);
    };

    pressKey(Qt::Key_F4);
    QObject* menu = findObject(QStringLiteral("appMenu"));
    QVERIFY(menu);
    QVERIFY2(isOpen(menu), "F4 opens the menu");

    // Down highlights the first heading. Without this the menu is open and inert
    // until something is clicked, which is the whole complaint.
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return menu->property("currentIndex").toInt() == 0; }));
    QCOMPARE(menu->property("currentIndex").toInt(), 0);

    QObject* fileMenu = findObject(QStringLiteral("menuFile"));
    QVERIFY(fileMenu);
    QVERIFY(!fileMenu->property("opened").toBool());

    pressKey(Qt::Key_Right);
    QVERIFY2(isOpen(fileMenu), "Right has to open the highlighted submenu");

    // Opening it highlights its first entry, so the keyboard is inside it and
    // the next Down moves within the submenu rather than along the headings.
    QCOMPARE(fileMenu->property("currentIndex").toInt(), 0);
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return fileMenu->property("currentIndex").toInt() == 1; }));
    QCOMPARE(fileMenu->property("currentIndex").toInt(), 1);

    // Left comes back out to the headings without closing everything, which is
    // what makes walking the menu possible rather than a one-way trip.
    pressKey(Qt::Key_Left);
    QVERIFY2(isClosed(fileMenu), "Left leaves the submenu");
    QVERIFY2(menu->property("opened").toBool(), "and the menu it belongs to stays open");
    QVERIFY2(waitFor([menu] { return menu->property("activeFocus").toBool(); }, 3000),
        "and gets the keyboard back, or the arrows do nothing from here on");

    // A second heading, opened with Enter this time: both keys mean "go in".
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return menu->property("currentIndex").toInt() == 1; }));
    QCOMPARE(menu->property("currentIndex").toInt(), 1);
    pressKey(Qt::Key_Return);
    QObject* viewMenu = findObject(QStringLiteral("menuView"));
    QVERIFY(viewMenu);
    QVERIFY2(isOpen(viewMenu), "Enter opens a submenu as well");

    pressKey(Qt::Key_Escape);
    pressKey(Qt::Key_Escape);
    QVERIFY2(isClosed(menu), "Escape gets out of the menu entirely");
}

// The dialog that destroys things has to say what it is about to destroy. Delete
// is the one operation with no second chance, and it used to ask "delete 2 items?"
// -- which is exactly as much as somebody already knew before pressing the key.
void TestKeyboardNavigation::deleteAsksWithTheFilesNamed()
{
    // Two files ticked, and neither of them the one under the cursor when the
    // question is finally asked -- so a dialog reading the cursor rather than the
    // selection would list the wrong thing and be caught here.
    pane()->cursorToEnd();
    pressKey(Qt::Key_Insert);
    pressKey(Qt::Key_Up);
    QVERIFY(pressKeyUntil(Qt::Key_Insert, [&] { return pane()->files()->selectionCount() == 2; }));
    QCOMPARE(pane()->files()->selectionCount(), 2);

    pressKey(Qt::Key_Delete);
    // Through the visual tree: a Popup is not a child of the window in the object
    // sense, but its contents are in the overlay once it is up.
    QQuickItem* listed = nullptr;
    QVERIFY2(waitFor(
                 [this, &listed] {
                     listed = findItem(QStringLiteral("deleteTargetList"));
                     return listed != nullptr;
                 },
                 3000),
        "the dialog lists what it would delete");
    settle();

    QCOMPARE(listed->property("count").toInt(), 2);

    QStringList named;
    for (const QVariant& row : listed->property("model").toList())
        named.append(row.toMap().value(QStringLiteral("name")).toString());
    named.sort();
    QCOMPARE(named, QStringList({ QStringLiteral("one.txt"), QStringLiteral("two.txt") }));

    // Taken when the question was asked. Whatever happens in the listing behind
    // the dialog, the rows agreed to are the rows that were shown.
    pane()->files()->clearSelection();
    settle();
    QCOMPARE(listed->property("count").toInt(), 2);
}

/// The reported fault. F3 and Ctrl+Up were handlers on the focused item, so
/// they stopped working the moment the keyboard went anywhere else -- clicking
/// a drive in the sidebar was enough -- and came back only when the listing was
/// clicked. They read as though something else were catching them; nothing was
/// catching them at all.
///
/// What they act on never depended on the focus: the active tab's active pane
/// knows its own cursor, which is how the Preview menu entry has always worked
/// from anywhere. See docs/adr/0019-the-keys-that-belong-to-the-window.md.
void TestKeyboardNavigation::f3AndCtrlUpWorkWithTheKeyboardOutsideThePane()
{
    // Somewhere that is not the listing, and that is not meant to keep the
    // keyboard either. The sidebar is where this was reported from.
    // Somewhere with a level above it, or "up" has nowhere to go and the test
    // would pass or fail for a reason that is not the one it is about.
    const QString root = pane()->currentUri();
    pane()->navigateTo(m_tree->rootUri().child(QStringLiteral("folder")).toString());
    QVERIFY(waitFor([this, &root] { return pane()->currentUri() != root && !pane()->isLoading(); }));
    const QString start = pane()->currentUri();

    QQuickItem* sidebarRow = findItem(QStringLiteral("placeRow"));
    QVERIFY2(sidebarRow, "the sidebar has to be there for this to be about the sidebar");
    sidebarRow->forceActiveFocus();
    settle();

    QQuickItem* fileList = findItem(QStringLiteral("fileList"));
    QVERIFY(fileList);
    QVERIFY2(!fileList->hasActiveFocus(), "the pane must not hold the keyboard, or this proves nothing");

    // Ctrl+Up: up a level, from wherever the keyboard happens to be.
    pressKey(Qt::Key_Up, Qt::ControlModifier);
    QVERIFY2(waitFor([this, &start] { return pane()->currentUri() != start; }),
        "Ctrl+Up has to go up a level with the keyboard in the sidebar");

    // Back down, and the cursor onto a file.
    pane()->navigateTo(root);
    QVERIFY(waitFor([this] { return !pane()->isLoading(); }));
    const int row = pane()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("one.txt")).toString());
    QVERIFY(row >= 0);
    pane()->setCurrentIndex(row);
    settle();

    sidebarRow->forceActiveFocus();
    settle();
    QVERIFY(!fileList->hasActiveFocus());

    const int before = m_app->tabs()->rowCount();
    pressKey(Qt::Key_F3);
    const QString one = m_tree->rootUri().child(QStringLiteral("one.txt")).toString();
    QVERIFY2(waitFor([this, before, one] { return previewIsOpenOn(m_app->tabs(), before + 1, one); }),
        "F3 has to preview the file under the pane's cursor with the keyboard in the sidebar");
    QCOMPARE(m_app->tabs()->currentController()->property("currentUri").toString(), one);
}

// ------------------------------------------------------- the grid's own keys
//
// In grid mode the two arrows that obviously mean "the tile to the left" and
// "the tile to the right" did nothing at all, and the two that worked moved by
// one entry rather than by a visual row. Paging moved by fifteen, a constant that
// is a guess at a list's page height and means nothing in either view at any
// window size. See MOLE-138.

BrowserController* TestKeyboardNavigation::browser() const
{
    return qobject_cast<BrowserController*>(m_app->tabs()->currentController());
}

bool TestKeyboardNavigation::showTiles()
{
    BrowserController* tab = browser();
    if (!tab)
        return false;
    tab->setViewMode(BrowserController::ViewMode::Grid);
    settle();
    // **All of it waited for, none of it checked once.** The grid is visible as
    // soon as the mode changes and gets its size from the layout pass, which runs
    // on the way to a frame -- and settle() stops asking for frames on a machine
    // where one has taken longer than its guard. Under load on Fedora 45 that left
    // the grid visible at 0x0 at the moment this used to look, and laid out at
    // 1022x516 a moment later: the case failed before it had asked anything. See
    // MOLE-447.
    //
    // The grid takes the keyboard when it becomes the visible view, and a key
    // sent before it has a size goes nowhere.
    return waitFor(
        [this] {
            QQuickItem* grid = findItem(QStringLiteral("fileGrid"));
            return grid && grid->isVisible() && grid->width() > 0 && grid->height() > 0;
        },
        10000);
}

int TestKeyboardNavigation::gridColumns() const
{
    QQuickItem* grid = findItem(QStringLiteral("fileGrid"));
    if (!grid)
        return 0;
    const qreal cell = grid->property("cellWidth").toReal();
    return cell <= 0 ? 0 : qMax(1, int(grid->width() / cell));
}

/// Enough entries for a page to be smaller than the folder, so paging can be
/// asserted as a distance rather than as a clamp to the end.
bool TestKeyboardNavigation::fillFolder(int files)
{
    for (int i = 0; i < files; ++i) {
        if (!m_tree->writeFile(QStringLiteral("row-%1.txt").arg(i, 3, 10, QLatin1Char('0'))))
            return false;
    }
    pane()->refresh();
    const int expected = 5 + files;
    return waitFor([this, expected] { return pane()->files()->rowCount() == expected; }, 10000);
}

void TestKeyboardNavigation::gridArrowsMoveInTwoDimensions()
{
    QVERIFY(fillFolder(60));
    QVERIFY(showTiles());

    const int columns = gridColumns();
    QVERIFY2(columns >= 2, qPrintable(QStringLiteral("this window fits %1 columns").arg(columns)));

    QCOMPARE(pane()->currentIndex(), 0);

    // Sideways, which used to do nothing at all.
    QVERIFY(pressKeyUntil(Qt::Key_Right, [&] { return pane()->currentIndex() == 1; }));
    QCOMPARE(pane()->currentIndex(), 1);
    QVERIFY(pressKeyUntil(Qt::Key_Left, [&] { return pane()->currentIndex() == 0; }));
    QCOMPARE(pane()->currentIndex(), 0);
    // And neither leaves the folder at either end. Nothing to wait for here
    // either: the claim is that the key did nothing.
    pressKey(Qt::Key_Left);
    QCOMPARE(pane()->currentIndex(), 0);
    pane()->cursorToEnd();
    const int last = pane()->files()->rowCount() - 1;
    QCOMPARE(pane()->currentIndex(), last);
    pressKey(Qt::Key_Right);
    QCOMPARE(pane()->currentIndex(), last);

    // Down and up move a visual row, which is the column count -- not one entry.
    pane()->cursorToStart();
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == columns; }));
    QCOMPARE(pane()->currentIndex(), columns);
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == 2 * columns; }));
    QCOMPARE(pane()->currentIndex(), 2 * columns);
    QVERIFY(pressKeyUntil(Qt::Key_Up, [&] { return pane()->currentIndex() == columns; }));
    QCOMPARE(pane()->currentIndex(), columns);
}

/// A window narrow enough for one column is the case an arithmetic mistake would
/// leave standing still.
void TestKeyboardNavigation::gridArrowsMoveOneEntryWhenOnlyOneColumnFits()
{
    QVERIFY(fillFolder(30));
    QVERIFY(showTiles());

    const QSize was = m_window->size();
    m_window->resize(360, was.height());
    QVERIFY(waitFor([this] { return gridColumns() == 1; }));
    settle();

    pane()->cursorToStart();
    QVERIFY(pressKeyUntil(Qt::Key_Down, [&] { return pane()->currentIndex() == 1; }));
    QCOMPARE(pane()->currentIndex(), 1);
    QVERIFY(pressKeyUntil(Qt::Key_Up, [&] { return pane()->currentIndex() == 0; }));
    QCOMPARE(pane()->currentIndex(), 0);

    m_window->resize(was);
    settle();
}

void TestKeyboardNavigation::pagingMovesByWhatIsVisibleRatherThanFifteen()
{
    QVERIFY(fillFolder(200));

    QQuickItem* list = findItem(QStringLiteral("fileList"));
    QVERIFY(list);
    const int rowHeight = m_app->listRowHeight();
    QVERIFY(rowHeight > 0);

    const auto pageIs = [&] { return qMax(1, int(list->height() / rowHeight)); };

    const QSize was = m_window->size();
    for (int height : { was.height(), was.height() / 2 }) {
        m_window->resize(was.width(), height);
        QVERIFY(waitFor([&] { return list->height() > 0; }));
        settle();

        const int page = pageIs();
        QVERIFY2(
            page > 1, qPrintable(QStringLiteral("a %1px list fits %2 rows").arg(list->height()).arg(page)));

        pane()->cursorToStart();
        QVERIFY(pressKeyUntil(Qt::Key_PageDown, [&] { return pane()->currentIndex() == page; }));
        QCOMPARE(pane()->currentIndex(), page);
        QVERIFY(pressKeyUntil(Qt::Key_PageUp, [&] { return pane()->currentIndex() == 0; }));
        QCOMPARE(pane()->currentIndex(), 0);
    }
    // The two heights have to have measured different pages, or this asserted
    // one number twice.
    m_window->resize(was.width(), was.height());
    QVERIFY(waitFor([&] { return list->height() > 0; }));
    settle();
    const int tall = pageIs();
    m_window->resize(was.width(), was.height() / 2);
    QVERIFY(waitFor([&] { return list->height() > 0; }));
    settle();
    QVERIFY2(pageIs() < tall, "the page has to follow the window, not a constant");

    m_window->resize(was);
    settle();
}

void TestKeyboardNavigation::ctrlArrowsStillNavigateHistoryInTheGrid()
{
    QVERIFY(showTiles());

    const QString start = pane()->currentUri();
    QVERIFY(pane()->activate(0)); // alpha, the first folder
    QVERIFY(waitFor([this, start] { return pane()->currentUri() != start; }));

    pressKey(Qt::Key_Left, Qt::ControlModifier);
    QVERIFY(waitFor([this, start] { return pane()->currentUri() == start; }));
    pressKey(Qt::Key_Right, Qt::ControlModifier);
    QVERIFY(waitFor([this, start] { return pane()->currentUri() != start; }));
}

/// The whole argument for a fourth view mode rather than a fourth feature is that
/// everything the browser has comes with it. Asserted rather than assumed. See
/// MOLE-139.
void TestKeyboardNavigation::theGalleryIsTheSamePaneWithBiggerTiles()
{
    BrowserController* tab = browser();
    QVERIFY(tab);
    tab->setViewMode(BrowserController::ViewMode::Gallery);
    settle();

    QQuickItem* grid = findItem(QStringLiteral("fileGrid"));
    QVERIFY(grid);
    QVERIFY(waitFor([grid] { return grid->isVisible() && grid->width() > 0; }));
    // One GridView serves both tile views; the gallery differs in its cell size
    // and in nothing else.
    QCOMPARE(grid->property("cellWidth").toInt(), tab->tileWidth());
    QCOMPARE(grid->property("cellHeight").toInt(), tab->tileHeight());
    QVERIFY2(tab->tileWidth() >= 200, "a gallery tile has room for a 160-pixel picture");

    // Selection, and Insert advancing in listing order.
    pane()->cursorToStart();
    QVERIFY(pressKeyUntil(Qt::Key_Insert, [&] { return pane()->files()->selectionCount() == 1; }));
    QCOMPARE(pane()->files()->selectionCount(), 1);
    QCOMPARE(pane()->currentIndex(), 1);
    QVERIFY(pressKeyUntil(Qt::Key_Space, [&] { return pane()->files()->selectionCount() == 2; }));
    QCOMPARE(pane()->files()->selectionCount(), 2);
    QCOMPARE(pane()->currentIndex(), 2);
    QVERIFY(pressKeyUntil(Qt::Key_Escape, [&] { return pane()->files()->selectionCount() == 0; }));
    QCOMPARE(pane()->files()->selectionCount(), 0);

    // Filter-by-typing, with no shortcut to remember.
    pressKey(Qt::Key_B); // "beta"
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 1; }, 3000));
    QQuickItem* filter = findItem(QStringLiteral("filterField"));
    QVERIFY(filter);
    QVERIFY2(filter->hasActiveFocus(), "the keyboard has to move into the filter here too");
    pressKey(Qt::Key_Escape);
    QVERIFY(waitFor([this] { return pane()->files()->rowCount() == 5; }, 3000));

    // Sorting, which is the model's and so is shared by construction.
    pane()->files()->setSortDescending(false);
    settle();
    const QString ascending = pane()->files()->nameAt(0);
    pane()->files()->setSortDescending(true);
    settle();
    QVERIFY2(pane()->files()->nameAt(0) != ascending, "sorting has to reach the tiles");
    pane()->files()->setSortDescending(false);
    settle();

    // A folder of files with no thumbnails has to be worth looking at: the name
    // is readable rather than elided to nothing in a 200-pixel tile.
    QQuickItem* tile = nullptr;
    QMetaObject::invokeMethod(grid, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, tile), Q_ARG(int, 0));
    QVERIFY(tile);
    QQuickItem* tileName = findItem(tile, QStringLiteral("tileName"));
    QVERIFY(tileName);
    QCOMPARE(tileName->property("text").toString(), pane()->files()->nameAt(0));
    QVERIFY2(!tileName->property("truncated").toBool(),
        qPrintable(QStringLiteral("\"%1\" does not fit a %2px tile")
                       .arg(tileName->property("text").toString())
                       .arg(tab->tileWidth())));
    QVERIFY(tileName->width() > tab->tileWidth() / 2);
    // And a directory says it is one, so a folder among photographs cannot read
    // as a picture that failed to load.
    QQuickItem* caption = findItem(tile, QStringLiteral("tileCaption"));
    QVERIFY(caption);
    QCOMPARE(caption->property("text").toString(), QStringLiteral("folder"));

    // And F3 opens a preview of the tile under the cursor.
    const int row = pane()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("one.txt")).toString());
    QVERIFY(row >= 0);
    pane()->setCurrentIndex(row);
    settle();
    const int tabsBefore = m_app->tabs()->rowCount();
    const QString one = m_tree->rootUri().child(QStringLiteral("one.txt")).toString();
    QVERIFY(pressKeyUntil(Qt::Key_F3, [&] { return previewIsOpenOn(m_app->tabs(), tabsBefore + 1, one); }));
    QCOMPARE(m_app->tabs()->rowCount(), tabsBefore + 1);
    QCOMPARE(m_app->tabs()->currentController()->property("currentUri").toString(), one);
}

void TestKeyboardNavigation::theKeyboardKeepsWorkingWhileAnErrorIsOnScreen()
{
    // **Every window shortcut died for six seconds after any failed operation.**
    // The browser view's error toast was a Popup with the default closePolicy,
    // which closes on Escape -- and Qt Quick Controls suppresses a window
    // `Shortcut` while an overlay popup wants key events and does not contain the
    // shortcut's item. Main.qml carries a comment about exactly this for the
    // window's own toast and fixes it with `Popup.CloseOnPressOutside`; this copy
    // did not get the line. So a refused rename, a drop with nowhere to go or
    // "no drive is mounted here" took F3, Ctrl+W, Ctrl+T, Ctrl+R and F4 away at
    // the moment somebody most wants them. See ui/Toast.qml and MOLE-398.
    const int tabs = m_app->tabs()->rowCount();

    // The failure a pane reports, reported the way it reports it.
    emit browser() -> operationFailed(QStringLiteral("No drive is mounted here"));
    settle();

    // And the keyboard still reaches the window.
    pressKey(Qt::Key_T, Qt::ControlModifier);
    QVERIFY2(waitFor([this, tabs] { return m_app->tabs()->rowCount() == tabs + 1; }, 3000),
        "Ctrl+T did nothing while an error was on screen");
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Mole"));
    app.setApplicationName(QStringLiteral("mole-tests"));
    mole::registerCoreMetaTypes();
    QQuickStyle::setStyle(QStringLiteral("Material"));

    TestKeyboardNavigation testObject;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&testObject, argc, argv);
}

namespace {

/// Opens the palette, types `query`, and runs the entry at the top -- after
/// checking that it is the one called `title`, so a near miss like "Bulk
/// rename…" cannot pass for "Rename…".
bool runFromThePalette(QQuickWindow* window, QQuickItem* root, const QString& query, const QString& title)
{
    QTest::keyClick(window, Qt::Key_R, Qt::ControlModifier);
    QQuickItem* list = nullptr;
    const auto findList = [&] {
        QList<QQuickItem*> pending { root };
        while (!pending.isEmpty()) {
            QQuickItem* item = pending.takeFirst();
            if (item->objectName() == QLatin1String("commandPaletteList")) {
                list = item;
                return true;
            }
            pending.append(item->childItems());
        }
        return false;
    };
    if (!waitFor(findList, 10000))
        return false;
    for (const QChar c : query)
        QTest::keyClick(window, c.toLatin1());
    auto* model = list->property("model").value<QAbstractItemModel*>();
    if (!model)
        return false;
    const int titleRole = model->roleNames().key("title", -1);
    if (!waitFor(
            [&] { return model->rowCount() > 0 && model->index(0, 0).data(titleRole).toString() == title; },
            10000)) {
        qWarning() << "the palette's first entry for" << query << "is"
                   << (model->rowCount() > 0 ? model->index(0, 0).data(titleRole).toString() : QString());
        return false;
    }
    QTest::keyClick(window, Qt::Key_Return);
    return true;
}

} // namespace

/// Rename was F2 and nothing else. From the palette it reaches the same dialog,
/// holding the same name, and renames the same way. See MOLE-544.
void TestKeyboardNavigation::thePaletteRenamesThroughTheSameDialog()
{
    const QString was = pane()->currentName();
    QVERIFY(!was.isEmpty());
    QVERIFY(runFromThePalette(
        m_window, m_window->contentItem(), QStringLiteral("rename"), QStringLiteral("Rename…")));
    QVERIFY2(
        waitFor([this] { return aNameIsBeingAskedFor(m_window); }, 10000), "the pane's rename dialog opened");
    QCOMPARE(m_window->activeFocusItem()->property("text").toString(), was);

    QTest::keyClick(m_window, Qt::Key_A, Qt::ControlModifier);
    nameTheFolder(m_window, QStringLiteral("renamed.txt"));
    QVERIFY(waitFor(
        [this] { return QFileInfo::exists(m_tree->absolute(QStringLiteral("renamed.txt"))); }, 10000));
    QVERIFY(!QFileInfo::exists(m_tree->absolute(was)));
}

/// Delete was F8 and the Delete key. From the palette it asks the same
/// question, naming the same files. See MOLE-544.
void TestKeyboardNavigation::thePaletteDeletesThroughTheSameDialog()
{
    pressKey(Qt::Key_Insert);
    QVERIFY(waitFor([this] { return pane()->files()->selectionCount() == 1; }));
    QVERIFY(runFromThePalette(
        m_window, m_window->contentItem(), QStringLiteral("delete"), QStringLiteral("Delete…")));
    QQuickItem* listed = nullptr;
    QVERIFY2(
        waitFor(
            [this, &listed] { return (listed = findItem(QStringLiteral("deleteTargetList"))) != nullptr; },
            10000),
        "the palette opened the pane's own delete dialog");
    settle();
    QCOMPARE(listed->property("count").toInt(), 1);
    pressKey(Qt::Key_Escape);
}

/// Copy and move were F5 and F6. In a tab with one pane the keys explain that a
/// second pane is needed, and the palette's entries do exactly the same rather
/// than a second behaviour of their own. See MOLE-544.
void TestKeyboardNavigation::thePaletteCopiesAndMovesTheWayTheKeysDo()
{
    const auto hintShowing = [this] {
        QQuickItem* hint = findItem(QStringLiteral("transferHintText"));
        return hint && hint->isVisible();
    };
    pressKey(Qt::Key_Insert);
    QVERIFY(waitFor([this] { return pane()->files()->selectionCount() == 1; }));

    QVERIFY(pressKeyUntil(Qt::Key_F5, hintShowing));
    pressKey(Qt::Key_Escape);
    QVERIFY(waitFor([&] { return !hintShowing(); }, 10000));

    QVERIFY(runFromThePalette(
        m_window, m_window->contentItem(), QStringLiteral("copy"), QStringLiteral("Copy…")));
    QVERIFY2(waitFor(hintShowing, 10000), "the palette's Copy… did not do what F5 does");
    pressKey(Qt::Key_Escape);
    QVERIFY(waitFor([&] { return !hintShowing(); }, 10000));

    QVERIFY(runFromThePalette(
        m_window, m_window->contentItem(), QStringLiteral("move"), QStringLiteral("Move…")));
    QVERIFY2(waitFor(hintShowing, 10000), "the palette's Move… did not do what F6 does");
    pressKey(Qt::Key_Escape);
}

/// Greyed out rather than failing after the fact: with nothing to act on, the
/// four operations are not offered as things that would work. See MOLE-544.
void TestKeyboardNavigation::theOperationsAreGreyedOutWhereTheyCannotRun()
{
    const auto enabled = [this](const QString& id) { return isEnabled(id); };
    for (const char* id : { "mole.ops.rename", "mole.ops.copy", "mole.ops.move", "mole.ops.delete",
             "mole.ops.selectAll", "mole.ops.invertSelection" })
        QVERIFY2(enabled(QString::fromLatin1(id)), id);

    // An empty folder: nothing to rename, copy, move, delete or select.
    pane()->navigateTo(m_tree->rootUri().child(QStringLiteral("gamma")).toString());
    QVERIFY(waitFor(
        [this] { return pane()->files()->rowCount() == 0 && !pane()->property("loading").toBool(); }, 10000));
    for (const char* id : { "mole.ops.rename", "mole.ops.copy", "mole.ops.move", "mole.ops.delete",
             "mole.ops.selectAll", "mole.ops.invertSelection" })
        QVERIFY2(!enabled(QString::fromLatin1(id)), id);
}

bool TestKeyboardNavigation::isEnabled(const QString& id) const
{
    for (const QVariant& section : m_app->buildMenu()) {
        for (const QVariant& entry : section.toMap().value(QStringLiteral("actions")).toList()) {
            const QVariantMap action = entry.toMap();
            if (action.value(QStringLiteral("id")).toString() == id)
                return action.value(QStringLiteral("enabled")).toBool();
        }
    }
    return false;
}

int TestKeyboardNavigation::copiesSoFar() const
{
    int copies = 0;
    for (Task* task : m_app->services().tasks->tasks())
        copies += qobject_cast<TransferTask*>(task) ? 1 : 0;
    return copies;
}

/// What is on the clipboard, as another file manager puts it there.
static void copyElsewhere(const QStringList& paths)
{
    auto* mime = new QMimeData;
    QList<QUrl> urls;
    for (const QString& path : paths)
        urls.append(QUrl::fromLocalFile(path));
    mime->setUrls(urls);
    QGuiApplication::clipboard()->setMimeData(mime);
}

/// Copy in another file manager, Ctrl+V here. See MOLE-553.
void TestKeyboardNavigation::ctrlVPastesIntoTheFolderInFront()
{
    TempTree elsewhere;
    QVERIFY(elsewhere.writeFile(QStringLiteral("aardvark.txt"), "a"));
    QVERIFY(elsewhere.writeFile(QStringLiteral("zebra.txt"), "z"));
    copyElsewhere({ elsewhere.absolute(QStringLiteral("zebra.txt")),
        elsewhere.absolute(QStringLiteral("aardvark.txt")) });

    QVERIFY(pressKeyUntil(
        Qt::Key_V, [this] { return pane()->currentName() == QLatin1String("zebra.txt"); },
        Qt::ControlModifier));
    QVERIFY(QFileInfo::exists(m_tree->absolute(QStringLiteral("zebra.txt"))));
    QVERIFY(QFileInfo::exists(m_tree->absolute(QStringLiteral("aardvark.txt"))));

    // A screenshot, which is a file nowhere until now.
    auto* shot = new QMimeData;
    QImage image(4, 4, QImage::Format_ARGB32);
    image.fill(Qt::red);
    shot->setImageData(image);
    QGuiApplication::clipboard()->setMimeData(shot);
    QVERIFY(pressKeyUntil(
        Qt::Key_V, [this] { return pane()->currentName().startsWith(QLatin1String("Pasted image ")); },
        Qt::ControlModifier));
}

/// The same question a drop asks, in the same dialog, and nothing written until
/// it has been answered.
void TestKeyboardNavigation::ctrlVAsksAboutANameThatIsTaken()
{
    TempTree elsewhere;
    QVERIFY(elsewhere.writeFile(QStringLiteral("one.txt"), "theirs"));
    copyElsewhere({ elsewhere.absolute(QStringLiteral("one.txt")) });

    // The box that names the clash, which only the transfer dialog has.
    QVERIFY(pressKeyUntil(
        Qt::Key_V,
        [this] {
            QQuickItem* warning = findItem(QStringLiteral("collisionWarning"));
            return warning && warning->isVisible();
        },
        Qt::ControlModifier));
    QCOMPARE(copiesSoFar(), 0);

    // Not answered is not pasted, and the keyboard goes back to the listing.
    QVERIFY(pressKeyUntil(Qt::Key_Escape, [this] {
        QQuickItem* warning = findItem(QStringLiteral("collisionWarning"));
        return !warning || !warning->isVisible();
    }));
    QCOMPARE(copiesSoFar(), 0);
}

/// Ctrl+V while typing is the field's own paste. A window shortcut would take it
/// from the field if the field did not claim it first, and what is on the
/// clipboard here is a file as well as its name, so the wrong answer would show.
void TestKeyboardNavigation::ctrlVInAFieldIsTheFieldsOwn()
{
    TempTree elsewhere;
    QVERIFY(elsewhere.writeFile(QStringLiteral("pasted"), "x"));
    const auto offer = [&elsewhere] {
        auto* mime = new QMimeData;
        mime->setText(QStringLiteral("pasted"));
        mime->setUrls({ QUrl::fromLocalFile(elsewhere.absolute(QStringLiteral("pasted"))) });
        QGuiApplication::clipboard()->setMimeData(mime);
    };
    const auto focusedText = [this] {
        QQuickItem* held = m_window->activeFocusItem();
        return held ? held->property("text").toString() : QString();
    };
    offer();

    // The path bar.
    pressKey(Qt::Key_G, Qt::ControlModifier);
    QQuickItem* path = findItem(QStringLiteral("pathField"));
    QVERIFY(path && path->hasActiveFocus());
    pressKey(Qt::Key_A, Qt::ControlModifier);
    QVERIFY(pressKeyUntil(
        Qt::Key_V, [&] { return focusedText() == QLatin1String("pasted"); }, Qt::ControlModifier));
    QVERIFY(pressKeyUntil(Qt::Key_Escape, [path] { return !path->hasActiveFocus(); }));

    // The filter.
    pressKey(Qt::Key_T);
    QQuickItem* filter = findItem(QStringLiteral("filterField"));
    QVERIFY(filter);
    QVERIFY(waitFor([filter] { return filter->hasActiveFocus(); }));
    QVERIFY(pressKeyUntil(
        Qt::Key_V, [&] { return focusedText() == QLatin1String("tpasted"); }, Qt::ControlModifier));
    QVERIFY(pressKeyUntil(Qt::Key_Escape, [filter] { return !filter->hasActiveFocus(); }));

    // A new name.
    pressKey(Qt::Key_F2);
    QVERIFY(waitFor([this] { return aNameIsBeingAskedFor(m_window); }, 10000));
    pressKey(Qt::Key_A, Qt::ControlModifier);
    QVERIFY(pressKeyUntil(
        Qt::Key_V, [&] { return focusedText() == QLatin1String("pasted"); }, Qt::ControlModifier));
    pressKey(Qt::Key_Escape);

    QCOMPARE(copiesSoFar(), 0);
}

void TestKeyboardNavigation::pasteIsGreyedOutWhereThereIsNothingToPasteOrNowhereToPutIt()
{
    const QString paste = QStringLiteral("mole.clipboard.paste");
    QGuiApplication::clipboard()->clear();
    QVERIFY(waitFor([&] { return !isEnabled(paste); }));
    pressKey(Qt::Key_V, Qt::ControlModifier);

    // Noticed when the clipboard changes, with nothing in the window touched.
    const int before = m_app->actionsRevision();
    QGuiApplication::clipboard()->setText(QStringLiteral("some words"));
    QVERIFY(waitFor([&] { return isEnabled(paste); }));
    QVERIFY2(waitFor([&] { return m_app->actionsRevision() > before; }), "the ribbon was not told");

    // A folder that cannot be written to.
    TempTree archive;
    auto sealed = std::make_shared<FaultyFileSystem>(std::make_shared<LocalFileSystem>());
    sealed->readOnly();
    Mount mount;
    mount.id = QStringLiteral("sealed");
    mount.displayName = QStringLiteral("Sealed");
    mount.root = archive.rootUri();
    mount.fileSystem = sealed;
    m_app->services().vfs->addMount(mount);
    pane()->navigateTo(mount.root.toString());
    QVERIFY(waitFor([this] { return !pane()->isLoading(); }, 10000));
    QVERIFY(!pane()->isWritable());
    QVERIFY(!isEnabled(paste));
    pressKey(Qt::Key_V, Qt::ControlModifier);

    QCOMPARE(copiesSoFar(), 0);
}

/// The icons are stroked in a token, not shipped in a colour: one dark theme
/// and one light, and the same icon follows each. See MOLE-545 and ADR-0118.
void TestKeyboardNavigation::thePalettesIconsAreDrawnInTheThemesColour()
{
    QObject* colour = m_app->property("colour").value<QObject*>();
    QVERIFY(colour);

    const auto firstIcon = [this]() -> QQuickItem* {
        QList<QQuickItem*> pending { m_window->contentItem() };
        while (!pending.isEmpty()) {
            QQuickItem* item = pending.takeFirst();
            if (item->objectName() == QLatin1String("icon") && item->property("available").toBool()
                && item->isVisible())
                return item;
            pending.append(item->childItems());
        }
        return nullptr;
    };

    QList<QColor> drawn;
    for (const QString& theme : { QStringLiteral("Midnight"), QStringLiteral("Paper") }) {
        m_app->setTheme(theme);
        QCOMPARE(colour->property("theme").toString(), theme);
        pressKey(Qt::Key_R, Qt::ControlModifier);
        QQuickItem* icon = nullptr;
        QVERIFY2(waitFor([&] { return (icon = firstIcon()) != nullptr; }, 10000), "the palette drew no icon");
        QCOMPARE(icon->property("color").value<QColor>(), colour->property("accent").value<QColor>());
        drawn.append(icon->property("color").value<QColor>());
        pressKey(Qt::Key_Escape);
        QVERIFY(waitFor([&] { return firstIcon() == nullptr; }, 10000));
    }
    QVERIFY2(drawn.first() != drawn.last(), "the same icon was drawn in one colour under both themes");
}

#include "tst_KeyboardNavigation.moc"
