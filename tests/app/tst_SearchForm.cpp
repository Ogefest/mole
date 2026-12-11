#include "plugins/builtin/SearchFeatures.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/FileLauncher.h"
#include "core/index/IndexDatabase.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"

#include "core/CoreMetaTypes.h"

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <functional>

using namespace mole;
using namespace mole::test;

/// Where the search form's criteria actually land on the screen.
///
/// `LiveSearchView` laid its criteria out in two `GridLayout`s and neither one's
/// rows added up. A `GridLayout` fills cells in order and wraps at `columns`, so a
/// row that uses one cell fewer than the grid has does not leave a gap at the end --
/// it pulls the next item up into it, and everything after that is out by one.
/// Because the deficit accumulated, six labels in the More panel each ended up on a
/// different row from the field they name, and `Extension` in the basic form began a
/// row on its own.
///
/// Asserted by comparing positions rather than by looking, which is the only kind of
/// claim that survives a font change -- and by comparing a label against *its own*
/// field, because "the form looks wrong" is not something a test can hold.
/// See MOLE-270.
class TestSearchForm : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void everyLabelIsOnTheSameRowAsItsField_data();
    void everyLabelIsOnTheSameRowAsItsField();
    void everyCriterionIsReachable_data();
    void everyCriterionIsReachable();
    void theTabOpensWithTheKeyboardInTheLine();
    void typingOnTheLineMovesTheFields();
    void changingAFieldWritesTheLine();
    void scopeIsSaidOnTheLineAsWellAsInTheForm();
    void theCriteriaStandUpOutsideTheSearchView();
    void theResultsAreSortedByClickingTheirHeaders();
    void aResultOpensTheWayARowInAPaneDoes();
    void theResultsKeepTheirRoomWithMoreOpen();
    void aSnippetIsMarkedAndStaysInItsRow();
    void theWaysTheWordsMatchedAreChipsThatNarrow();
    void theAnswerIsNarrowedByKindDateAndSize();
    void theHeaderIsOneRowUnderTheLine();
    void theFormsFieldsAreCompactAndSpacedApart();
    void wordsHaveOneBoxAndASwitchToLookInsideFiles();
    void aNewAnswerStartsAtItsTop();
    void theFormDoesNotTalkAboutIndexesItCannotDescribe();

private:
    LiveSearchController* openSearch();
    /// Every visible item whose `text` is exactly this.
    QList<QQuickItem*> labelsSaying(const QString& text) const;
    QQuickItem* shown(const QString& objectName) const;
    static void collect(QQuickItem* root, const QString& text, QList<QQuickItem*>& into);
    /// The item's top and bottom in scene coordinates.
    static QPair<qreal, qreal> band(QQuickItem* item);

    std::unique_ptr<QmlAppHarness> m_harness;
};

void TestSearchForm::init()
{
    m_harness = std::make_unique<QmlAppHarness>();
    QString error;
    QVERIFY2(m_harness->start({}, &error), qPrintable(error));
}

void TestSearchForm::cleanup()
{
    m_harness.reset();
}

LiveSearchController* TestSearchForm::openSearch()
{
    const int row = m_harness->app()->openFeatureTab(QStringLiteral("mole.livesearch"));
    return row < 0 ? nullptr
                   : qobject_cast<LiveSearchController*>(m_harness->app()->tabs()->controllerAt(row));
}

void TestSearchForm::collect(QQuickItem* root, const QString& text, QList<QQuickItem*>& into)
{
    if (!root)
        return;
    if (root->isVisible() && root->property("text").toString() == text)
        into.append(root);
    const QList<QQuickItem*> children = root->childItems();
    for (QQuickItem* child : children)
        collect(child, text, into);
}

QList<QQuickItem*> TestSearchForm::labelsSaying(const QString& text) const
{
    QList<QQuickItem*> found;
    collect(m_harness->window()->contentItem(), text, found);
    return found;
}

QQuickItem* TestSearchForm::shown(const QString& objectName) const
{
    for (QQuickItem* candidate : m_harness->items(objectName)) {
        if (candidate->isVisible())
            return candidate;
    }
    return nullptr;
}

QPair<qreal, qreal> TestSearchForm::band(QQuickItem* item)
{
    const qreal top = item->mapToScene(QPointF(0, 0)).y();
    return { top, top + item->height() };
}

void TestSearchForm::everyCriterionIsReachable_data()
{
    QTest::addColumn<bool>("withContent");
    QTest::addColumn<bool>("everywhere");

    // The same three states the layout test covers with More open. Which rows are
    // visible changes the panel's height, and its height is the whole question.
    QTest::newRow("More open") << false << false;
    QTest::newRow("More open, searching contents") << true << false;
    QTest::newRow("More open, everywhere indexed") << false << true;
}

void TestSearchForm::everyCriterionIsReachable()
{
    QFETCH(bool, withContent);
    QFETCH(bool, everywhere);

    // There are eleven rows behind More since the name fields joined them, and in
    // a 900-tall window the last of them used to sit *under the task strip*:
    // measured, the grid reached y=880 and y=899 against a strip starting at 860.
    // Nothing in this view scrolled, so the size range and the "Use the index"
    // toggle could not be clicked at all. See MOLE-272.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    search->setEverywhere(everywhere);
    if (withContent)
        search->setContentText(QStringLiteral("something"));
    m_harness->settle(4);

    QQuickItem* toggle = shown(QStringLiteral("advancedToggle"));
    QVERIFY(toggle);
    QVERIFY(m_harness->clickOn(toggle));
    QVERIFY(m_harness->until([this] { return shown(QStringLiteral("searchQueryField")) != nullptr; }));
    m_harness->settle(4);

    QQuickItem* grid = shown(QStringLiteral("advancedCriteria"));
    QVERIFY(grid);
    QQuickItem* strip = shown(QStringLiteral("taskStrip"));
    QVERIFY2(strip, "the strip is what the criteria used to disappear behind");

    // Measured on whatever holds the criteria, so taking the scroll area away
    // fails this with the geometry rather than with a missing object name.
    QQuickItem* area = shown(QStringLiteral("advancedArea"));
    const auto [areaTop, areaBottom] = band(area ? area : grid);
    const auto [stripTop, stripBottom] = band(strip);
    QVERIFY2(areaBottom <= stripTop,
        qPrintable(QStringLiteral("the criteria reach y=%1 and the task strip starts at y=%2, so %3 px of "
                                  "them cannot be clicked")
                       .arg(areaBottom)
                       .arg(stripTop)
                       .arg(areaBottom - stripTop)));

    // And what does not fit is reachable rather than gone. Scrolled to the end,
    // the last criterion has to be inside the viewport -- which is the claim, and
    // is not the same as it having a position somewhere.
    QVERIFY2(area,
        "and they have to be in something that scrolls, or the panel is "
        "only above the strip until somebody adds a criterion");
    const qreal content = area->property("contentHeight").toReal();
    if (content > area->height()) {
        auto* flickable = area->property("contentItem").value<QQuickItem*>();
        QVERIFY(flickable);
        QVERIFY(flickable->setProperty("contentY", content - area->height()));
        m_harness->settle(4);

        QQuickItem* last = shown(QStringLiteral("hiddenToggle"));
        QVERIFY(last);
        const auto [lastTop, lastBottom] = band(last);
        QVERIFY2(lastTop >= areaTop && lastBottom <= areaBottom + 1,
            qPrintable(QStringLiteral("scrolled to the end, the size field is at %1..%2 and the panel is "
                                      "%3..%4")
                           .arg(lastTop)
                           .arg(lastBottom)
                           .arg(areaTop)
                           .arg(areaBottom)));
    }
}

void TestSearchForm::theTabOpensWithTheKeyboardInTheLine()
{
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(6);

    QQuickItem* line = shown(QStringLiteral("queryLineField"));
    QVERIFY2(line, "the line is what the basic view is");
    QVERIFY2(line->hasActiveFocus(),
        "a tab opened with a key has the keyboard in the box it exists for -- and once the form moved "
        "behind More, focusing a field in there would have put it nowhere at all");
}

void TestSearchForm::typingOnTheLineMovesTheFields()
{
    // Typed through the window rather than pushed in through setQueryLine(),
    // because what was broken was exactly the part in between: the widget bound to
    // `controller.queryLine` and assigned to it on every keystroke while no
    // Q_PROPERTY of that name existed, so the read gave undefined and the write
    // went nowhere. Every existing test of the line called the setter in C++ and
    // so could not see it. See ADR-0067.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(6);

    QQuickItem* line = shown(QStringLiteral("queryLineField"));
    QVERIFY(line);
    QVERIFY(line->hasActiveFocus());

    m_harness->type(QStringLiteral("report ext:pdf"));
    QVERIFY(m_harness->until([search] { return search->extension() == QStringLiteral("pdf"); }));
    QCOMPARE(search->queryText(), QStringLiteral("report"));
    // And the line's own widget holds what was typed, which is the half of the
    // round trip a controller assertion cannot see.
    QCOMPARE(line->property("text").toString(), QStringLiteral("report ext:pdf"));
}

void TestSearchForm::changingAFieldWritesTheLine()
{
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(6);

    search->setExtension(QStringLiteral("png"));
    m_harness->settle(4);

    QQuickItem* line = shown(QStringLiteral("queryLineField"));
    QVERIFY(line);
    QVERIFY2(line->property("text").toString().contains(QStringLiteral("ext:png")),
        qPrintable(QStringLiteral("the line does not say what the field says: %1")
                       .arg(line->property("text").toString())));
}

void TestSearchForm::scopeIsSaidOnTheLineAsWellAsInTheForm()
{
    // Scope used to be reachable only from the picker in front of More. It is a
    // word now, so both directions have to hold. See ADR-0067.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(6);

    QQuickItem* line = shown(QStringLiteral("queryLineField"));
    QVERIFY(line);
    m_harness->type(QStringLiteral("everywhere:yes"));
    QVERIFY(m_harness->until([search] { return search->everywhere(); }));

    // What the basic view says it is aimed at follows.
    QQuickItem* scope = shown(QStringLiteral("searchScopeText"));
    QVERIFY(scope);
    QVERIFY2(scope->property("text").toString().contains(QStringLiteral("everywhere indexed")),
        qPrintable(scope->property("text").toString()));

    // And back: cleared from the picker's side, the line loses the word.
    search->setEverywhere(false);
    m_harness->settle(4);
    QVERIFY2(!line->property("text").toString().contains(QStringLiteral("everywhere")),
        qPrintable(QStringLiteral("the line still claims a scope the form has dropped: %1")
                       .arg(line->property("text").toString())));
}

void TestSearchForm::everyLabelIsOnTheSameRowAsItsField_data()
{
    QTest::addColumn<bool>("advanced");
    QTest::addColumn<bool>("withContent");
    QTest::addColumn<bool>("everywhere");

    // The conditional rows change which cells are filled, so the claim has to hold
    // with them visible and not: `contentCost` appears once there is text to search
    // for, and `useIndexToggle` disappears when the scope is everywhere indexed.
    QTest::newRow("basic form only") << false << false << false;
    QTest::newRow("More open") << true << false << false;
    QTest::newRow("More open, searching contents") << true << true << false;
    QTest::newRow("More open, everywhere indexed") << true << false << true;
}

void TestSearchForm::everyLabelIsOnTheSameRowAsItsField()
{
    QFETCH(bool, advanced);
    QFETCH(bool, withContent);
    QFETCH(bool, everywhere);

    LiveSearchController* search = openSearch();
    QVERIFY(search);
    search->setEverywhere(everywhere);
    if (withContent)
        search->setContentText(QStringLiteral("something"));
    m_harness->settle(4);

    if (advanced) {
        QQuickItem* toggle = shown(QStringLiteral("advancedToggle"));
        QVERIFY(toggle);
        QVERIFY(m_harness->clickOn(toggle));
        QVERIFY(m_harness->until([this] { return shown(QStringLiteral("searchQueryField")) != nullptr; }));
    }
    m_harness->settle(4);

    // Label, and the field it names. Written out rather than derived: which field a
    // label belongs to is the one thing the layout cannot tell us, and it is exactly
    // what was wrong.
    //
    // All of them are behind More since ADR-0067: the basic view has one box that
    // takes a query, and the three that used to sit in front of it -- the scope
    // picker, Name contains and Extension -- moved in here with the rest.
    QList<QPair<QString, QString>> pairs;
    if (advanced) {
        pairs.append({ QStringLiteral("Search in"),
            everywhere ? QStringLiteral("searchVolume") : QStringLiteral("searchRootField") });
        pairs.append({ QStringLiteral("Words"), QStringLiteral("searchQueryField") });
        pairs.append({ QStringLiteral("Extension"), QStringLiteral("extensionField") });
        pairs.append({ QStringLiteral("Path has"), QStringLiteral("pathField") });
        pairs.append({ QStringLiteral("Skip folders"), QStringLiteral("excludedField") });
        // "Show" and "File details" since MOLE-498: the row called Shape held five
        // unrelated switches, and It says was File details everywhere else.
        pairs.append({ QStringLiteral("Show"), QStringLiteral("kindMode") });
        // Only where something was recorded with details to search by. See MOLE-501.
        if (search->metadataAvailable())
            pairs.append({ QStringLiteral("File details"), QStringLiteral("factCriteria") });
    }

    QStringList apart;
    for (const auto& [labelText, fieldName] : pairs) {
        QQuickItem* field = shown(fieldName);
        QVERIFY2(field, qPrintable(QStringLiteral("no visible %1").arg(fieldName)));
        const QList<QQuickItem*> labels = labelsSaying(labelText);
        QVERIFY2(!labels.isEmpty(), qPrintable(QStringLiteral("no label says \"%1\"").arg(labelText)));

        // Overlapping vertically is the claim -- a label and its field are on one row
        // when their bands meet. Not equal tops: a label is shorter than a text field
        // and sits centred in the row.
        const auto [fieldTop, fieldBottom] = band(field);
        bool together = false;
        qreal nearest = -1;
        for (QQuickItem* label : labels) {
            const auto [labelTop, labelBottom] = band(label);
            if (labelTop < fieldBottom && labelBottom > fieldTop) {
                together = true;
                break;
            }
            nearest = labelTop;
        }
        if (!together) {
            apart.append(QStringLiteral("\"%1\" at y=%2 but %3 at y=%4..%5")
                             .arg(labelText)
                             .arg(nearest)
                             .arg(fieldName)
                             .arg(fieldTop)
                             .arg(fieldBottom));
        }
    }

    if (!advanced) {
        // Nothing to pair up, and that is the assertion: the basic view holds the
        // line, what it is aimed at, and no other box that takes a query.
        QVERIFY(pairs.isEmpty());
        QVERIFY2(shown(QStringLiteral("queryLineField")), "the line is the basic view");
        QVERIFY2(shown(QStringLiteral("searchScopeText")), "and it says where it is aimed");
        for (const char* hidden : { "searchQueryField", "extensionField", "nameMode", "searchScope" }) {
            QVERIFY2(!shown(QString::fromLatin1(hidden)),
                qPrintable(QStringLiteral("%1 is still in front of More").arg(QString::fromLatin1(hidden))));
        }
        return;
    }

    // Kind, date and size are chips over the answer since MOLE-494, and the search
    // view's More does not ask them first.
    if (advanced) {
        for (const char* gone : { "typeClasses", "modifiedFromField", "modifiedToField", "minSizeField", "maxSizeField" }) {
            QVERIFY2(!shown(QString::fromLatin1(gone)),
                qPrintable(QStringLiteral("%1 is still in More").arg(QString::fromLatin1(gone))));
        }
    }

    // And a switch sits with the thing it changes: whole words with the words, this
    // folder only with where the search is aimed. See MOLE-498.
    const auto sameRow = [this](const char* one, const char* other) {
        QQuickItem* a = shown(QString::fromLatin1(one));
        QQuickItem* b = shown(QString::fromLatin1(other));
        if (!a || !b)
            return false;
        const auto [aTop, aBottom] = band(a);
        const auto [bTop, bBottom] = band(b);
        return aTop < bBottom && aBottom > bTop;
    };
    QVERIFY2(sameRow("wholeWordToggle", "searchInsideToggle"), "whole words is not with the words");
    if (!everywhere)
        QVERIFY2(
            sameRow("thisFolderOnlyToggle", "searchRootField"), "this folder only is not with the folder");
    QVERIFY2(
        labelsSaying(QStringLiteral("Shape")).isEmpty() && labelsSaying(QStringLiteral("It says")).isEmpty(),
        "a row still has its old name");

    QVERIFY2(apart.isEmpty(),
        qPrintable(QStringLiteral("%1 of %2 labels are on a different row from their field:\n  %3")
                       .arg(apart.size())
                       .arg(pairs.size())
                       .arg(apart.join(QStringLiteral("\n  ")))));
}

void TestSearchForm::theCriteriaStandUpOutsideTheSearchView()
{
    // **The assertion that the extraction was one.** `ui/SearchCriteria.qml` was
    // three hundred and sixty-five lines inside LiveSearchView.qml until MOLE-168,
    // and a chain's filter step asks the same questions of the same controller. Two
    // copies of thirty-five fields would have disagreed inside a week, so there is
    // one file with two hosts -- and the only way to know it is a component rather
    // than markup that happens to compile is to build it somewhere else.
    //
    // Here that somewhere is a bare QQmlComponent with nothing around it. The chain
    // editor is MOLE-172's and will be the second host in the application; this is
    // what says the component is ready for it, and what will fail if somebody
    // reaches back into the search view from inside it.
    LiveSearchController* controller = openSearch();
    QVERIFY(controller);
    m_harness->settle(3);

    QQmlEngine* engine = qmlEngine(m_harness->item(QStringLiteral("advancedCriteria")));
    QVERIFY2(engine, "the search view's criteria are not in an engine, so nothing can host them");

    QQmlComponent component(engine, QUrl(QStringLiteral("qrc:/qt/qml/Mole/ui/SearchCriteria.qml")));
    QVERIFY2(!component.isError(), qPrintable(component.errorString()));

    // The one thing it declares it needs. A `required property` is what makes that a
    // compile-time fact rather than a convention: leave it out and creation fails.
    std::unique_ptr<QObject> alone(component.createWithInitialProperties(
        { { QStringLiteral("controller"), QVariant::fromValue(static_cast<QObject*>(controller)) } }));
    QVERIFY2(alone, qPrintable(component.errorString()));

    auto* asItem = qobject_cast<QQuickItem*>(alone.get());
    QVERIFY2(asItem, "the criteria are not an item, so nothing can lay them out");
    QCOMPARE(asItem->objectName(), QStringLiteral("advancedCriteria"));

    // And its fields are there, bound to the controller it was handed rather than to
    // whatever the search view had: writing one changes the controller's own idea of
    // the query, which is the whole point of hosting it twice.
    QQuickItem* extension = QmlAppHarness::itemIn(asItem, QStringLiteral("extensionField"));
    QVERIFY2(extension, "the extension criterion is missing from the component");
    QVERIFY(extension->setProperty("text", QStringLiteral("csv")));
    QTRY_COMPARE(controller->property("extension").toString(), QStringLiteral("csv"));
}

namespace {

FileEntry resultEntry(const QString& name, qint64 size, qint64 modifiedSecs)
{
    FileEntry entry;
    entry.name = name;
    entry.uri = VfsUri::fromString(QStringLiteral("file:///found")).child(name);
    entry.size = size;
    entry.modified = QDateTime::fromSecsSinceEpoch(modifiedSecs);
    return entry;
}

QStringList namesOf(const FileListModel* model)
{
    QStringList out;
    for (int row = 0; row < model->rowCount(); ++row)
        out.append(model->nameAt(row));
    return out;
}

} // namespace

void TestSearchForm::theResultsAreSortedByClickingTheirHeaders()
{
    // The results could only ever be read in one order: the model could sort, and
    // nothing on the screen asked it to. And once a column sort left a `shows:`
    // ranking, the ranking was gone. See MOLE-485.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    FileListModel* results = search->results();
    const FileEntryList entries { resultEntry(QStringLiteral("beach.jpg"), 3000, 1000),
        resultEntry(QStringLiteral("alps.jpg"), 9000, 3000), resultEntry(QStringLiteral("city.jpg"), 100, 2000) };
    results->setEntries(entries);
    m_harness->settle(4);

    QVERIFY2(shown(QStringLiteral("resultSortHeader")), "the results have no header to sort them by");
    QVERIFY2(!shown(QStringLiteral("sortByRelevance")), "there is no ranking, so nothing to be relevant to");
    QCOMPARE(namesOf(results), (QStringList { "alps.jpg", "beach.jpg", "city.jpg" }));
    QVERIFY2(!labelsSaying(results->data(results->index(0, 0), FileListModel::ModifiedTextRole).toString()).isEmpty(),
        "a row has to show the date it can be sorted by");

    QVERIFY(m_harness->clickOn(shown(QStringLiteral("sortBySize"))));
    QTRY_COMPARE(namesOf(results), (QStringList { "alps.jpg", "beach.jpg", "city.jpg" }));
    QCOMPARE(results->sortColumn(), QStringLiteral("size"));
    QVERIFY2(results->sortDescending(), "a size column starts with the biggest");
    QVERIFY(!labelsSaying(QStringLiteral("Size  \u25BC")).isEmpty());

    QVERIFY(m_harness->clickOn(shown(QStringLiteral("sortBySize"))));
    QTRY_COMPARE(namesOf(results), (QStringList { "city.jpg", "beach.jpg", "alps.jpg" }));
    QVERIFY(!labelsSaying(QStringLiteral("Size  \u25B2")).isEmpty());

    QVERIFY(m_harness->clickOn(shown(QStringLiteral("sortByModified"))));
    QTRY_COMPARE(namesOf(results), (QStringList { "alps.jpg", "city.jpg", "beach.jpg" }));

    // A ranked answer offers its own order back after a column was chosen.
    QHash<QString, int> ranking;
    ranking.insert(entries.at(2).uri.toString(), 0);
    ranking.insert(entries.at(0).uri.toString(), 1);
    ranking.insert(entries.at(1).uri.toString(), 2);
    results->setRanking(ranking);
    m_harness->settle(2);
    QCOMPARE(namesOf(results), (QStringList { "city.jpg", "beach.jpg", "alps.jpg" }));
    QQuickItem* relevance = shown(QStringLiteral("sortByRelevance"));
    QVERIFY2(relevance, "a ranked answer has to offer its ranking as an order");

    QVERIFY(m_harness->clickOn(shown(QStringLiteral("sortByName"))));
    QTRY_COMPARE(namesOf(results), (QStringList { "alps.jpg", "beach.jpg", "city.jpg" }));
    QVERIFY(m_harness->clickOn(shown(QStringLiteral("sortByRelevance"))));
    QTRY_COMPARE(namesOf(results), (QStringList { "city.jpg", "beach.jpg", "alps.jpg" }));
    QCOMPARE(results->sortColumn(), QStringLiteral("relevance"));

    // A new search is a new answer: its ranking, or the lack of one, is its own.
    results->clear();
    results->setEntries(entries);
    m_harness->settle(2);
    QVERIFY(!shown(QStringLiteral("sortByRelevance")));
}

void TestSearchForm::aResultOpensTheWayARowInAPaneDoes()
{
    // Double-clicking a result used to open a browser tab on its folder, with the
    // cursor on it, and Enter did the same. Somebody who double-clicks a file
    // expects the file, the way a pane opens it. Showing where it is stays one
    // button and Ctrl+Enter away. See MOLE-489.
    QVERIFY(m_harness->writeFile(QStringLiteral("shots/receipt.png"), QByteArray("not really a png")));
    QStringList opened;
    m_harness->app()->launcher()->setOpenHook([&opened](const QString& path) {
        opened.append(path);
        return true;
    });

    LiveSearchController* search = openSearch();
    QVERIFY(search);
    FileEntry entry;
    entry.name = QStringLiteral("receipt.png");
    entry.uri = VfsUri::fromString(m_harness->fixtureUri() + QStringLiteral("/shots/receipt.png"));
    entry.size = 16;
    entry.modified = QDateTime::fromSecsSinceEpoch(1700000000);
    search->results()->setEntries({ entry });
    m_harness->settle(4);
    const int tabs = m_harness->app()->tabs()->rowCount();

    const QList<QQuickItem*> named = labelsSaying(QStringLiteral("receipt.png"));
    QVERIFY2(!named.isEmpty(), "the result is not on screen");
    m_harness->doubleClick(m_harness->centreOf(named.first()));
    QVERIFY2(m_harness->until([&opened] { return !opened.isEmpty(); }, 5000),
        "a double-click on a file result has to open the file");
    QCOMPARE(opened.first(), m_harness->fixturePath() + QStringLiteral("/shots/receipt.png"));
    m_harness->settle(2);
    QCOMPARE(m_harness->app()->tabs()->rowCount(), tabs);

    // Enter is the keyboard's double-click.
    QQuickItem* list = shown(QStringLiteral("searchResults"));
    QVERIFY(list);
    list->forceActiveFocus();
    opened.clear();
    m_harness->key(Qt::Key_Return);
    QVERIFY2(m_harness->until([&opened] { return opened.size() == 1; }, 5000), "Enter has to open it too");
    QCOMPARE(m_harness->app()->tabs()->rowCount(), tabs);

    // And Ctrl+Enter is "show me where it is".
    m_harness->key(Qt::Key_Return, Qt::ControlModifier);
    QVERIFY2(m_harness->until([this, tabs] { return m_harness->app()->tabs()->rowCount() == tabs + 1; }, 5000),
        "Ctrl+Enter has to show the result in its folder");
    QCOMPARE(opened.size(), 1);
}

void TestSearchForm::theResultsKeepTheirRoomWithMoreOpen()
{
    // With More open the panel and the results both filled the height, and the
    // panel's share was its whole content -- so the answers got a strip and had to
    // be read with the criteria folded away. See MOLE-490.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(4);
    QVERIFY(m_harness->clickOn(shown(QStringLiteral("advancedToggle"))));
    QVERIFY(m_harness->until([this] { return shown(QStringLiteral("advancedArea")) != nullptr; }));
    m_harness->settle(4);
    QQuickItem* area = shown(QStringLiteral("advancedArea"));
    const qreal before = area->height();

    FileEntryList found;
    for (int i = 0; i < 50; ++i)
        found.append(resultEntry(QStringLiteral("found-%1.txt").arg(i), 10 + i, 1000 + i));
    search->results()->setEntries(found);
    m_harness->settle(6);

    QQuickItem* list = shown(QStringLiteral("searchResults"));
    QVERIFY(list);
    // What is below the form the query is written in: the panel, and the answer.
    const qreal below = area->parentItem()->height() - area->y();
    // The results are their actions, their header and their rows.
    QQuickItem* answer = list->parentItem();
    qInfo("More open: panel %.0f px (was %.0f), results %.0f px (rows %.0f), of %.0f below the form",
        area->height(), before, answer->height(), list->height(), below);
    QVERIFY2(answer->height() >= below / 2,
        qPrintable(QStringLiteral("the results have %1 px of the %2 below the form").arg(answer->height()).arg(below)));
    QVERIFY(list->height() > area->height());

    // The panel is smaller and still all there: what does not fit scrolls.
    const qreal content = area->property("contentHeight").toReal();
    QVERIFY2(content > area->height(), "the criteria were not squeezed, so this case measures nothing");
    auto* flickable = area->property("contentItem").value<QQuickItem*>();
    QVERIFY(flickable);
    QVERIFY(flickable->setProperty("contentY", content - area->height()));
    m_harness->settle(4);
    QQuickItem* last = shown(QStringLiteral("hiddenToggle"));
    QVERIFY(last);
    const auto [areaTop, areaBottom] = band(area);
    const auto [lastTop, lastBottom] = band(last);
    QVERIFY(lastTop >= areaTop && lastBottom <= areaBottom + 1);

    // With nothing found, writing the criteria has the room back.
    search->results()->clear();
    m_harness->settle(6);
    QVERIFY2(area->height() >= before - 1, qPrintable(QStringLiteral("%1 against %2").arg(area->height()).arg(before)));
}

void TestSearchForm::aSnippetIsMarkedAndStaysInItsRow()
{
    // The words read from an image, under its row: they used to come with the
    // transcript's line breaks and in brackets, in the monospace face meant for a
    // line of a file -- three lines drawn over the neighbouring rows. See MOLE-492.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    const FileEntry shot = resultEntry(QStringLiteral("shot.png"), 100, 1000);
    search->results()->setEntries({ shot, resultEntry(QStringLiteral("other.png"), 100, 1000) });
    ContentMatch match;
    match.line = QString(IndexDatabase::kMatchOpen) + QStringLiteral("Kowalski") + QString(IndexDatabase::kMatchClose)
        + QStringLiteral(" <b>not markup</b> & more");
    search->results()->setContentMatch(shot.uri.toString(), match);
    m_harness->settle(4);

    QQuickItem* line = nullptr;
    for (QQuickItem* candidate : m_harness->items(QStringLiteral("matchLine"))) {
        if (candidate->isVisible())
            line = candidate;
    }
    QVERIFY2(line, "the snippet is not on screen");
    const QString text = line->property("text").toString();
    QVERIFY2(text.contains(QStringLiteral("Kowalski</font></b>")), qPrintable(text));
    QVERIFY2(!text.contains(IndexDatabase::kMatchOpen) && !text.contains(QLatin1Char('[')), qPrintable(text));
    // What the image said is text, not markup.
    QVERIFY2(text.contains(QStringLiteral("&lt;b&gt;not markup&lt;/b&gt; &amp; more")), qPrintable(text));
    QVERIFY2(line->property("font").value<QFont>().family() != m_harness->app()->monospaceFont(),
        "a snippet of an image is not a line of code");
}

void TestSearchForm::theWaysTheWordsMatchedAreChipsThatNarrow()
{
    // Plain words match in several ways, and the answer says which: a chip per
    // way above the rows, with its count, that switches those rows off -- and a
    // word on each row that did not match by its name. See MOLE-493.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    const FileEntry named = resultEntry(QStringLiteral("faktura.pdf"), 10, 1000);
    const FileEntry read = resultEntry(QStringLiteral("scan.png"), 20, 1000);
    const FileEntry alike = resultEntry(QStringLiteral("beach.jpg"), 30, 1000);
    search->results()->setEntries({ named, read, alike });
    search->results()->addMatchSources({ { named.uri.toString(), MatchedName },
        { read.uri.toString(), MatchedImageText }, { alike.uri.toString(), MatchedLooksLike } });
    m_harness->settle(4);

    QVERIFY2(shown(QStringLiteral("resultFacets")), "the answer has no strip to narrow it with");
    QQuickItem* textChip = shown(QStringLiteral("sourceChip2"));
    QVERIFY(textChip);
    QCOMPARE(textChip->property("count").toInt(), 1);
    QVERIFY(textChip->property("checked").toBool());
    QVERIFY2(!shown(QStringLiteral("sourceChip4")), "nothing matched by its details, so there is no chip for it");
    QVERIFY(!labelsSaying(QStringLiteral("text in image")).isEmpty());
    QVERIFY(!labelsSaying(QStringLiteral("looks like")).isEmpty());

    QVERIFY(m_harness->clickOn(textChip));
    QTRY_COMPARE(search->results()->rowCount(), 2);
    QVERIFY(!textChip->property("checked").toBool());
    QCOMPARE(textChip->property("count").toInt(), 1);
    QVERIFY(m_harness->clickOn(textChip));
    QTRY_COMPARE(search->results()->rowCount(), 3);
}

void TestSearchForm::theAnswerIsNarrowedByKindDateAndSize()
{
    // What More used to ask before searching -- is a, changed, size -- asked of the
    // answer: chips with counts, at once and without searching again. See MOLE-494.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    search->results()->setEntries({ resultEntry(QStringLiteral("holiday.jpg"), 3 * 1024 * 1024, now - 60),
        resultEntry(QStringLiteral("scan.jpg"), 200 * 1024 * 1024, now - 40 * 86400),
        resultEntry(QStringLiteral("notes.pdf"), 100, now - 3 * 86400),
        resultEntry(QStringLiteral("old.pdf"), 100, now - 900 * 86400) });
    m_harness->settle(4);

    QQuickItem* images = shown(QStringLiteral("kindChip_image"));
    QVERIFY2(images, "an answer with two kinds in it offers each");
    QCOMPARE(images->property("count").toInt(), 2);
    QVERIFY(m_harness->clickOn(images));
    QTRY_COMPARE(search->results()->rowCount(), 2);
    QVERIFY(images->property("checked").toBool());
    QVERIFY(m_harness->clickOn(images));
    QTRY_COMPARE(search->results()->rowCount(), 4);

    QQuickItem* week = shown(QStringLiteral("dateChip_7"));
    QVERIFY(week);
    QCOMPARE(week->property("count").toInt(), 2);
    QVERIFY(m_harness->clickOn(week));
    QTRY_COMPARE(search->results()->rowCount(), 2);
    QVERIFY(m_harness->clickOn(week));
    QTRY_COMPARE(search->results()->rowCount(), 4);

    QQuickItem* big = shown(QStringLiteral("sizeChip_1")); // over 100 MB
    QVERIFY(big);
    QVERIFY(m_harness->clickOn(big));
    QTRY_COMPARE(namesOf(search->results()), QStringList { QStringLiteral("scan.jpg") });
    QVERIFY2(!shown(QStringLiteral("sizeChip_2")), "a chip that would keep nothing is not offered");

    // The name filter sits with them and says how much is left.
    QQuickItem* narrow = shown(QStringLiteral("narrowResultsField"));
    QVERIFY(narrow);
    QVERIFY(!labelsSaying(QStringLiteral("1 of 4")).isEmpty());
}

void TestSearchForm::theHeaderIsOneRowUnderTheLine()
{
    // The line, then where it is aimed, then Search, then a row to narrow by, then
    // More: four rows before the first answer. Now one. See MOLE-494.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    search->results()->setEntries({ resultEntry(QStringLiteral("a.txt"), 1, 1000), resultEntry(QStringLiteral("b.jpg"), 1, 1000) });
    m_harness->settle(6);

    QQuickItem* line = shown(QStringLiteral("queryLineField"));
    QQuickItem* answer = shown(QStringLiteral("resultActions"));
    QVERIFY(line && answer);
    const qreal gap = band(answer).first - band(line).second;
    qInfo("from the line to the answer: %.0f px", gap);
    // 213 px before, measured in this window; 69 after.
    QVERIFY2(gap < 90, qPrintable(QStringLiteral("%1 px between the line and the answer").arg(gap)));

    // Where it is aimed is said on that row and changed from it.
    QQuickItem* scope = shown(QStringLiteral("searchScopeText"));
    QVERIFY(scope);
    const auto [scopeTop, scopeBottom] = band(scope);
    const auto [toggleTop, toggleBottom] = band(shown(QStringLiteral("advancedToggle")));
    QVERIFY2(scopeTop < toggleBottom && scopeBottom > toggleTop, "the scope, Search and More share a row");
    QVERIFY(m_harness->clickOn(scope));
    QQuickItem* everywhere = nullptr;
    QVERIFY(m_harness->until([this, &everywhere] {
        everywhere = shown(QStringLiteral("scopeEverywhere"));
        return everywhere != nullptr;
    }));
    QVERIFY(m_harness->clickOn(everywhere));
    QTRY_VERIFY(search->everywhere());
    QVERIFY2(scope->property("text").toString().contains(QStringLiteral("everywhere indexed")),
        qPrintable(scope->property("text").toString()));
}

void TestSearchForm::theFormsFieldsAreCompactAndSpacedApart()
{
    // Material's own field is 56 px tall with 16 px inside it, and the form set them
    // 6 px apart: a line of small text in a box four times its height, the boxes
    // touching. See MOLE-496.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    search->results()->setEntries({ resultEntry(QStringLiteral("a.txt"), 1, 1000) });
    m_harness->settle(4);
    QVERIFY(m_harness->clickOn(shown(QStringLiteral("advancedToggle"))));
    QVERIFY(m_harness->until([this] { return shown(QStringLiteral("advancedArea")) != nullptr; }));
    m_harness->settle(4);

    // Every field and picker the form shows, and the one over the results.
    QList<QQuickItem*> inputs;
    std::function<void(QQuickItem*)> gather = [&](QQuickItem* item) {
        if (!item || !item->isVisible())
            return;
        // By class, since the style's own parts are text inputs too: a field or a
        // picker is a control the form named.
        bool control = false;
        for (const QMetaObject* meta = item->metaObject(); meta; meta = meta->superClass()) {
            const QByteArray name = meta->className();
            control = control || name == "QQuickTextField" || name == "QQuickComboBox";
        }
        if (control && !item->objectName().isEmpty())
            inputs.append(item);
        for (QQuickItem* child : item->childItems())
            gather(child);
    };
    gather(shown(QStringLiteral("advancedCriteria")));
    inputs.append(shown(QStringLiteral("narrowResultsField")));
    QVERIFY(inputs.size() >= 8);
    for (QQuickItem* input : std::as_const(inputs)) {
        QVERIFY(input);
        QVERIFY2(input->height() <= 34 && input->height() >= 24,
            qPrintable(QStringLiteral("%1 is %2 px tall").arg(input->objectName()).arg(input->height())));
    }

    // Apart from each other, and from their labels.
    QQuickItem* words = shown(QStringLiteral("searchQueryField"));
    QQuickItem* extension = shown(QStringLiteral("extensionField"));
    QVERIFY(words && extension);
    const qreal between = band(extension).first - band(words).second;
    QVERIFY2(between >= 10, qPrintable(QStringLiteral("%1 px between two rows").arg(between)));
    const QList<QQuickItem*> wordsLabel = labelsSaying(QStringLiteral("Words"));
    QVERIFY(!wordsLabel.isEmpty());
    const qreal labelGap = words->mapToScene(QPointF(0, 0)).x()
        - wordsLabel.first()->mapToScene(QPointF(wordsLabel.first()->width(), 0)).x();
    QVERIFY2(labelGap >= 12, qPrintable(QStringLiteral("%1 px between a label and its field").arg(labelGap)));
}

void TestSearchForm::wordsHaveOneBoxAndASwitchToLookInsideFiles()
{
    // There were two boxes that took words, "Words" and "Text inside", and
    // nothing on screen said which opened every file. One box and a switch now.
    // See MOLE-497.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(4);
    QVERIFY(m_harness->clickOn(shown(QStringLiteral("advancedToggle"))));
    QVERIFY(m_harness->until([this] { return shown(QStringLiteral("searchInsideToggle")) != nullptr; }));
    QVERIFY2(
        m_harness->items(QStringLiteral("contentField")).isEmpty(), "a second box for words is still there");

    QQuickItem* inside = shown(QStringLiteral("searchInsideToggle"));
    QVERIFY(inside->property("enabled").toBool());
    QVERIFY(m_harness->clickOn(inside));
    QTRY_VERIFY(search->searchInside());
    search->setQueryText(QStringLiteral("invoice"));
    m_harness->settle(2);
    QVERIFY(shown(QStringLiteral("contentCost")));

    // Read as a name, the words are about the name, and the switch is not offered.
    search->setNamesOnly(true);
    m_harness->settle(2);
    QVERIFY(!inside->property("enabled").toBool());
    QVERIFY(!shown(QStringLiteral("contentCost")));
}

void TestSearchForm::aNewAnswerStartsAtItsTop()
{
    // Scrolled down one answer, the next was shown scrolled just as far: its first
    // rows, the best when it is ranked, were above the view. See MOLE-499.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    const auto answer = [](const QString& prefix) {
        FileEntryList rows;
        for (int i = 0; i < 80; ++i)
            rows.append(resultEntry(
                QStringLiteral("%1-%2.txt").arg(prefix).arg(i, 2, 10, QLatin1Char('0')), 10, 1000));
        return rows;
    };
    // Rows that show where they matched are taller than rows that do not, so the
    // first answer's rows are not all of one height -- as an answer from the words
    // on images is not.
    const FileEntryList first = answer(QStringLiteral("first"));
    search->results()->setEntries(first);
    for (qsizetype i = 0; i < first.size(); i += 2) {
        ContentMatch line;
        line.line = QStringLiteral("the words that matched");
        line.lineNumber = 1;
        search->results()->setContentMatch(first.at(i).uri.toString(), line);
    }
    // Found in more than one way, so the chips over the answer are shown -- and
    // they go when the answer is cleared and come back with the next one, which
    // moves the top of the list.
    QHash<QString, int> how;
    for (qsizetype i = 0; i < first.size(); ++i)
        how.insert(first.at(i).uri.toString(), i % 3 ? MatchedName : MatchedImageText);
    search->results()->addMatchSources(how);
    m_harness->settle(6);
    QQuickItem* list = shown(QStringLiteral("searchResults"));
    QVERIFY(list);
    QVERIFY2(shown(QStringLiteral("sourceChip2")), "the chips are not shown, so this measures nothing");
    const auto top = [list] { return list->property("originY").toReal(); };
    // The row drawn at the top of the view, which is the claim: "at the top" is
    // the answer's first row being the first one seen.
    const auto firstSeen = [list] {
        int row = -1;
        QMetaObject::invokeMethod(list, "indexAt", Q_RETURN_ARG(int, row), Q_ARG(qreal, 20),
            Q_ARG(qreal, list->property("contentY").toReal() + 2));
        return row;
    };
    const auto atEnd = [&] {
        list->setProperty("contentY", top() + list->property("contentHeight").toReal() - list->height());
        return list->property("contentY").toReal() > top() + 100;
    };
    // Down there, a row was chosen -- clicked, or reached with the keys -- and the
    // list has the keyboard.
    list->forceActiveFocus();
    list->setProperty("currentIndex", 70);
    QVERIFY(atEnd());
    m_harness->settle(2);

    // Rows a walk adds to the answer on screen leave the view where it is.
    const qreal scrolled = list->property("contentY").toReal();
    search->results()->mergeEntries({ resultEntry(QStringLiteral("zzz-late.txt"), 10, 1000) });
    m_harness->settle(4);
    QCOMPARE(list->property("contentY").toReal(), scrolled);

    // A new search clears the answer and fills it again -- from a walk, by adding
    // to the empty list batch by batch, which is the case that showed it.
    search->results()->clear();
    m_harness->settle(1);
    //
    // A walk does not find rows in the order they are listed: a later folder can
    // hold names that sort first, and they are inserted above what is on screen.
    // A ListView keeps the rows on screen where they are when that happens, so
    // the start of the answer ended up above the view.
    const FileEntryList second = answer(QStringLiteral("second"));
    for (qsizetype at = second.size() - 20; at >= 0; at -= 20) {
        search->results()->mergeEntries(second.mid(at, 20));
        m_harness->settle(1);
    }
    m_harness->settle(4);
    qInfo("after a walk: contentY %.0f originY %.0f first seen %d, row 0 %s",
        list->property("contentY").toReal(), top(), firstSeen(),
        qPrintable(search->results()->index(0, 0).data(FileListModel::NameRole).toString()));
    QVERIFY2(qAbs(list->property("contentY").toReal() - top()) < 1,
        qPrintable(QStringLiteral("the new answer is shown %1 px down")
                .arg(list->property("contentY").toReal() - top())));
    QCOMPARE(firstSeen(), 0);

    // An index answer arrives, and then its ranking reorders it: the row that was
    // first by name, and current, can land anywhere.
    search->results()->clear();
    const FileEntryList ranked = answer(QStringLiteral("ranked"));
    search->results()->setEntries(ranked);
    m_harness->settle(4);
    QHash<QString, int> order;
    for (qsizetype i = 0; i < ranked.size(); ++i)
        order.insert(ranked.at(i).uri.toString(), int(ranked.size() - 1 - i));
    search->results()->setRanking(order);
    m_harness->settle(6);
    QVERIFY2(qAbs(list->property("contentY").toReal() - top()) < 1,
        qPrintable(QStringLiteral("a ranked answer is shown %1 px down")
                .arg(list->property("contentY").toReal() - top())));

    // And narrowing it replaces it as a whole, so it starts at the top too.
    QVERIFY(atEnd());
    m_harness->settle(2);
    search->results()->setFilterText(QStringLiteral("second-1"));
    search->results()->setFilterText(QString());
    m_harness->settle(6);
    QVERIFY2(
        qAbs(list->property("contentY").toReal() - top()) < 1, "a narrowed answer is shown part way down");

    // And the whole way round: two real searches of a folder, one after the other.
    for (int i = 0; i < 80; ++i) {
        QVERIFY(m_harness->writeFile(QStringLiteral("many/alpha-%1.txt").arg(i, 2, 10, QLatin1Char('0'))));
        QVERIFY(m_harness->writeFile(QStringLiteral("many/beta-%1.txt").arg(i, 2, 10, QLatin1Char('0'))));
    }
    search->setRootUri(m_harness->fixtureUri() + QStringLiteral("/many"));
    search->setQueryLine(QStringLiteral("alpha"));
    search->start();
    QVERIFY(m_harness->until([search] { return !search->isRunning(); }, 10000));
    m_harness->settle(6);
    QCOMPARE(search->results()->rowCount(), 80);
    list->setProperty("currentIndex", 70);
    QVERIFY(atEnd());
    m_harness->settle(2);
    search->setQueryLine(QStringLiteral("beta"));
    search->start();
    QVERIFY(m_harness->until([search] { return !search->isRunning(); }, 10000));
    m_harness->settle(6);
    QCOMPARE(search->results()->rowCount(), 80);
    QVERIFY2(qAbs(list->property("contentY").toReal() - top()) < 1,
        qPrintable(QStringLiteral("the next search is shown %1 px down")
                .arg(list->property("contentY").toReal() - top())));
}

void TestSearchForm::theFormDoesNotTalkAboutIndexesItCannotDescribe()
{
    // Three things the author found in the way (MOLE-501): a note under the form
    // naming one index and its age, which over a folder holding several cannot be
    // said precisely; a "File details" row that, with nothing recorded, held only
    // a sentence about scans nobody asked about; and "Scan a folder…" beside the
    // search, where indexing is a separate job. What stays is a word that the
    // index takes part, and a way to the indexes to refresh them.
    LiveSearchController* search = openSearch();
    QVERIFY(search);
    m_harness->settle(4);
    QVERIFY(m_harness->clickOn(shown(QStringLiteral("advancedToggle"))));
    QVERIFY(m_harness->until([this] { return shown(QStringLiteral("searchQueryField")) != nullptr; }));
    m_harness->settle(2);

    for (const char* gone : { "indexNote", "noMetadataHere", "scanFolderButton", "factCriteria" }) {
        QVERIFY2(!shown(QString::fromLatin1(gone)),
            qPrintable(QStringLiteral("%1 is still shown").arg(QString::fromLatin1(gone))));
    }
    QVERIFY2(labelsSaying(QStringLiteral("File details")).isEmpty(), "a File details row with nothing in it");

    // Nothing is indexed here, so nothing says it is.
    QVERIFY(!shown(QStringLiteral("indexesLink")));

    // Everywhere indexed is the index by definition: said, with the way to them.
    search->setEverywhere(true);
    m_harness->settle(2);
    QQuickItem* link = shown(QStringLiteral("indexesLink"));
    QVERIFY(link);
    const int before = m_harness->app()->tabs()->rowCount();
    QVERIFY(m_harness->clickOn(link));
    QVERIFY(m_harness->until([this, before] { return m_harness->app()->tabs()->rowCount() > before; }));
    const int opened = m_harness->app()->tabs()->currentIndex();
    QCOMPARE(m_harness->app()->tabs()->index(opened, 0).data(TabsModel::FeatureIdRole).toString(),
        QStringLiteral("core.indexes"));
}

int main(int argc, char** argv)
{
    QQuickStyle::setStyle(QStringLiteral("Material"));
    QGuiApplication app(argc, argv);
    mole::registerCoreMetaTypes();
    TestSearchForm test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_SearchForm.moc"
