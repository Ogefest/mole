#include "support/MoleTestMain.h"
#include "ui/models/FileListModel.h"

#include "core/text/SizeWords.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QAbstractItemModelTester>
#include <QLocale>
#include <QScopeGuard>
#include <QSignalSpy>

using namespace mole;

namespace {

FileEntry makeEntry(const QString& name, bool isDir = false, qint64 size = 0, const QDateTime& modified = {})
{
    FileEntry entry;
    entry.name = name;
    entry.uri = VfsUri::fromString(QStringLiteral("file:///data")).child(name);
    entry.isDir = isDir;
    entry.isHidden = name.startsWith(QLatin1Char('.'));
    entry.size = size;
    entry.modified = modified.isValid() ? modified : QDateTime::fromSecsSinceEpoch(1700000000);
    return entry;
}

/// Everything a model tells its views, counted.
///
/// **The measure of "near linear" that is not a stopwatch.** A model that inserts
/// announces each new row once and says nothing about the rows already there; one
/// that re-sorts on every batch announces a reset, a layout change, or rows
/// leaving and coming back -- and that is the difference the timing assertions
/// were reaching for, countable exactly and identically on every machine. See
/// MOLE-400.
class Announcements
{
public:
    explicit Announcements(QAbstractItemModel& model)
    {
        QObject::connect(&model, &QAbstractItemModel::rowsInserted, &model,
            [this](const QModelIndex&, int first, int last) {
                ++insertions;
                insertedRows += last - first + 1;
            });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved, &model,
            [this](const QModelIndex&, int first, int last) {
                ++removals;
                removedRows += last - first + 1;
            });
        QObject::connect(&model, &QAbstractItemModel::modelReset, &model, [this] { ++resets; });
        QObject::connect(&model, &QAbstractItemModel::layoutChanged, &model, [this] { ++layoutChanges; });
    }

    int insertions = 0;
    int insertedRows = 0;
    int removals = 0;
    int removedRows = 0;
    int resets = 0;
    int layoutChanges = 0;
};

QStringList namesOf(const FileListModel& model)
{
    QStringList out;
    for (int row = 0; row < model.rowCount(); ++row)
        out.append(model.data(model.index(row, 0), FileListModel::NameRole).toString());
    return out;
}

} // namespace

class TestFileListModel : public QObject
{
    Q_OBJECT

private slots:
    void obeysTheModelContract();
    void hidesDotFilesByDefault();
    void showHiddenRevealsThem();
    void directoriesSortFirst();
    void directoriesStaySortedFirstWhenDescending();
    void sortsNamesNaturally();
    void sortsBySizeAndDate();
    void aColumnIsChosenByNameAndClickingItAgainReversesIt();
    void aRankingSurvivesAColumnSortAndComesBack();
    void aNewSearchStartsWithoutTheOldRanking();
    void withoutARankingThereIsNoRelevanceToReturnTo();
    void facetsNarrowByKindDateAndSizeAndCountEverything();
    void aNewAnswerStartsWithEveryFacetOff();
    void appendKeepsEarlierResults();
    void streamingManyResultsStaysCheap();
    void streamingScatteredResultsStaysCheap();
    void streamingInsertsRowsInsteadOfResetting();
    void learningHowRowsMatchedUnderAHiddenChipDoesNotReset();
    void clearEmptiesTheModel();
    void exposesRolesQmlNeeds();
    void theModifiedColumnReadsYearMonthDayInEveryLocale();
    void uriAndKindLookupsAreBoundsChecked();
    void totalSizeIgnoresDirectories();
    void formatsSizes_data();
    void formatsSizes();

    void selectionTracksFilesNotRows();
    void selectionSurvivesResorting();
    void selectionDropsFilesThatDisappeared();
    void selectAllAndInvert();
    void aRelistKeepsTheMeasurementsOfWhatIsStillThere();
    void aSymbolicLinkIsMarkedAndABrokenOneIsMarkedBroken();
    void aListingOfSomewhereElseStartsWithoutMeasurements();
    void targetsFallBackToTheCursor();
    void selectionIsBoundsChecked();

    void filterNarrowsTheListing();
    void filterIsCaseInsensitiveIncludingNonAscii();
    void filterCombinesWithHiddenFiles();
    void filterReportsHowMuchItHid();
    void clearingTheFilterRestoresEverything();
    void aSupersededRowMovesSoTheNextBatchLandsInOrder();
};

void TestFileListModel::obeysTheModelContract()
{
    FileListModel model;
    // Catches the classic beginInsertRows/endResetModel mistakes that only show
    // up later as a corrupted view.
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Warning);

    model.setEntries({ makeEntry(QStringLiteral("a")), makeEntry(QStringLiteral("b")) });
    model.appendEntries({ makeEntry(QStringLiteral("c")) });
    model.setShowHidden(true);
    model.setSortKey(FileListModel::SortKey::Size);
    model.clear();
    QCOMPARE(model.rowCount(), 0);
}

void TestFileListModel::hidesDotFilesByDefault()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("visible")), makeEntry(QStringLiteral(".hidden")) });

    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(namesOf(model), QStringList({ QStringLiteral("visible") }));
}

void TestFileListModel::showHiddenRevealsThem()
{
    FileListModel model;
    QSignalSpy countSpy(&model, &FileListModel::countChanged);
    model.setEntries({ makeEntry(QStringLiteral("visible")), makeEntry(QStringLiteral(".hidden")) });

    model.setShowHidden(true);
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(countSpy.count() >= 2);

    model.setShowHidden(false);
    QCOMPARE(model.rowCount(), 1);
}

void TestFileListModel::directoriesSortFirst()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("aaa-file")), makeEntry(QStringLiteral("zzz-dir"), true),
        makeEntry(QStringLiteral("bbb-file")) });

    QCOMPARE(namesOf(model),
        QStringList({ QStringLiteral("zzz-dir"), QStringLiteral("aaa-file"), QStringLiteral("bbb-file") }));
}

void TestFileListModel::directoriesStaySortedFirstWhenDescending()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("file")), makeEntry(QStringLiteral("dir"), true) });
    model.setSortDescending(true);

    // Reversing the order must not scatter folders through the listing.
    QCOMPARE(namesOf(model).first(), QStringLiteral("dir"));
}

void TestFileListModel::sortsNamesNaturally()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("file10")), makeEntry(QStringLiteral("file9")),
        makeEntry(QStringLiteral("file1")) });

    // "file9" before "file10" is what a person expects; strcmp disagrees.
    QCOMPARE(namesOf(model),
        QStringList({ QStringLiteral("file1"), QStringLiteral("file9"), QStringLiteral("file10") }));
}

void TestFileListModel::sortsBySizeAndDate()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("big"), false, 5000, QDateTime::fromSecsSinceEpoch(1000)),
        makeEntry(QStringLiteral("small"), false, 10, QDateTime::fromSecsSinceEpoch(9000)) });

    model.setSortKey(FileListModel::SortKey::Size);
    QCOMPARE(namesOf(model).first(), QStringLiteral("small"));

    model.setSortKey(FileListModel::SortKey::Modified);
    QCOMPARE(namesOf(model).first(), QStringLiteral("big"));

    model.setSortDescending(true);
    QCOMPARE(namesOf(model).first(), QStringLiteral("small"));
}

void TestFileListModel::aColumnIsChosenByNameAndClickingItAgainReversesIt()
{
    // What a header calls. A column that is not in use starts the way somebody
    // means it -- A to Z, the biggest, the newest -- and the one in use turns
    // round. See MOLE-485.
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("b"), false, 5000, QDateTime::fromSecsSinceEpoch(1000)),
        makeEntry(QStringLiteral("a"), false, 10, QDateTime::fromSecsSinceEpoch(9000)),
        makeEntry(QStringLiteral("c"), false, 700, QDateTime::fromSecsSinceEpoch(5000)) });
    QCOMPARE(model.sortColumn(), QStringLiteral("name"));
    QSignalSpy changed(&model, &FileListModel::sortChanged);

    model.sortByColumn(QStringLiteral("size"));
    QCOMPARE(namesOf(model), (QStringList { "b", "c", "a" }));
    QCOMPARE(model.sortColumn(), QStringLiteral("size"));
    QVERIFY(model.sortDescending());

    model.sortByColumn(QStringLiteral("size"));
    QCOMPARE(namesOf(model), (QStringList { "a", "c", "b" }));
    QVERIFY(!model.sortDescending());

    model.sortByColumn(QStringLiteral("modified"));
    QCOMPARE(namesOf(model), (QStringList { "a", "c", "b" }));
    QVERIFY(model.sortDescending());

    model.sortByColumn(QStringLiteral("name"));
    QCOMPARE(namesOf(model), (QStringList { "a", "b", "c" }));
    QVERIFY(!model.sortDescending());
    model.sortByColumn(QStringLiteral("name"));
    QCOMPARE(namesOf(model), (QStringList { "c", "b", "a" }));

    QCOMPARE(changed.size(), 5);

    // A word the model does not know changes nothing rather than something.
    model.sortByColumn(QStringLiteral("colour"));
    QCOMPARE(namesOf(model), (QStringList { "c", "b", "a" }));
    QCOMPARE(model.sortColumn(), QStringLiteral("name"));
}

void TestFileListModel::aRankingSurvivesAColumnSortAndComesBack()
{
    // `shows:` ranks by likeness. Sorting that answer by size to find the big
    // one, and then wanting the likeness order back, used to mean running the
    // search again: a column sort threw the ranking away. See MOLE-485.
    FileListModel model;
    const FileEntryList entries { makeEntry(QStringLiteral("a"), false, 10),
        makeEntry(QStringLiteral("b"), false, 30), makeEntry(QStringLiteral("c"), false, 20) };
    model.setEntries(entries);
    QHash<QString, int> ranking;
    ranking.insert(entries.at(2).uri.toString(), 0);
    ranking.insert(entries.at(0).uri.toString(), 1);
    ranking.insert(entries.at(1).uri.toString(), 2);
    model.setRanking(ranking);
    QCOMPARE(namesOf(model), (QStringList { "c", "a", "b" }));
    QVERIFY(model.isRanked());
    QVERIFY(model.hasRanking());
    QCOMPARE(model.sortColumn(), QStringLiteral("relevance"));

    model.sortByColumn(QStringLiteral("size"));
    QCOMPARE(namesOf(model), (QStringList { "b", "c", "a" }));
    QVERIFY(!model.isRanked());
    QVERIFY2(model.hasRanking(), "a column sort is a different view of the answer, not a new answer");

    model.sortByColumn(QStringLiteral("relevance"));
    QCOMPARE(namesOf(model), (QStringList { "c", "a", "b" }));
    QVERIFY(model.isRanked());
    QCOMPARE(model.sortColumn(), QStringLiteral("relevance"));

    // The setters a column header does not use behave the same way.
    model.setSortDescending(true);
    QVERIFY(!model.isRanked());
    QVERIFY(model.hasRanking());
}

void TestFileListModel::aNewSearchStartsWithoutTheOldRanking()
{
    FileListModel model;
    const FileEntryList entries { makeEntry(QStringLiteral("a")), makeEntry(QStringLiteral("b")) };
    model.setEntries(entries);
    QHash<QString, int> ranking;
    ranking.insert(entries.at(1).uri.toString(), 0);
    ranking.insert(entries.at(0).uri.toString(), 1);
    model.setRanking(ranking);
    model.sortByColumn(QStringLiteral("name"));

    QSignalSpy changed(&model, &FileListModel::sortChanged);
    model.clear();
    QVERIFY(!model.hasRanking());
    QVERIFY2(!changed.isEmpty(), "a header showing Relevance has to hear that it is gone");

    // And the same ranking set again is in use again, not remembered as left.
    model.setEntries(entries);
    model.setRanking(ranking);
    model.sortByColumn(QStringLiteral("size"));
    model.setRanking(ranking);
    QVERIFY(model.isRanked());
    QCOMPARE(namesOf(model), (QStringList { "b", "a" }));
}

void TestFileListModel::withoutARankingThereIsNoRelevanceToReturnTo()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("b")), makeEntry(QStringLiteral("a")) });
    model.sortByColumn(QStringLiteral("relevance"));
    QVERIFY(!model.isRanked());
    QCOMPARE(model.sortColumn(), QStringLiteral("name"));
    QCOMPARE(namesOf(model), (QStringList { "a", "b" }));
}

void TestFileListModel::facetsNarrowByKindDateAndSizeAndCountEverything()
{
    // The criteria the search form used to ask before searching, asked of the
    // answer instead: at once, with no second search, and with counts that say
    // what each would leave. See MOLE-494.
    //
    // holiday.jpg is stamped with this moment and not a minute before it: "Today"
    // counts from local midnight, and a minute before a run in the first minute
    // of the day is yesterday. See MOLE-505.
    const QDateTime now = QDateTime::currentDateTime();
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("holiday.jpg"), false, 3 * 1024 * 1024, now),
        makeEntry(QStringLiteral("old.jpg"), false, 200 * 1024 * 1024, now.addDays(-40)),
        makeEntry(QStringLiteral("notes.pdf"), false, 10, now.addDays(-3)),
        makeEntry(QStringLiteral("main.cpp"), false, 2000, now.addDays(-400)),
        makeEntry(QStringLiteral("photos"), true, 4096, now.addDays(-2)),
        makeEntry(QStringLiteral("blob.zzqq"), false, 5, now.addDays(-1000)) });
    QSignalSpy moved(&model, &FileListModel::facetsChanged);

    QCOMPARE(model.kindsPresent(),
        (QStringList { QStringLiteral("image"), QStringLiteral("document"), QStringLiteral("code"),
            QStringLiteral("folder"), QStringLiteral("other") }));
    QCOMPARE(model.kindCount(QStringLiteral("image")), 2);

    model.setShownKinds({ QStringLiteral("image") });
    QCOMPARE(namesOf(model), (QStringList { "holiday.jpg", "old.jpg" }));
    QCOMPARE(model.totalCount(), 6);
    QVERIFY(!moved.isEmpty());
    // Counted over everything, so the chips do not change their numbers when
    // one of them is chosen.
    QCOMPARE(model.kindCount(QStringLiteral("code")), 1);

    model.setShownKinds({ QStringLiteral("image"), QStringLiteral("folder") });
    QCOMPARE(namesOf(model), (QStringList { "photos", "holiday.jpg", "old.jpg" }));
    model.setShownKinds({});

    QCOMPARE(model.modifiedCount(7), 3);
    model.setModifiedWithinDays(7);
    QCOMPARE(namesOf(model), (QStringList { "photos", "holiday.jpg", "notes.pdf" }));
    model.setModifiedWithinDays(1);
    QCOMPARE(namesOf(model), (QStringList { "holiday.jpg" }));
    model.setModifiedWithinDays(0);

    QCOMPARE(model.sizeCount(1024 * 1024), 2);
    model.setMinSizeShown(100 * 1024 * 1024);
    QCOMPARE(namesOf(model), (QStringList { "old.jpg" }));

    // Together, every facet has to hold.
    model.setMinSizeShown(1024 * 1024);
    model.setModifiedWithinDays(30);
    QCOMPARE(namesOf(model), (QStringList { "holiday.jpg" }));

    // And the name filter alongside them.
    model.setMinSizeShown(0);
    model.setModifiedWithinDays(0);
    model.setFilterText(QStringLiteral("o"));
    model.setShownKinds({ QStringLiteral("image") });
    QCOMPARE(namesOf(model), (QStringList { "holiday.jpg", "old.jpg" }));

    model.clearFacets();
    model.setFilterText(QString());
    QCOMPARE(model.rowCount(), 6);
}

void TestFileListModel::aNewAnswerStartsWithEveryFacetOff()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("a.jpg"), false, 10), makeEntry(QStringLiteral("b.txt"), false, 10) });
    model.setShownKinds({ QStringLiteral("image") });
    model.setMinSizeShown(5);
    model.setModifiedWithinDays(30000);
    model.clear();
    QVERIFY(model.shownKinds().isEmpty());
    QCOMPARE(model.minSizeShown(), qint64(0));
    QCOMPARE(model.modifiedWithinDays(), 0);
    // Appended rows -- a streaming search -- go through the same facets.
    model.setShownKinds({ QStringLiteral("image") });
    model.appendEntries({ makeEntry(QStringLiteral("c.jpg"), false, 10), makeEntry(QStringLiteral("d.txt"), false, 10) });
    QCOMPARE(namesOf(model), QStringList { "c.jpg" });
}

void TestFileListModel::appendKeepsEarlierResults()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("b")) });
    model.appendEntries({ makeEntry(QStringLiteral("a")) });

    // Streaming search results must accumulate, and stay sorted as they land.
    QCOMPARE(namesOf(model), QStringList({ QStringLiteral("a"), QStringLiteral("b") }));

    model.appendEntries({});
    QCOMPARE(model.rowCount(), 2);
}

void TestFileListModel::streamingManyResultsStaysCheap()
{
    // What a search over a large tree does: batch after batch into a model the
    // interface is watching. Re-sorting everything found so far on every batch is
    // quadratic, and it runs on the thread that draws the window -- which is how a
    // long search made the whole interface stop responding while a longer analysis,
    // which never touches a visible model, stayed smooth.
    FileListModel model;
    Announcements said(model);

    FileEntryList batch;
    const int batchSize = 200;
    const int batches = 200; // 40 000 results, an ordinary answer on a big disk

    for (int b = 0; b < batches; ++b) {
        batch.clear();
        for (int i = 0; i < batchSize; ++i)
            batch.append(makeEntry(QStringLiteral("result-%1-%2.txt").arg(b).arg(i), false, 10));
        model.appendEntries(batch);
    }

    QCOMPARE(model.rowCount(), batchSize * batches);

    // **The work, counted rather than timed.** This used to bound the whole thing
    // at three seconds "because it is a debug build", which is a number chosen on
    // one machine: `make asan` is two to three times slower and `make tsan` more,
    // and a loaded runner is slower again. What "near linear" actually means is
    // that each row is announced once and nothing already in the model is touched
    // -- so that is what is asserted, and the answer is the same on every
    // machine. A re-sort per batch announces a reset or a layout change; a
    // remove-and-reinsert announces rows leaving. See MOLE-400.
    QCOMPARE(said.insertedRows, batchSize * batches);
    QCOMPARE(said.removedRows, 0);
    QCOMPARE(said.resets, 0);
    QCOMPARE(said.layoutChanges, 0);

    // And a batch whose names share a prefix lands as one stretch, so the number
    // of insertions is the number of batches rather than the number of rows.
    QVERIFY2(said.insertions <= batches * 2,
        qPrintable(QStringLiteral("%1 insertions for %2 batches that each land in one place")
                       .arg(said.insertions)
                       .arg(batches)));

    // And the order is still right, which is the thing the sorting was for.
    QVERIFY(
        model.data(model.index(0, 0), FileListModel::UriRole).toString().contains(QStringLiteral("-0-0")));
}

/// The case above is kind to the model without meaning to be: every name in a
/// batch shares a prefix, so the batch lands as one stretch and one insertion.
/// A real search sorts by the base name while walking a tree, so a batch is two
/// hundred names scattered the length of the alphabet -- two hundred separate
/// insertions into a list of forty thousand, which is the shape that turns
/// "insert rather than reset" back into quadratic work.
void TestFileListModel::streamingScatteredResultsStaysCheap()
{
    FileListModel model;
    Announcements said(model);

    const int batchSize = 200;
    const int batches = 200;

    FileEntryList batch;
    for (int b = 0; b < batches; ++b) {
        batch.clear();
        for (int i = 0; i < batchSize; ++i) {
            // Interleaved on purpose: batch b holds every (batches)th name, so
            // each one lands between two rows that are already there.
            batch.append(
                makeEntry(QStringLiteral("file-%1.txt").arg(i * batches + b, 8, 10, QLatin1Char('0'))));
        }
        model.appendEntries(batch);
    }

    QCOMPARE(model.rowCount(), batchSize * batches);

    // Counted, not timed, for the reason given above -- and here the count is the
    // whole claim: two hundred names scattered the length of the alphabet are two
    // hundred separate insertions, and keeping the view's place must not cost
    // what the re-sort used to. Each row announced once, nothing removed, and
    // no reset or layout change over the forty thousand already in the model.
    QCOMPARE(said.insertedRows, batchSize * batches);
    QCOMPARE(said.removedRows, 0);
    QCOMPARE(said.resets, 0);
    QCOMPARE(said.layoutChanges, 0);

    const QStringList names = namesOf(model);
    QCOMPARE(names.first(), QStringLiteral("file-00000000.txt"));
    QCOMPARE(names.at(1), QStringLiteral("file-00000001.txt"));
}

/// With a chip switched off, every batch a walk adds was followed by a reset
/// once its rows' ways of matching were known -- and a reset puts the view back
/// at the top, so somebody reading a long answer while the walk went on was
/// thrown back to its first row each time. Rows that go, go; rows that come
/// back, come back; nothing else moves. See MOLE-499.
void TestFileListModel::learningHowRowsMatchedUnderAHiddenChipDoesNotReset()
{
    constexpr int byName = 1; // MatchSource in core/index/IndexDatabase.h
    constexpr int byImageText = 2;
    FileListModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    model.setEntries({ makeEntry(QStringLiteral("a.txt")), makeEntry(QStringLiteral("b.txt")),
        makeEntry(QStringLiteral("c.txt")), makeEntry(QStringLiteral("d.txt")) });
    const auto uri = [](const char* name) {
        return VfsUri::fromString(QStringLiteral("file:///data")).child(QString::fromLatin1(name)).toString();
    };
    model.addMatchSources({ { uri("a.txt"), byName }, { uri("b.txt"), byImageText }, { uri("c.txt"), byName },
        { uri("d.txt"), byImageText } });
    model.setHiddenSources(byImageText);
    QCOMPARE(namesOf(model), QStringList({ QStringLiteral("a.txt"), QStringLiteral("c.txt") }));

    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);

    // A walk's batch: rows first, how they matched after.
    model.appendEntries({ makeEntry(QStringLiteral("e.txt")), makeEntry(QStringLiteral("f.txt")) });
    model.addMatchSources(
        { { uri("e.txt"), byImageText }, { uri("f.txt"), byName }, { uri("b.txt"), byName } });

    QCOMPARE(reset.count(), 0);
    QVERIFY(removed.count() >= 1); // e, found only by a hidden way
    QVERIFY(inserted.count() >= 2); // e and f arriving, and b, now found by its name too
    QCOMPARE(namesOf(model),
        QStringList({ QStringLiteral("a.txt"), QStringLiteral("b.txt"), QStringLiteral("c.txt"),
            QStringLiteral("f.txt") }));
}

/// The point of the whole thing. A reset tells the view "everything you knew is
/// gone", and it answers by dropping the scroll position and the row under the
/// cursor -- so results arriving while somebody reads them pull the page away.
void TestFileListModel::streamingInsertsRowsInsteadOfResetting()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("b.txt")), makeEntry(QStringLiteral("d.txt")) });

    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);

    // One before, one between, one after: three separate stretches, and the
    // rows already there must keep their identity through all of it.
    model.appendEntries({ makeEntry(QStringLiteral("a.txt")), makeEntry(QStringLiteral("c.txt")),
        makeEntry(QStringLiteral("e.txt")) });

    QCOMPARE(reset.count(), 0);
    QCOMPARE(inserted.count(), 3);
    QCOMPARE(namesOf(model),
        QStringList({ QStringLiteral("a.txt"), QStringLiteral("b.txt"), QStringLiteral("c.txt"),
            QStringLiteral("d.txt"), QStringLiteral("e.txt") }));

    // Each stretch named where it actually went, or the view moves the wrong
    // rows out of the way.
    QCOMPARE(inserted.at(0).at(1).toInt(), 0);
    QCOMPARE(inserted.at(1).at(1).toInt(), 2);
    QCOMPARE(inserted.at(2).at(1).toInt(), 4);

    // A batch that lands together is one insertion, not one per row.
    QSignalSpy more(&model, &QAbstractItemModel::rowsInserted);
    model.appendEntries({ makeEntry(QStringLiteral("f.txt")), makeEntry(QStringLiteral("g.txt")) });
    QCOMPARE(more.count(), 1);
    QCOMPARE(more.at(0).at(1).toInt(), 5);
    QCOMPARE(more.at(0).at(2).toInt(), 6);
}

void TestFileListModel::clearEmptiesTheModel()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("a")) });
    model.clear();
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(model.uriAt(0).isEmpty());
}

void TestFileListModel::exposesRolesQmlNeeds()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("report.pdf"), false, 2048) });

    const QHash<int, QByteArray> roles = model.roleNames();
    for (const char* name :
        { "name", "uri", "parentUri", "isDir", "sizeText", "modifiedText", "iconText", "suffix" }) {
        QVERIFY2(roles.values().contains(QByteArray(name)),
            qPrintable(QStringLiteral("role '%1' is missing").arg(QLatin1String(name))));
    }

    const QModelIndex index = model.index(0, 0);
    QCOMPARE(index.data(FileListModel::UriRole).toString(), QStringLiteral("file:///data/report.pdf"));
    QCOMPARE(index.data(FileListModel::ParentUriRole).toString(), QStringLiteral("file:///data"));
    QCOMPARE(index.data(FileListModel::SuffixRole).toString(), QStringLiteral("pdf"));
    QCOMPARE(index.data(FileListModel::SizeTextRole).toString(), QStringLiteral("2.00 KiB"));
    QVERIFY(!index.data(FileListModel::IconTextRole).toString().isEmpty());
}

/// The listing's date column, which is the date seen most. Under en_US it was
/// "3/14/26 9:31 AM": a two-digit year, and a day and a month that trade places
/// between readers. See MOLE-467 and ADR-0107.
void TestFileListModel::theModifiedColumnReadsYearMonthDayInEveryLocale()
{
    FileListModel model;
    model.setEntries(
        { makeEntry(QStringLiteral("old.txt"), false, 1, QDateTime(QDate(1926, 3, 4), QTime(21, 5))) });

    const auto restore = qScopeGuard([] { QLocale::setDefault(QLocale::c()); });
    for (const char* name : { "en_US", "de_DE", "C" }) {
        QLocale::setDefault(QLocale(QLatin1String(name)));
        QCOMPARE(model.index(0, 0).data(FileListModel::ModifiedTextRole).toString(),
            QStringLiteral("1926-03-04 21:05"));
    }
}

void TestFileListModel::uriAndKindLookupsAreBoundsChecked()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("dir"), true) });

    QCOMPARE(model.uriAt(0), QStringLiteral("file:///data/dir"));
    QVERIFY(model.isDirAt(0));

    // QML calls these with whatever index it has; they must never crash.
    QVERIFY(model.uriAt(-1).isEmpty());
    QVERIFY(model.uriAt(99).isEmpty());
    QVERIFY(!model.isDirAt(-1));
    QVERIFY(!model.isDirAt(99));
}

void TestFileListModel::totalSizeIgnoresDirectories()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("a"), false, 100), makeEntry(QStringLiteral("b"), false, 250),
        makeEntry(QStringLiteral("d"), true, 999) });

    QCOMPARE(model.totalSize(), 350);
}

void TestFileListModel::formatsSizes_data()
{
    QTest::addColumn<qint64>("bytes");
    QTest::addColumn<QString>("expected");

    // **IEC, which is what the divisor always meant.** This table said "1.0 kB"
    // for 1024 bytes -- a 1024 divisor with an SI label, the one combination that
    // is simply wrong, and the reason the same file read "1.5 GB" in the listing
    // and "1.5 GiB" in the task strip beneath it. See core/text/SizeWords.h and
    // MOLE-403.
    QTest::newRow("zero") << qint64(0) << "0 bytes";
    QTest::newRow("bytes") << qint64(512) << "512 bytes";
    // Grouped by the locale, which is the other half of the decision.
    QTest::newRow("just under a KiB") << qint64(1023) << "1,023 bytes";
    QTest::newRow("one KiB") << qint64(1024) << "1.00 KiB";
    QTest::newRow("large KiB") << qint64(20480) << "20.00 KiB";
    QTest::newRow("MiB") << qint64(1024 * 1024) << "1.00 MiB";
    QTest::newRow("GiB") << qint64(3LL * 1024 * 1024 * 1024) << "3.00 GiB";
    QTest::newRow("TiB") << qint64(2LL * 1024 * 1024 * 1024 * 1024) << "2.00 TiB";
    QTest::newRow("negative") << qint64(-1) << "";
}

void TestFileListModel::formatsSizes()
{
    QFETCH(qint64, bytes);
    QFETCH(QString, expected);

    // **The locale this table is written in, set for the case and put back
    // after.** The suite runs under LC_ALL=C on purpose (MOLE-297), and the C
    // locale's grouping is not a fact this case can lean on: Qt 6.4 writes
    // "1,023 bytes" there and Qt 6.11 writes "1023 bytes". Nor is the
    // developer's own -- pl_PL says "1023 bajty". So the case names the one
    // whose answer it states. Neither alternative would do: expecting "1023"
    // asserts 6.11's C locale instead of 6.4's, and building the expected
    // string from QLocale makes a case that agrees with whatever the code does.
    // See MOLE-440.
    const QLocale previous;
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    const auto restore = qScopeGuard([&previous] { QLocale::setDefault(previous); });

    QCOMPARE(sizeInWords(bytes), expected);
}

void TestFileListModel::selectionTracksFilesNotRows()
{
    FileListModel model;
    QSignalSpy changed(&model, &FileListModel::selectionChanged);
    model.setEntries({ makeEntry(QStringLiteral("a")), makeEntry(QStringLiteral("b")) });

    model.setSelected(0, true);
    QCOMPARE(model.selectionCount(), 1);
    QVERIFY(model.isSelected(0));
    QVERIFY(!model.isSelected(1));
    QCOMPARE(model.selectedUris(), QStringList({ QStringLiteral("file:///data/a") }));
    QVERIFY(changed.count() > 0);

    model.toggleSelected(0);
    QCOMPARE(model.selectionCount(), 0);
}

void TestFileListModel::selectionSurvivesResorting()
{
    FileListModel model;
    model.setEntries(
        { makeEntry(QStringLiteral("a"), false, 10), makeEntry(QStringLiteral("b"), false, 5000) });

    model.setSelected(0, true); // "a"
    model.setSortKey(FileListModel::SortKey::Size);

    // Row 0 is now "a" still (smallest first), but the real test is that the
    // selection followed the file rather than staying on a row number.
    QCOMPARE(model.selectedUris(), QStringList({ QStringLiteral("file:///data/a") }));

    model.setSortDescending(true);
    QCOMPARE(model.selectedUris(), QStringList({ QStringLiteral("file:///data/a") }));
    QVERIFY2(model.isSelected(1), "after reversing, the selected file moved to the other row");
}

void TestFileListModel::selectionDropsFilesThatDisappeared()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("stays")), makeEntry(QStringLiteral("goes")) });
    model.selectAll();
    QCOMPARE(model.selectionCount(), 2);

    // A refresh after someone else deleted a file must not leave the selection
    // pointing at something that no longer exists.
    model.setEntries({ makeEntry(QStringLiteral("stays")) });
    QCOMPARE(model.selectionCount(), 1);
    QCOMPARE(model.selectedUris(), QStringList({ QStringLiteral("file:///data/stays") }));
}

// ---- measured folder sizes across a re-listing (MOLE-455) -----------------

void TestFileListModel::aRelistKeepsTheMeasurementsOfWhatIsStillThere()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("stays"), true), makeEntry(QStringLiteral("goes"), true),
        makeEntry(QStringLiteral("file.txt"), false, 10) });
    const QString stays = QStringLiteral("file:///data/stays");
    const QString goes = QStringLiteral("file:///data/goes");
    model.setMeasuredSize(stays, 4096);
    model.setMeasuredSize(goes, 8192);

    model.setEntries(
        { makeEntry(QStringLiteral("stays"), true), makeEntry(QStringLiteral("file.txt"), false, 10),
            makeEntry(QStringLiteral("arrived"), true) },
        FileListModel::Measurements::KeepWherePresent);

    QCOMPARE(model.measuredSize(stays), qint64(4096));
    const int row = model.rowOfUri(stays);
    QVERIFY(row >= 0);
    QCOMPARE(model.data(model.index(row, 0), FileListModel::SizeRole).toLongLong(), qint64(4096));
    // Gone from the folder, so gone from the measurements: no orphan left to
    // reappear if a folder of the same name is made again.
    QCOMPARE(model.measuredSize(goes), qint64(-1));
    QCOMPARE(model.measuredSize(QStringLiteral("file:///data/arrived")), qint64(-1));

    // And it comes back after the entry does only if somebody measures it again.
    model.setEntries({ makeEntry(QStringLiteral("stays"), true), makeEntry(QStringLiteral("goes"), true) },
        FileListModel::Measurements::KeepWherePresent);
    QCOMPARE(model.measuredSize(goes), qint64(-1));
    QCOMPARE(model.measuredSize(stays), qint64(4096));
}

void TestFileListModel::aListingOfSomewhereElseStartsWithoutMeasurements()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("stays"), true) });
    const QString stays = QStringLiteral("file:///data/stays");
    model.setMeasuredSize(stays, 4096);

    // The default is the old rule, and the one a new folder needs.
    model.setEntries({ makeEntry(QStringLiteral("stays"), true) });
    QCOMPARE(model.measuredSize(stays), qint64(-1));
}

// ---- symbolic links (MOLE-454) --------------------------------------------

void TestFileListModel::aSymbolicLinkIsMarkedAndABrokenOneIsMarkedBroken()
{
    // The five things that must look different: a file, a link to it, a folder,
    // a link to that, and a link to nothing.
    MemoryFileSystem fs;
    fs.addFile(QStringLiteral("/here/file.txt"), QByteArray("twelve bytes"));
    fs.addFile(QStringLiteral("/here/folder/inside.txt"));
    fs.addSymlink(QStringLiteral("/here/to-file"), QStringLiteral("file.txt"));
    fs.addSymlink(QStringLiteral("/here/to-folder"), QStringLiteral("/here/folder"));
    fs.addSymlink(QStringLiteral("/here/to-nothing"), QStringLiteral("gone.txt"));

    const Result<FileEntryList> listed = fs.list(VfsUri::fromString(QStringLiteral("mem:///here")), {});
    QVERIFY(listed.ok());
    FileListModel model;
    model.setEntries(listed.value());
    QCOMPARE(model.rowCount(), 5);

    struct Expected
    {
        const char* name;
        bool isDir;
        bool isLink;
        bool isBroken;
    };
    const Expected expected[] = {
        { "file.txt", false, false, false },
        { "to-file", false, true, false },
        { "folder", true, false, false },
        { "to-folder", true, true, false },
        { "to-nothing", false, true, true },
    };
    for (const Expected& want : expected) {
        const int row = model.rowOfUri(QStringLiteral("mem:///here/") + QLatin1String(want.name));
        QVERIFY2(row >= 0, want.name);
        const QModelIndex at = model.index(row, 0);
        QCOMPARE(at.data(FileListModel::IsDirRole).toBool(), want.isDir);
        QCOMPARE(at.data(FileListModel::IsLinkRole).toBool(), want.isLink);
        QCOMPARE(at.data(FileListModel::IsBrokenLinkRole).toBool(), want.isBroken);
    }

    // A link to a file still says what it points at: the target's size.
    const int toFile = model.rowOfUri(QStringLiteral("mem:///here/to-file"));
    QCOMPARE(model.index(toFile, 0).data(FileListModel::SizeRole).toLongLong(), qint64(12));

    // Where a link points is read when somebody hovers over it, never to draw a
    // listing: a folder of five thousand links must not cost five thousand reads.
    QCOMPARE(fs.readLinkCallCount(), 0);

    // And the roles reach QML under the names the delegates use.
    const QHash<int, QByteArray> names = model.roleNames();
    QCOMPARE(names.value(FileListModel::IsLinkRole), QByteArray("isLink"));
    QCOMPARE(names.value(FileListModel::IsBrokenLinkRole), QByteArray("isBrokenLink"));
}

void TestFileListModel::selectAllAndInvert()
{
    FileListModel model;
    model.setEntries(
        { makeEntry(QStringLiteral("a")), makeEntry(QStringLiteral("b")), makeEntry(QStringLiteral("c")) });

    model.selectAll();
    QCOMPARE(model.selectionCount(), 3);

    model.invertSelection();
    QCOMPARE(model.selectionCount(), 0);

    model.setSelected(1, true);
    model.invertSelection();
    QCOMPARE(model.selectionCount(), 2);
    QVERIFY(!model.isSelected(1));

    model.clearSelection();
    QCOMPARE(model.selectionCount(), 0);
}

void TestFileListModel::targetsFallBackToTheCursor()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("a")), makeEntry(QStringLiteral("b")) });

    // Nothing ticked: act on whatever the cursor is on, like every commander.
    QList<VfsUri> targets = model.targets(1);
    QCOMPARE(targets.size(), 1);
    QCOMPARE(targets.first().fileName(), QStringLiteral("b"));

    // Once something is ticked, the cursor stops mattering.
    model.setSelected(0, true);
    targets = model.targets(1);
    QCOMPARE(targets.size(), 1);
    QCOMPARE(targets.first().fileName(), QStringLiteral("a"));

    QVERIFY(model.targets(-1).size() == 1);
    model.clearSelection();
    QVERIFY(model.targets(-1).isEmpty());
}

void TestFileListModel::selectionIsBoundsChecked()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("a")) });

    // QML hands over whatever index it has.
    model.setSelected(-1, true);
    model.setSelected(99, true);
    model.toggleSelected(42);
    QCOMPARE(model.selectionCount(), 0);
    QVERIFY(!model.isSelected(-1));
    QVERIFY(model.nameAt(99).isEmpty());
    QCOMPARE(model.rowOfUri(QStringLiteral("file:///data/a")), 0);
    QCOMPARE(model.rowOfUri(QStringLiteral("file:///nope")), -1);
}

void TestFileListModel::filterNarrowsTheListing()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("annual-report.pdf")), makeEntry(QStringLiteral("notes.txt")),
        makeEntry(QStringLiteral("reports"), true) });

    model.setFilterText(QStringLiteral("report"));

    // Substring, not prefix: people type the bit they remember.
    QCOMPARE(namesOf(model), QStringList({ QStringLiteral("reports"), QStringLiteral("annual-report.pdf") }));
    QCOMPARE(model.rowCount(), 2);
}

void TestFileListModel::filterIsCaseInsensitiveIncludingNonAscii()
{
    FileListModel model;
    model.setEntries(
        { makeEntry(QStringLiteral("ŁÓDŹ-raport.txt")), makeEntry(QStringLiteral("other.txt")) });

    // Folded with Qt, not with an ASCII-only rule, so this matches.
    model.setFilterText(QStringLiteral("łódź"));
    QCOMPARE(model.rowCount(), 1);

    model.setFilterText(QStringLiteral("RAPORT"));
    QCOMPARE(model.rowCount(), 1);
}

void TestFileListModel::filterCombinesWithHiddenFiles()
{
    FileListModel model;
    model.setEntries(
        { makeEntry(QStringLiteral(".hidden-report")), makeEntry(QStringLiteral("visible-report")) });

    model.setFilterText(QStringLiteral("report"));
    // Filtering must not quietly reveal what the hidden-files rule excluded.
    QCOMPARE(namesOf(model), QStringList({ QStringLiteral("visible-report") }));

    model.setShowHidden(true);
    QCOMPARE(model.rowCount(), 2);
}

void TestFileListModel::filterReportsHowMuchItHid()
{
    FileListModel model;
    model.setEntries({ makeEntry(QStringLiteral("a-match")), makeEntry(QStringLiteral("b")),
        makeEntry(QStringLiteral("c")) });

    model.setFilterText(QStringLiteral("match"));
    // "1 of 3" in the status line needs both numbers.
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.totalCount(), 3);
}

void TestFileListModel::clearingTheFilterRestoresEverything()
{
    FileListModel model;
    QSignalSpy filterSpy(&model, &FileListModel::filterChanged);
    model.setEntries({ makeEntry(QStringLiteral("a")), makeEntry(QStringLiteral("b")) });

    model.setFilterText(QStringLiteral("a"));
    QCOMPARE(model.rowCount(), 1);

    model.setFilterText(QString());
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(filterSpy.count(), 2);

    // A filter that matches nothing is empty, not an error.
    model.setFilterText(QStringLiteral("zzz"));
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.totalCount(), 2);
}

/// The precondition appendEntries() bisects on.
///
/// A mixed search (ADR-0038) shows what the index remembers, then corrects it
/// with what the walk finds, and goes on streaming while it does.
/// mergeEntries() replaced a remembered row's size and date and left it where it
/// sat, so under a size or date sort the visible list was no longer ordered --
/// and appendEntries() positions each new stretch with std::upper_bound, which
/// requires that it is. The next batch was then inserted at positions computed
/// from a false premise. Every existing test here sorts by name, where a
/// replaced row keeps its key and nothing shows. See MOLE-394.
void TestFileListModel::aSupersededRowMovesSoTheNextBatchLandsInOrder()
{
    FileListModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Warning);
    model.setSortKey(FileListModel::SortKey::Size);

    const auto sizesOf = [&model] {
        QList<qint64> out;
        for (int row = 0; row < model.rowCount(); ++row)
            out.append(model.data(model.index(row, 0), FileListModel::SizeRole).toLongLong());
        return out;
    };
    const auto isOrdered = [&sizesOf] {
        const QList<qint64> sizes = sizesOf();
        for (qsizetype i = 1; i < sizes.size(); ++i) {
            if (sizes.at(i) < sizes.at(i - 1))
                return false;
        }
        return true;
    };

    // What the index remembered, smallest first.
    model.setEntries({ makeEntry(QStringLiteral("a"), false, 10), makeEntry(QStringLiteral("b"), false, 20),
        makeEntry(QStringLiteral("c"), false, 30), makeEntry(QStringLiteral("d"), false, 40) });
    model.markFromIndex({ QStringLiteral("file:///data/a"), QStringLiteral("file:///data/b"),
                            QStringLiteral("file:///data/c"), QStringLiteral("file:///data/d") },
        QDateTime::fromSecsSinceEpoch(1600000000));
    QVERIFY(isOrdered());

    // The walk reaches "a" and it has grown since the scan -- so the row that
    // was first now belongs last.
    model.mergeEntries({ makeEntry(QStringLiteral("a"), false, 500) });
    QCOMPARE(model.rowCount(), 4);
    QVERIFY2(isOrdered(), "the replaced row was left where the index had put it");
    QCOMPARE(namesOf(model),
        QStringList({ QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("d"), QStringLiteral("a") }));

    // And the streaming that follows lands in order, which is what the premise
    // was for.
    model.appendEntries({ makeEntry(QStringLiteral("e"), false, 25),
        makeEntry(QStringLiteral("f"), false, 600), makeEntry(QStringLiteral("g"), false, 5) });
    QCOMPARE(model.rowCount(), 7);
    QVERIFY2(isOrdered(), "a batch was inserted at positions computed from an unsorted list");
    QCOMPARE(namesOf(model),
        QStringList({ QStringLiteral("g"), QStringLiteral("b"), QStringLiteral("e"), QStringLiteral("c"),
            QStringLiteral("d"), QStringLiteral("a"), QStringLiteral("f") }));

    // A name sort is untouched: the key did not change, so the row does not move.
    FileListModel byName;
    byName.setEntries(
        { makeEntry(QStringLiteral("a"), false, 10), makeEntry(QStringLiteral("b"), false, 20) });
    byName.markFromIndex({ QStringLiteral("file:///data/a") }, QDateTime::fromSecsSinceEpoch(1600000000));
    byName.mergeEntries({ makeEntry(QStringLiteral("a"), false, 500) });
    QCOMPARE(namesOf(byName), QStringList({ QStringLiteral("a"), QStringLiteral("b") }));
}

MOLE_TEST_MAIN(TestFileListModel)
#include "tst_FileListModel.moc"
