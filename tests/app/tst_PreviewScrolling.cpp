#include "plugins/builtin/BrowserFeature.h"
#include "plugins/builtin/PreviewFeature.h"
#include "support/MoleTestMain.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/models/TabsModel.h"

#include "core/CoreMetaTypes.h"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPdfWriter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStyleHints>
#include <QTest>
#include <QWheelEvent>

#include "plugins/builtin/SearchFeatures.h"
#include "ui/models/FileListModel.h"

using namespace mole;
using namespace mole::test;

/// What one turn of the mouse wheel does in the previews, where it was first
/// fixed, and in the views the rest of the application scrolls most. That every
/// other view declares the same handler is tst_QmlConventions's to hold.
///
/// A notch used to be handed to each viewer's Flickable, which turns it into a
/// flick velocity and decelerates it, so how far it went was a property of an
/// animation rather than a distance -- and it came to a fraction of what the same
/// notch moves anywhere else on the desktop. One shared handler, ScrollWheel.qml,
/// now makes a notch wheelScrollLines of the viewer's own lines, and a touchpad's
/// pixelDelta exactly that many pixels. See MOLE-472 and MOLE-491.
///
/// Each case asserts a distance computed here from what is on the screen -- a
/// delegate's height, a font's line spacing -- rather than one read back from the
/// handler, so a handler that moved its own idea of a line by the wrong amount
/// cannot agree with itself and pass. Its own binary rather than more of
/// tst_Preview, which is headless: a wheel event needs a window to land in.
class TestPreviewScrolling : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();

    void aNotchMovesTheTextBodyByThreeOfItsLines();
    void aNotchMovesAnImageAtActualSizeByThreeLinesOfText();
    void aNotchMovesTheFileInformationByThreeLinesOfText();
    void aNotchMovesTheBytesByThreeOfTheirRows();
    void aNotchMovesADocumentByThreeLinesOfText();
    void aNotchMovesTheListOfTablesByThreeOfItsRows();
    void aNotchMovesAGridByThreeOfItsRows();
    void aNotchMovesTheSearchResultsByThreeOfTheirRows();
    void aNotchMovesAFolderListingByThreeOfItsRows();
    void aNotchMovesTheGalleryByOneRowOfTiles();
    void aNotchMovesTheSearchCriteriaByThreeLinesOfText();
    void shiftTurnsTheWheelSideways();
    void theWheelStopsAtTheEnd();
    void theBodyDrawsNoFieldAroundTheFile_data();
    void theBodyDrawsNoFieldAroundTheFile();

private:
    struct Moved
    {
        qreal x = 0;
        qreal y = 0;
    };

    /// Starts the window, at a height of its own when a case needs content that
    /// is taller than the frame and the content is not long by itself.
    void start(int windowHeight = 900);
    /// Opens a file of the fixture in a preview tab and waits for its viewer.
    PreviewTabController* preview(const QString& relativePath);
    /// The Flickable that moves: the item itself, or a ScrollView's contentItem.
    static QQuickItem* flickableOf(QQuickItem* item);
    /// Sends one wheel event to the middle of `over` and waits for the view to
    /// stop moving. Answers how far it moved, positive being down and right.
    Moved turn(QQuickItem* over, QPoint angleDelta, QPoint pixelDelta = {},
        Qt::KeyboardModifiers modifiers = Qt::NoModifier, int pieces = 1);
    /// One line of the application's text, for the viewers with no lines of their
    /// own. Qt.application.font is QGuiApplication::font().
    static qreal applicationLine() { return QFontMetricsF(QGuiApplication::font()).lineSpacing(); }
    /// What a notch is worth: wheelScrollLines of whatever a line is.
    static qreal notch(qreal line) { return QGuiApplication::styleHints()->wheelScrollLines() * line; }
    /// Whether a distance is the one asked for, to the pixel: a view may keep its
    /// content on whole pixels, and a ScrollView's does.
    static bool toThePixel(qreal moved, qreal expected) { return qAbs(moved - expected) < 1.0; }
    /// Asserts a notch down moves `view` by `line` lines' worth, and a touchpad
    /// event by its pixels exactly, and says what it measured.
    void expectNotchAndPixels(QQuickItem* view, qreal line, const char* what);
    /// The active pane of the first browser tab, pointed at a folder of
    /// `count` files.
    void openCrowdedFolder(int count);
    QQuickItem* shown(const QString& objectName) const;

    std::unique_ptr<QmlAppHarness> m_harness;
    /// When the last wheel event was sent, in the milliseconds an event carries.
    /// See turn().
    ulong m_wheelTime = 0;
};

void TestPreviewScrolling::cleanup()
{
    m_harness.reset();
}

void TestPreviewScrolling::start(int windowHeight)
{
    m_harness = std::make_unique<QmlAppHarness>();
    QmlAppHarness::Options options;
    options.windowHeight = windowHeight;
    QString error;
    QVERIFY2(m_harness->start(options, &error), qPrintable(error));
}

PreviewTabController* TestPreviewScrolling::preview(const QString& relativePath)
{
    m_harness->app()->previewFile(m_harness->fixtureUri() + QLatin1Char('/') + relativePath);
    m_harness->settle();
    auto* tab = qobject_cast<PreviewTabController*>(m_harness->app()->tabs()->currentController());
    if (tab)
        m_harness->until([tab] { return tab->viewer() != nullptr; });
    return tab;
}

QQuickItem* TestPreviewScrolling::flickableOf(QQuickItem* item)
{
    if (!item)
        return nullptr;
    if (item->inherits("QQuickFlickable"))
        return item;
    return item->property("contentItem").value<QQuickItem*>();
}

TestPreviewScrolling::Moved TestPreviewScrolling::turn(
    QQuickItem* over, QPoint angleDelta, QPoint pixelDelta, Qt::KeyboardModifiers modifiers, int pieces)
{
    QQuickItem* view = flickableOf(over);
    if (!view)
        return {};
    const qreal x0 = view->property("contentX").toReal();
    const qreal y0 = view->property("contentY").toReal();

    const QPointF at = over->mapToScene(QPointF(over->width() / 2, over->height() / 2));
    QWindow* window = m_harness->window();
    // A wheel says how far it turned and nothing else; a touchpad says how far in
    // pixels, and does so in the middle of a gesture. A wheel with a finer step
    // -- most current mice, and every wheel under Wayland -- says one notch in
    // several pieces, which is what `pieces` sends.
    for (int piece = 0; piece < pieces; ++piece) {
        QWheelEvent event(at, window->mapToGlobal(at), pixelDelta, angleDelta / pieces, Qt::NoButton, modifiers,
            pixelDelta.isNull() ? Qt::NoScrollPhase : Qt::ScrollUpdate, false);
        // Each piece a little after the last, the way a real wheel's events come.
        // Qt Quick's own wheel handling makes a speed out of the time between two
        // events, and an event built here says it happened at 0 unless told
        // otherwise. So every event after the first arrived no time after the one
        // before, and Qt moved the view nothing for it. MOLE-483 measured a whole
        // notch over the listing at 0 px that way, which was the measurement and not
        // the listing: stamped, the same listing with no handler moves 72 px a notch
        // and 9 px for the notch in pieces, which is the fault MOLE-491 fixed.
        m_wheelTime += 16;
        event.setTimestamp(m_wheelTime);
        QGuiApplication::sendEvent(window, &event);
    }

    // Waited for on the view having stopped, not on a clock: the old behaviour
    // was an animation, and how long one takes is the machine's business.
    m_harness->until([view] { return !view->property("moving").toBool(); });
    m_harness->settle(2);
    return { view->property("contentX").toReal() - x0, view->property("contentY").toReal() - y0 };
}

void TestPreviewScrolling::expectNotchAndPixels(QQuickItem* view, qreal line, const char* what)
{
    QVERIFY2(line >= 8, qPrintable(QStringLiteral("%1: a line of %2 px is not a line").arg(what).arg(line)));
    QQuickItem* flickable = flickableOf(view);
    QVERIFY(flickable);
    // Room for the largest single movement below, or the bound would decide the
    // distance rather than the wheel. Every step goes back to where it started, so
    // that is all the room the case needs.
    const qreal room = flickable->property("contentHeight").toReal() - flickable->height();
    QVERIFY2(room > qMax(notch(line), 37.0) + 1,
        qPrintable(QStringLiteral("%1: %2 px of room to scroll is not enough to measure in").arg(what).arg(room)));

    // One notch down, and back up by the same distance.
    const Moved notched = turn(view, QPoint(0, -120));
    qInfo("%s: a notch moved %.1f px, expected %.1f (a line is %.1f px)", what, notched.y, notch(line), line);
    QVERIFY(toThePixel(notched.y, notch(line)));
    QCOMPARE(notched.x, 0.0);
    QVERIFY(toThePixel(turn(view, QPoint(0, 120)).y, -notch(line)));

    // The same notch from a wheel that reports it in eighths goes exactly as far.
    // This is the fault as it was reported: a Flickable makes a distance out of
    // the square of a velocity, so eight small turns came to a fraction of one
    // large one -- nothing at all, measured here before the fix, against 72 px for
    // the whole notch.
    const Moved pieces = turn(view, QPoint(0, -120), {}, Qt::NoModifier, 8);
    qInfo("%s: a notch in eight pieces moved %.1f px", what, pieces.y);
    QVERIFY(toThePixel(pieces.y, notch(line)));
    turn(view, QPoint(0, 120));

    // And a wheel with the finest step there is, one eighth of a degree at a time:
    // a third of a pixel each, which a view on whole pixels would round to nothing
    // if what was not moved yet were dropped rather than carried.
    const Moved fine = turn(view, QPoint(0, -120), {}, Qt::NoModifier, 120);
    qInfo("%s: a notch in 120 pieces moved %.1f px", what, fine.y);
    QVERIFY(toThePixel(fine.y, notch(line)));
    turn(view, QPoint(0, 120));

    // And a touchpad's 37 pixels, followed exactly.
    const Moved stroked = turn(view, QPoint(0, -37 * 8), QPoint(0, -37));
    qInfo("%s: 37 px from a touchpad moved %.1f px", what, stroked.y);
    QCOMPARE(stroked.y, 37.0);
}

void TestPreviewScrolling::aNotchMovesTheTextBodyByThreeOfItsLines()
{
    start();
    QByteArray text;
    for (int line = 1; line <= 2000; ++line)
        text += "line " + QByteArray::number(line) + " of a long log nobody wants to read by hand\n";
    QVERIFY(m_harness->writeFile(QStringLiteral("long.log"), text));
    QVERIFY(preview(QStringLiteral("long.log")));

    QQuickItem* body = m_harness->item(QStringLiteral("previewText"));
    QVERIFY(body);
    QVERIFY(m_harness->until([body] { return body->property("text").toString().size() > 1000; }));
    QQuickItem* scroll = m_harness->item(QStringLiteral("previewScroll"));
    QVERIFY(scroll);
    m_harness->settle(4);

    // The body's own line: the font the text is set in, at the size it is set at.
    const qreal line = QFontMetricsF(body->property("font").value<QFont>()).lineSpacing();
    expectNotchAndPixels(scroll, line, "text");
}

void TestPreviewScrolling::aNotchMovesAnImageAtActualSizeByThreeLinesOfText()
{
    start();
    QImage picture(2400, 3600, QImage::Format_RGB32);
    picture.fill(Qt::darkCyan);
    QVERIFY(picture.save(m_harness->fixturePath() + QStringLiteral("/tall.png")));
    QVERIFY(preview(QStringLiteral("tall.png")));

    QQuickItem* image = m_harness->item(QStringLiteral("imagePreview"));
    QVERIFY(image);
    // 1:1 is the only place a picture scrolls: fitted, it is never taller than the
    // frame.
    image->setProperty("actualSize", true);
    QQuickItem* frame = m_harness->item(QStringLiteral("imageFrame"));
    QVERIFY(frame);
    QVERIFY(m_harness->until([frame] { return frame->property("contentHeight").toReal() >= 3600; }, 20000));
    m_harness->settle(4);

    expectNotchAndPixels(frame, applicationLine(), "image");
}

void TestPreviewScrolling::aNotchMovesTheFileInformationByThreeLinesOfText()
{
    // A short window, because a file with nothing in it has only a handful of
    // facts to show, and the point is a frame the facts overflow.
    start(320);
    QVERIFY(m_harness->writeFile(QStringLiteral("nothing-in-it"), QByteArray()));
    PreviewTabController* tab = preview(QStringLiteral("nothing-in-it"));
    QVERIFY(tab);
    QCOMPARE(tab->viewerName(), QStringLiteral("File information"));

    QQuickItem* scroll = m_harness->item(QStringLiteral("fileInfoScroll"));
    QVERIFY(scroll);
    QQuickItem* flickable = flickableOf(scroll);
    QVERIFY(m_harness->until(
        [flickable] { return flickable->property("contentHeight").toReal() > flickable->height() + 60; }));
    m_harness->settle(4);

    expectNotchAndPixels(scroll, applicationLine(), "file information");
}

void TestPreviewScrolling::aNotchMovesTheBytesByThreeOfTheirRows()
{
    start();
    QByteArray bytes(64 * 1024, '\0');
    for (int i = 0; i < bytes.size(); ++i)
        bytes[i] = char(i * 7);
    QVERIFY(m_harness->writeFile(QStringLiteral("firmware.bin"), bytes));
    QVERIFY(preview(QStringLiteral("firmware.bin")));

    QQuickItem* rows = m_harness->item(QStringLiteral("hexRows"));
    QVERIFY(rows);
    QVERIFY(m_harness->until([rows] { return rows->property("count").toInt() > 1000; }));
    m_harness->settle(4);

    // A row as it is drawn: the first delegate's height, plus the gap between two.
    QQuickItem* first = nullptr;
    QMetaObject::invokeMethod(rows, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, first), Q_ARG(int, 0));
    QVERIFY(first);
    expectNotchAndPixels(rows, first->height() + rows->property("spacing").toReal(), "bytes");
}

void TestPreviewScrolling::aNotchMovesADocumentByThreeLinesOfText()
{
    start();
    const QString path = m_harness->fixturePath() + QStringLiteral("/report.pdf");
    {
        QPdfWriter writer(path);
        writer.setPageSize(QPageSize(QPageSize::A4));
        QPainter painter(&writer);
        for (int page = 0; page < 8; ++page) {
            if (page > 0)
                writer.newPage();
            painter.drawText(200, 200, QStringLiteral("Page %1").arg(page + 1));
        }
    }
    QVERIFY(preview(QStringLiteral("report.pdf")));

    QQuickItem* pages = m_harness->item(QStringLiteral("pdfPages"));
    if (!pages)
        QSKIP("this build has no PDF viewer");
    QVERIFY(m_harness->until([pages] { return pages->property("count").toInt() == 8; }, 20000));
    m_harness->settle(4);

    // A page is not a line -- three of them a notch would be a page-flipper -- so
    // a document scrolls by lines of text, as a picture does.
    expectNotchAndPixels(pages, applicationLine(), "document");
}

void TestPreviewScrolling::aNotchMovesTheListOfTablesByThreeOfItsRows()
{
    start();
    const QString path = m_harness->fixturePath() + QStringLiteral("/many.sqlite");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("wheel"));
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        for (int table = 0; table < 120; ++table)
            QVERIFY(query.exec(QStringLiteral("CREATE TABLE t%1 (id INTEGER)").arg(table, 3, 10, QLatin1Char('0'))));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("wheel"));
    QVERIFY(preview(QStringLiteral("many.sqlite")));

    QQuickItem* tables = m_harness->item(QStringLiteral("sqliteTableList"));
    QVERIFY(tables);
    QVERIFY(m_harness->until([tables] { return tables->property("count").toInt() == 120; }, 20000));
    m_harness->settle(4);

    QQuickItem* first = nullptr;
    QMetaObject::invokeMethod(tables, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, first), Q_ARG(int, 0));
    QVERIFY(first);
    expectNotchAndPixels(tables, first->height() + tables->property("spacing").toReal(), "list of tables");
}

void TestPreviewScrolling::aNotchMovesAGridByThreeOfItsRows()
{
    start();
    QByteArray csv = "id,name,amount\n";
    for (int row = 0; row < 600; ++row)
        csv += QByteArray::number(row) + ",item " + QByteArray::number(row) + "," + QByteArray::number(row * 3) + "\n";
    QVERIFY(m_harness->writeFile(QStringLiteral("ledger.csv"), csv));
    QVERIFY(preview(QStringLiteral("ledger.csv")));

    QQuickItem* grid = m_harness->item(QStringLiteral("tableGrid"));
    QVERIFY(grid);
    QVERIFY(m_harness->until([grid] { return grid->property("rows").toInt() >= 600; }, 20000));
    m_harness->settle(4);

    qreal row = 0;
    QMetaObject::invokeMethod(grid, "rowHeight", Q_RETURN_ARG(qreal, row), Q_ARG(int, 0));
    expectNotchAndPixels(grid, row + grid->property("rowSpacing").toReal(), "grid");
}

void TestPreviewScrolling::aNotchMovesTheSearchResultsByThreeOfTheirRows()
{
    // Not a preview, and the fault the previews had: the results were left to the
    // default Flickable, so a wheel that reports a notch in pieces barely moved
    // them. Found scrolling the answers to a text: search. See MOLE-488.
    start();
    const int row = m_harness->app()->openFeatureTab(QStringLiteral("mole.livesearch"));
    auto* search = qobject_cast<LiveSearchController*>(m_harness->app()->tabs()->controllerAt(row));
    QVERIFY(search);
    FileEntryList found;
    for (int i = 0; i < 300; ++i) {
        FileEntry entry;
        entry.name = QStringLiteral("shot-%1.png").arg(i, 3, 10, QLatin1Char('0'));
        entry.uri = VfsUri::fromString(QStringLiteral("file:///shots")).child(entry.name);
        entry.size = 1000 + i;
        entry.modified = QDateTime::fromSecsSinceEpoch(1700000000 + i);
        found.append(entry);
    }
    search->results()->setEntries(found);
    m_harness->settle(4);

    QQuickItem* list = m_harness->item(QStringLiteral("searchResults"));
    QVERIFY(list);
    QVERIFY(m_harness->until([list] { return list->property("count").toInt() == 300; }));
    m_harness->settle(4);
    expectNotchAndPixels(list, 34, "search results");
}

void TestPreviewScrolling::openCrowdedFolder(int count)
{
    for (int i = 0; i < count; ++i)
        QVERIFY(m_harness->writeFile(QStringLiteral("crowded/file-%1.txt").arg(i, 4, 10, QLatin1Char('0'))));
    auto* browser = qobject_cast<BrowserController*>(m_harness->app()->tabs()->currentController());
    QVERIFY(browser);
    browser->activePane()->navigateTo(m_harness->fixtureUri() + QStringLiteral("/crowded"));
    QVERIFY(m_harness->until([browser, count] { return browser->activePane()->files()->rowCount() == count; }));
    m_harness->settle(4);
}

QQuickItem* TestPreviewScrolling::shown(const QString& objectName) const
{
    for (QQuickItem* candidate : m_harness->items(objectName)) {
        if (candidate->isVisible())
            return candidate;
    }
    return nullptr;
}

// The views below are not previews, and had the previews' fault until the handler
// became every view's: a notch reported in pieces moved them next to nothing. See
// MOLE-491.
void TestPreviewScrolling::aNotchMovesAFolderListingByThreeOfItsRows()
{
    start();
    openCrowdedFolder(300);
    QQuickItem* list = shown(QStringLiteral("fileList"));
    QVERIFY(list);
    expectNotchAndPixels(list, m_harness->app()->property("listRowHeight").toReal(), "folder listing");
}

void TestPreviewScrolling::aNotchMovesTheGalleryByOneRowOfTiles()
{
    start();
    openCrowdedFolder(300);
    auto* browser = qobject_cast<BrowserController*>(m_harness->app()->tabs()->currentController());
    QVERIFY(browser);
    browser->setViewMode(BrowserController::ViewMode::Grid);
    m_harness->settle(4);
    QQuickItem* grid = shown(QStringLiteral("fileGrid"));
    QVERIFY(grid);
    // A notch is three lines of a third of a row: one row of tiles.
    expectNotchAndPixels(grid, grid->property("cellHeight").toReal() / 3, "gallery");
}

void TestPreviewScrolling::aNotchMovesTheSearchCriteriaByThreeLinesOfText()
{
    // A short window, so the criteria behind More are taller than their panel.
    // Shorter since MOLE-501 took the index note and an empty details row out.
    start(460);
    m_harness->app()->openFeatureTab(QStringLiteral("mole.livesearch"));
    m_harness->settle(4);
    QQuickItem* toggle = shown(QStringLiteral("advancedToggle"));
    QVERIFY(toggle);
    QVERIFY(m_harness->clickOn(toggle));
    QVERIFY(m_harness->until([this] { return shown(QStringLiteral("advancedArea")) != nullptr; }));
    m_harness->settle(4);
    expectNotchAndPixels(shown(QStringLiteral("advancedArea")), applicationLine(), "search criteria");
}

void TestPreviewScrolling::shiftTurnsTheWheelSideways()
{
    // An unwrapped source file and a picture at 1:1 are the two things that are
    // wider than the frame, and most mice have one wheel.
    start();
    QByteArray text;
    for (int line = 0; line < 400; ++line)
        text += QByteArray(600, 'x') + "\n";
    QVERIFY(m_harness->writeFile(QStringLiteral("wide.txt"), text));
    QVERIFY(preview(QStringLiteral("wide.txt")));

    QQuickItem* body = m_harness->item(QStringLiteral("previewText"));
    QVERIFY(body);
    QVERIFY(m_harness->until([body] { return body->property("text").toString().size() > 1000; }));
    QQuickItem* scroll = m_harness->item(QStringLiteral("previewScroll"));
    QVERIFY(scroll);
    m_harness->settle(4);
    const qreal line = QFontMetricsF(body->property("font").value<QFont>()).lineSpacing();

    const Moved shifted = turn(scroll, QPoint(0, -120), {}, Qt::ShiftModifier);
    QVERIFY(toThePixel(shifted.x, notch(line)));
    QCOMPARE(shifted.y, 0.0);

    // A wheel that turns sideways by itself is followed the same way.
    const Moved tilted = turn(scroll, QPoint(-120, 0));
    QVERIFY(toThePixel(tilted.x, notch(line)));
    QCOMPARE(tilted.y, 0.0);

    // And a touchpad stroked sideways, exactly.
    QCOMPARE(turn(scroll, QPoint(-40 * 8, 0), QPoint(-40, 0)).x, 40.0);
}

void TestPreviewScrolling::theWheelStopsAtTheEnd()
{
    start();
    QByteArray text;
    for (int line = 1; line <= 300; ++line)
        text += "line " + QByteArray::number(line) + "\n";
    QVERIFY(m_harness->writeFile(QStringLiteral("short.log"), text));
    QVERIFY(preview(QStringLiteral("short.log")));

    QQuickItem* body = m_harness->item(QStringLiteral("previewText"));
    QVERIFY(body);
    QVERIFY(m_harness->until([body] { return body->property("text").toString().size() > 1000; }));
    QQuickItem* scroll = m_harness->item(QStringLiteral("previewScroll"));
    QQuickItem* view = flickableOf(scroll);
    QVERIFY(view);
    m_harness->settle(4);

    // Up at the top goes nowhere.
    QCOMPARE(turn(scroll, QPoint(0, 120)).y, 0.0);
    QCOMPARE(view->property("contentY").toReal(), view->property("originY").toReal());

    // A turn far past the end lands on the end and not beyond it.
    turn(scroll, QPoint(0, -120 * 1000));
    const qreal end = view->property("originY").toReal() + view->property("contentHeight").toReal()
        + view->property("bottomMargin").toReal() - view->height();
    QCOMPARE(view->property("contentY").toReal(), end);
    QCOMPARE(turn(scroll, QPoint(0, -120)).y, 0.0);
}

/// The body is a TextArea, and a TextArea that says nothing about its background
/// gets the style's: an outline in the accent colour while it holds the keyboard,
/// which in a preview is nearly always. On a file with no margins it ran over the
/// first column and through the first line. See MOLE-557.
void TestPreviewScrolling::theBodyDrawsNoFieldAroundTheFile_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<int>("lines");
    QTest::newRow("a text file") << QStringLiteral("notes.txt") << 20;
    QTest::newRow("a source file") << QStringLiteral("main.cpp") << 20;
    QTest::newRow("a log longer than a window of it") << QStringLiteral("big.log") << 200000;
    QTest::newRow("a rendered page") << QStringLiteral("page.md") << 20;
}

void TestPreviewScrolling::theBodyDrawsNoFieldAroundTheFile()
{
    QFETCH(QString, name);
    QFETCH(int, lines);
    start();
    QByteArray text;
    for (int line = 1; line <= lines; ++line)
        text += "line " + QByteArray::number(line) + " of a file\n";
    QVERIFY(m_harness->writeFile(name, text));
    QVERIFY(preview(name));

    QQuickItem* body = m_harness->item(QStringLiteral("previewText"));
    QVERIFY(body);
    QVERIFY(m_harness->until([body] { return !body->property("text").toString().isEmpty(); }));
    // Focused is the state it was drawn in; unfocused it was the same outline,
    // thinner.
    body->forceActiveFocus();
    QVERIFY(m_harness->until([body] { return body->hasActiveFocus(); }));
    QVERIFY2(!body->property("background").value<QQuickItem*>(),
        "the text of a file is drawn inside a text field's outline");
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Mole"));
    app.setApplicationName(QStringLiteral("mole-tests"));
    mole::registerCoreMetaTypes();

    TestPreviewScrolling testObject;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_PreviewScrolling.moc"
