#include "support/MoleTestMain.h"
#include "support/SqliteFaults.h"
#include "support/TestSupport.h"

#include "core/index/IndexDatabase.h"

#include <QDir>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QVariant>

#include <atomic>
#include <thread>
#include <vector>

using namespace mole;
using namespace mole::test;

class TestIndexDatabase : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void opensAndCreatesSchema();
    void reopeningIsIdempotent();
    void upsertVolumeReturnsSameIdForSameRoot();
    void insertBatchStoresRows();
    void aWriteRefusedByAnotherConnectionSaysTheIndexWasLocked();
    void aWriteThatRanOutOfRoomSaysWhatHappenedRatherThanNothing();
    void searchMatchesSubstring();
    void searchIsCaseInsensitiveForNonAsciiByDefault();
    void searchHonoursCaseSensitiveFlag();
    void searchFiltersByExtensionAndKind();
    void searchFiltersBySize();
    void searchScopesToVolume();
    void searchRespectsLimit();
    void aFolderScopedSearchIsNotDecidedByTheFirstTenThousandNamesOnTheVolume();
    void aModificationDateIsAnsweredByTheQuery();
    void searchReturnsResolvableUris();
    void rowsFromAnUnfinishedScanAreNotVisible();
    void anAbandonedScanLeavesThePreviousContents();
    void abandoningTheVolumesOwnScanDoesNothing();
    void aScanNothingFinishedIsSweptUpByTheNext();
    void aRescanTouchesOnlyItsOwnVolume();
    void removeVolumeDropsEverything();
    void commitScanRecordsTheCountAndTheTime();
    void anIndexWrittenBeforeGenerationsStaysVisible();
    void anIndexInterruptedHalfWayUpTheSchemaOpensAgain();
    void anIndexFromANewerBuildIsRefusedRatherThanWrittenTo();
    void everyThreadsConnectionIsInWalMode();
    void aConnectionGoesWhenTheThreadThatOpenedItDoes();
    void whatAFileSaysAboutItselfIsStoredAndAskedFor();
    void aRowInsideAContainerKeepsItsOwnAddress();
    void aFolderScopedSearchFindsWhatIsInsideAnArchiveInThatFolder();
    void carryingASubtreeForwardIntoALockedIndexSaysSoRatherThanCarryingNothing();
    void anIndexWrittenBeforeFactsMigratesWithoutLosingARow();
    void aVolumeRemembersWhatKindOfScanBuiltIt();
    void anAbandonedScanLeavesTheRecordedOptionsAlone();
    void anIndexWrittenBeforeTheOptionsAnswersNotKnown();
    void survivesAccessFromSeveralThreads();
    void aReadDoesNotWaitForAWriteInFlight();
    void operationsFailCleanlyWhenClosed();

    // What a scan derives from a file's contents (MOLE-474, ADR-0109).
    void anIndexFromSchemaSixMigratesWithEveryRowAndNothingDerived();
    void aTranscriptIsAnsweredOnlyWhileItsFileIsUnchanged();
    void plainWordsFindANameATranscriptAndAFactAndSayWhich();
    void aFolderAtTheRootOfADriveHoldsTheVolumesInsideIt();
    void anAbandonedScanKeepsWhatWasReadFromItsImages();
    void aTranscriptOverTheBoundIsCutWhereACharacterStarts();
    void aVectorIsKeptAtUnitLengthInHalfPrecisionAndAnOversizedOneIsRefused();
    void aSearchOfTranscriptsIsScopedAndFoldsDiacritics();
    void aDerivedResultFindsItsFileByPathRatherThanByWalkingTheVolume();
    void forgettingAVolumeTakesWhatWasReadFromItsImages();
    void aVolumeRecordsWhetherItsImagesWereRead();
    void withoutFullTextTheIndexOpensAndSaysTextSearchIsUnavailable();
    void filesUnderAFolderComeOneAtATimeAndOnlyThoseThatMayBeImages();

private:
    /// Rows of `table` in the file, asked on a connection of the test's own.
    qint64 rawCount(const QString& table) const;
    /// A transcript for `file` of `volume`, keyed as a scan would key it.
    static DerivedResult textFor(qint64 volume, const IndexedFile& file, const QString& text)
    {
        DerivedResult result;
        result.volumeId = volume;
        result.path = file.path;
        result.size = file.size;
        result.modifiedEpoch = file.modifiedEpoch;
        result.kind = DerivedKind::Text;
        result.revision = QStringLiteral("ppocr-test-1");
        result.text = text;
        return result;
    }
    IndexedFile makeFile(const QString& path, qint64 size = 0, bool isDir = false) const;
    /// A volume whose one finished scan holds `paths`.
    qint64 seedVolume(const QString& uri, const QStringList& paths);
    /// Writes rows into `volume` as one finished scan -- begun, filled and
    /// committed -- which is the only way anything becomes searchable.
    /// `options` is what the scan is recorded as having been asked for. Default
    /// for a test that does not care, stated for one that does.
    bool rescan(qint64 volume, const QList<IndexedFile>& rows, const ScanOptions& options = {});
    bool rescan(qint64 volume, const QStringList& paths);
    /// Rows in the table, whether or not a search can reach them.
    ///
    /// The whole arrangement rests on this differing from fileCount() while a
    /// scan is running, and a test that only ever asked fileCount() could not
    /// tell a row written and waiting from one never written at all.
    qint64 rowsInTable() const;
    /// The commonest query there is: one name to look for.
    static SearchQuery named(const QString& text)
    {
        SearchQuery query;
        query.add(SearchPredicate::name(text));
        return query;
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<IndexDatabase> m_db;
};

void TestIndexDatabase::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_db = std::make_unique<IndexDatabase>(QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite")));
    QVERIFY2(m_db->open().ok(), "index must open on a fresh path");
}

void TestIndexDatabase::cleanup()
{
    m_db.reset();
    m_dir.reset();
}

IndexedFile TestIndexDatabase::makeFile(const QString& path, qint64 size, bool isDir) const
{
    const VfsUri uri(QStringLiteral("file"), QString(), path);
    IndexedFile row;
    row.name = uri.fileName();
    row.path = uri.path();
    row.parentPath = uri.parent().path();
    row.extension = uri.suffix();
    row.isDir = isDir;
    row.size = size;
    row.modifiedEpoch = 1700000000;
    return row;
}

qint64 TestIndexDatabase::seedVolume(const QString& uri, const QStringList& paths)
{
    Result<qint64> volume = m_db->upsertVolume(VfsUri::fromString(uri), QStringLiteral("vol"));
    if (!volume.ok())
        return -1;
    return rescan(volume.value(), paths) ? volume.value() : -1;
}

bool TestIndexDatabase::rescan(qint64 volume, const QList<IndexedFile>& rows, const ScanOptions& options)
{
    const Result<qint64> scan = m_db->beginScan(volume);
    if (!scan.ok())
        return false;
    if (!m_db->insertBatch(volume, scan.value(), rows).ok())
        return false;
    return m_db->commitScan(volume, scan.value(), QDateTime::currentDateTime(), options).ok();
}

bool TestIndexDatabase::rescan(qint64 volume, const QStringList& paths)
{
    QList<IndexedFile> rows;
    rows.reserve(paths.size());
    for (const QString& path : paths)
        rows.append(makeFile(path));
    return rescan(volume, rows);
}

qint64 TestIndexDatabase::rowsInTable() const
{
    // Its own connection, deliberately: this asks the file what is in it
    // rather than asking the class under test what it will admit to.
    const QString name = QStringLiteral("raw_count");
    qint64 rows = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite")));
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(QStringLiteral("SELECT COUNT(*) FROM files")) && query.next())
                rows = query.value(0).toLongLong();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return rows;
}

void TestIndexDatabase::opensAndCreatesSchema()
{
    QVERIFY(m_db->isOpen());
    Result<QList<IndexVolume>> volumes = m_db->volumes();
    QVERIFY2(volumes.ok(), qPrintable(volumes.error().message));
    QVERIFY(volumes.value().isEmpty());
}

void TestIndexDatabase::reopeningIsIdempotent()
{
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));
    QVERIFY(seedVolume(QStringLiteral("file:///data"), { QStringLiteral("/data/a.txt") }) >= 0);
    m_db.reset();

    // Reopening an existing database must find the schema already applied and
    // the data intact -- this is the migration path every user will take.
    auto reopened = std::make_unique<IndexDatabase>(path);
    QVERIFY2(reopened->open().ok(), "reopening an existing index must succeed");
    Result<qint64> count = reopened->fileCount();
    QVERIFY(count.ok());
    QCOMPARE(count.value(), 1);
}

void TestIndexDatabase::upsertVolumeReturnsSameIdForSameRoot()
{
    const VfsUri root = VfsUri::fromString(QStringLiteral("sftp://nas/volume1"));
    Result<qint64> first = m_db->upsertVolume(root, QStringLiteral("NAS"));
    Result<qint64> second = m_db->upsertVolume(root, QStringLiteral("NAS again"));

    QVERIFY(first.ok());
    QVERIFY(second.ok());
    QCOMPARE(first.value(), second.value());
    QCOMPARE(m_db->volumes().value().size(), 1);
}

void TestIndexDatabase::insertBatchStoresRows()
{
    const qint64 volume = seedVolume(
        QStringLiteral("file:///data"), { QStringLiteral("/data/a.txt"), QStringLiteral("/data/b.txt") });
    QVERIFY(volume >= 0);

    QCOMPARE(m_db->fileCount(volume).value(), 2);
    // An empty batch is a legal no-op, not an error.
    QVERIFY(m_db->insertBatch(volume, 1, {}).ok());
    QCOMPARE(m_db->fileCount(volume).value(), 2);
}

void TestIndexDatabase::aWriteRefusedByAnotherConnectionSaysTheIndexWasLocked()
{
    // Every write failure in IndexDatabase arrives through one helper, and until
    // MOLE-306 it arrived as the driver's own text: "database is locked Unable to
    // fetch row" behind whatever the index was doing. A locked index is another
    // connection holding the file and waiting is the answer, which is a different
    // thing to be told than that the disk is full.
    //
    // Arranged with the equipment rather than by waiting: the index has the same
    // five-second busy timeout as the scratch store, and a suite that waits it out
    // once waits it out on every machine for ever. See tests/support/SqliteFaults.h.
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());

    QSqlDatabase writing = test::sqlite::connectionOn(path);
    QVERIFY2(writing.isValid(), "the index's connection has to be findable, or this case tests nothing");
    QVERIFY(test::sqlite::stopWaitingForLocks(writing));

    test::sqlite::WriteLock held(path);
    QVERIFY2(held.isHeld(), "the lock has to be taken, or the write below is unhindered");

    IndexedFile row;
    row.name = QStringLiteral("a.txt");
    row.path = QStringLiteral("/data/a.txt");
    row.parentPath = QStringLiteral("/data");
    row.extension = QStringLiteral("txt");
    const Result<void> written = m_db->insertBatch(volume.value(), 1, { row });

    QVERIFY2(!written.ok(), "a write into a locked index was reported as a write that landed");
    QVERIFY2(written.error().message.contains(QStringLiteral("locked by another connection")),
        qPrintable(written.error().message));
    QVERIFY2(!written.error().message.contains(QStringLiteral("Unable to fetch row")),
        qPrintable(written.error().message));
}

void TestIndexDatabase::aWriteThatRanOutOfRoomSaysWhatHappenedRatherThanNothing()
{
    // The fault found while writing the case above, and it is worse than the
    // wording it was about: every write failure in IndexDatabase reported the
    // connection's last error, and a *statement* that fails records its error on
    // itself. QSqlDatabase::lastError() is about opening, transactions and
    // commits, so for a failed INSERT it is empty -- and what a reader got was
    // "Inserting indexed file: " with nothing after the colon.
    //
    // Held with a failure that is not a locked database, so this case is about the
    // error arriving at all rather than about the sentence the other one asserts.
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());

    QSqlDatabase writing = test::sqlite::connectionOn(path);
    QVERIFY(writing.isValid());
    QVERIFY2(
        test::sqlite::capAtCurrentSize(writing), "the cap has to take, or the rows below are unhindered");

    QList<IndexedFile> rows;
    rows.reserve(3000);
    for (int i = 0; i < 3000; ++i) {
        IndexedFile row;
        row.name = QStringLiteral("file-%1-%2").arg(i).arg(QString(120, QLatin1Char('x')));
        row.path = QStringLiteral("/data/") + row.name;
        row.parentPath = QStringLiteral("/data");
        row.extension = QStringLiteral("txt");
        rows.append(row);
    }

    const Result<void> written = m_db->insertBatch(volume.value(), 1, rows);
    QVERIFY2(!written.ok(), "rows that did not fit were reported as rows that did");
    QVERIFY2(written.error().message.contains(QStringLiteral("disk is full")),
        qPrintable(written.error().message));
    // The shape of the old answer, spelled out so it cannot come back quietly.
    QVERIFY2(!written.error().message.endsWith(QStringLiteral(": ")), qPrintable(written.error().message));
}

void TestIndexDatabase::searchMatchesSubstring()
{
    QVERIFY(seedVolume(QStringLiteral("file:///data"),
                { QStringLiteral("/data/annual-report.pdf"), QStringLiteral("/data/notes.txt") })
        >= 0);

    SearchQuery query;
    query.add(SearchPredicate::name(QStringLiteral("report")));

    Result<QList<IndexSearchHit>> hits = m_db->search(query);
    QVERIFY2(hits.ok(), qPrintable(hits.error().message));
    QCOMPARE(hits.value().size(), 1);
    QCOMPARE(hits.value().first().name, QStringLiteral("annual-report.pdf"));
}

void TestIndexDatabase::searchIsCaseInsensitiveForNonAsciiByDefault()
{
    QVERIFY(seedVolume(QStringLiteral("file:///data"), { QStringLiteral("/data/ŁÓDŹ-raport.txt") }) >= 0);

    // SQLite's own NOCASE only folds ASCII, so this is the case that catches a
    // regression in the folded-name column.
    SearchQuery query;
    query.add(SearchPredicate::name(QStringLiteral("łódź")));

    Result<QList<IndexSearchHit>> hits = m_db->search(query);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);
}

void TestIndexDatabase::searchHonoursCaseSensitiveFlag()
{
    QVERIFY(seedVolume(QStringLiteral("file:///data"),
                { QStringLiteral("/data/Report.txt"), QStringLiteral("/data/report.txt") })
        >= 0);

    SearchQuery query;
    query.add(SearchPredicate::name(QStringLiteral("Report"), true));

    Result<QList<IndexSearchHit>> hits = m_db->search(query);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);
    QCOMPARE(hits.value().first().name, QStringLiteral("Report.txt"));
}

void TestIndexDatabase::searchFiltersByExtensionAndKind()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    QVERIFY(rescan(volume.value(),
        { makeFile(QStringLiteral("/data/a.pdf")), makeFile(QStringLiteral("/data/a.txt")),
            makeFile(QStringLiteral("/data/subdir"), 0, true) }));

    SearchQuery byExtension; // matching must not be case sensitive
    byExtension.add(SearchPredicate::extensions({ QStringLiteral("PDF") }));
    QCOMPARE(m_db->search(byExtension).value().size(), 1);

    SearchQuery filesOnly;
    filesOnly.add(SearchPredicate::kind(false));
    QCOMPARE(m_db->search(filesOnly).value().size(), 2);

    SearchQuery dirsOnly;
    dirsOnly.add(SearchPredicate::kind(true));
    QCOMPARE(m_db->search(dirsOnly).value().size(), 1);

    // Asking for what is a directory and also a file. Two criteria that cannot
    // both hold answer with nothing, rather than with everything.
    SearchQuery neither;
    neither.add(SearchPredicate::kind(true));
    neither.add(SearchPredicate::kind(false));
    QVERIFY(m_db->search(neither).value().isEmpty());
}

void TestIndexDatabase::searchFiltersBySize()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    QVERIFY(rescan(volume.value(),
        { makeFile(QStringLiteral("/data/small.bin"), 100),
            makeFile(QStringLiteral("/data/big.bin"), 10'000) }));

    SearchQuery large;
    large.add(SearchPredicate::minSize(1000));
    QCOMPARE(m_db->search(large).value().size(), 1);
    QCOMPARE(m_db->search(large).value().first().name, QStringLiteral("big.bin"));

    SearchQuery small;
    small.add(SearchPredicate::maxSize(1000));
    QCOMPARE(m_db->search(small).value().size(), 1);
    QCOMPARE(m_db->search(small).value().first().name, QStringLiteral("small.bin"));
}

void TestIndexDatabase::searchScopesToVolume()
{
    const qint64 first = seedVolume(QStringLiteral("file:///one"), { QStringLiteral("/one/shared.txt") });
    const qint64 second = seedVolume(QStringLiteral("file:///two"), { QStringLiteral("/two/shared.txt") });
    QVERIFY(first >= 0 && second >= 0);

    SearchQuery all;
    all.add(SearchPredicate::name(QStringLiteral("shared")));
    QCOMPARE(m_db->search(all).value().size(), 2);

    SearchQuery scoped = all;
    scoped.volumeId = second;
    QCOMPARE(m_db->search(scoped).value().size(), 1);
    QCOMPARE(m_db->search(scoped).value().first().uri, QStringLiteral("file:///two/shared.txt"));
}

void TestIndexDatabase::searchRespectsLimit()
{
    QStringList paths;
    for (int i = 0; i < 50; ++i)
        paths.append(QStringLiteral("/data/file%1.txt").arg(i));
    QVERIFY(seedVolume(QStringLiteral("file:///data"), paths) >= 0);

    SearchQuery query;
    query.limit = 10;
    QCOMPARE(m_db->search(query).value().size(), 10);
}

/// The limit used to be applied before the folder was.
///
/// The query sorts by name and stops at the limit; everything SQL cannot state
/// is applied to those rows afterwards. A folder is one of the things SQL *can*
/// state -- MOLE-340 gave it a clause -- and this case is what holds it there,
/// because the fault it prevents is the headline use of the index: searching
/// inside /photos/2024 on a volume of seven hundred thousand rows answered from
/// the alphabetically first ten thousand names of the whole volume, possibly
/// none of which are in that folder, and said so with a confident count. See
/// MOLE-371.
void TestIndexDatabase::aFolderScopedSearchIsNotDecidedByTheFirstTenThousandNamesOnTheVolume()
{
    // Twenty rows that sort before the five wanted ones, in a folder nobody
    // asked about. `aaa` before `zzz`, so a limit of five takes only the first.
    QStringList paths;
    for (int i = 0; i < 20; ++i)
        paths.append(QStringLiteral("/data/other/aaa-%1.txt").arg(i, 2, 10, QLatin1Char('0')));
    for (int i = 0; i < 5; ++i)
        paths.append(QStringLiteral("/data/wanted/zzz-%1.txt").arg(i));
    QVERIFY(seedVolume(QStringLiteral("file:///data"), paths) >= 0);

    SearchQuery query;
    query.limit = 5;
    query.add(SearchPredicate::underPath(QStringLiteral("file:///data/wanted")));

    const Result<QList<IndexSearchHit>> hits = m_db->search(query);
    QVERIFY2(hits.ok(), qPrintable(hits.error().message));
    QCOMPARE(hits.value().size(), 5);
    for (const IndexSearchHit& hit : hits.value()) {
        QVERIFY2(hit.uri.contains(QStringLiteral("/data/wanted/")),
            qPrintable(QStringLiteral("%1 is not in the folder that was asked about").arg(hit.uri)));
    }
}

/// A date is a column, and the query is where it is answered.
///
/// It used to sit in the remainder and be applied to whatever the capped rows
/// happened to be. ADR-0036 deferred the clause "until the form that asks for
/// dates arrives"; the form arrived and mtime went on being unread. See
/// MOLE-371.
void TestIndexDatabase::aModificationDateIsAnsweredByTheQuery()
{
    constexpr qint64 kOld = 1000000000; // 2001
    constexpr qint64 kNew = 1700000000; // 2023

    QList<IndexedFile> rows;
    for (int i = 0; i < 20; ++i) {
        IndexedFile old = makeFile(QStringLiteral("/data/aaa-%1.txt").arg(i, 2, 10, QLatin1Char('0')));
        old.modifiedEpoch = kOld;
        rows.append(old);
    }
    for (int i = 0; i < 3; ++i) {
        IndexedFile fresh = makeFile(QStringLiteral("/data/zzz-%1.txt").arg(i));
        fresh.modifiedEpoch = kNew;
        rows.append(fresh);
    }

    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    QVERIFY(rescan(volume.value(), rows));

    // A limit that the old rows alone would fill, so the answer can only be
    // right if the date narrowed the query rather than its results.
    SearchQuery recent;
    recent.limit = 5;
    recent.add(SearchPredicate::modifiedAfter(kNew - 1));

    const Result<QList<IndexSearchHit>> hits = m_db->search(recent);
    QVERIFY2(hits.ok(), qPrintable(hits.error().message));
    QCOMPARE(hits.value().size(), 3);
    for (const IndexSearchHit& hit : hits.value())
        QCOMPARE(hit.modifiedEpoch, kNew);

    // And the other way round, where a row with no date recorded answers
    // "before" rather than "after" -- as an invalid QDateTime does for a walk.
    SearchQuery before;
    before.add(SearchPredicate::modifiedBefore(kOld + 1));
    QCOMPARE(m_db->search(before).value().size(), 20);
}

void TestIndexDatabase::searchReturnsResolvableUris()
{
    QVERIFY(seedVolume(QStringLiteral("sftp://nas/volume1"), { QStringLiteral("/volume1/deep/a.txt") }) >= 0);

    SearchQuery query;
    query.add(SearchPredicate::name(QStringLiteral("a.txt")));
    Result<QList<IndexSearchHit>> hits = m_db->search(query);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);

    // A hit has to carry enough information to open the file on its backend,
    // scheme and authority included.
    const VfsUri uri = VfsUri::fromString(hits.value().first().uri);
    QCOMPARE(uri.scheme(), QStringLiteral("sftp"));
    QCOMPARE(uri.authority(), QStringLiteral("nas"));
    QCOMPARE(uri.path(), QStringLiteral("/volume1/deep/a.txt"));
}

/// What a search may see while a scan is running, which is the whole point of
/// there being a generation on the row at all.
void TestIndexDatabase::rowsFromAnUnfinishedScanAreNotVisible()
{
    const qint64 volume = seedVolume(QStringLiteral("file:///data"), { QStringLiteral("/data/settled.txt") });
    QVERIFY(volume >= 0);

    const Result<qint64> scan = m_db->beginScan(volume);
    QVERIFY2(scan.ok(), qPrintable(scan.error().message));
    QVERIFY(m_db->insertBatch(volume, scan.value(), { makeFile(QStringLiteral("/data/arriving.txt")) }).ok());

    // Written, and belonging to no volume yet: in the table, out of every answer.
    QCOMPARE(rowsInTable(), 2);
    QCOMPARE(m_db->fileCount(volume).value(), 1);

    QVERIFY2(m_db->search(named(QStringLiteral("arriving"))).value().isEmpty(),
        "a scan in progress answered a search");
    QCOMPARE(m_db->search(named(QStringLiteral("settled"))).value().size(), 1);

    const QDateTime when = QDateTime::fromSecsSinceEpoch(1700000000);
    QVERIFY(m_db->commitScan(volume, scan.value(), when, ScanOptions {}).ok());

    // And the swap is total in both directions: what arrived is the contents,
    // what it replaced is gone rather than lingering alongside it.
    QCOMPARE(rowsInTable(), 1);
    QCOMPARE(m_db->fileCount(volume).value(), 1);
    QCOMPARE(m_db->search(named(QStringLiteral("arriving"))).value().size(), 1);
    QVERIFY(m_db->search(named(QStringLiteral("settled"))).value().isEmpty());
}

void TestIndexDatabase::anAbandonedScanLeavesThePreviousContents()
{
    const qint64 volume = seedVolume(QStringLiteral("file:///data"), { QStringLiteral("/data/settled.txt") });
    QVERIFY(volume >= 0);
    const IndexVolume before = m_db->volumes().value().first();

    const Result<qint64> scan = m_db->beginScan(volume);
    QVERIFY(scan.ok());
    QVERIFY(m_db->insertBatch(volume, scan.value(), { makeFile(QStringLiteral("/data/arriving.txt")) }).ok());
    QVERIFY(m_db->abandonScan(volume, scan.value()).ok());

    QCOMPARE(rowsInTable(), 1);
    QCOMPARE(m_db->fileCount(volume).value(), 1);
    SearchQuery query;
    query.add(SearchPredicate::name(QStringLiteral("settled")));
    QCOMPARE(m_db->search(query).value().size(), 1);

    // Nothing about the volume moved either: an abandoned scan is one that did
    // not happen, so the last one that did is still the last one.
    const IndexVolume after = m_db->volumes().value().first();
    QCOMPARE(after.fileCount, before.fileCount);
    QCOMPARE(after.lastScan, before.lastScan);
}

/// Handed the generation the volume is actually serving, abandoning must be a
/// no-op. It is a tidy-up, and a tidy-up able to empty a 4 TB index is exactly
/// the fault the generations were added to remove.
void TestIndexDatabase::abandoningTheVolumesOwnScanDoesNothing()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    const Result<qint64> scan = m_db->beginScan(volume.value());
    QVERIFY(scan.ok());
    QVERIFY(
        m_db->insertBatch(volume.value(), scan.value(), { makeFile(QStringLiteral("/data/a.txt")) }).ok());
    QVERIFY(
        m_db->commitScan(volume.value(), scan.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());

    QVERIFY(m_db->abandonScan(volume.value(), scan.value()).ok());
    QCOMPARE(m_db->fileCount(volume.value()).value(), 1);
    QCOMPARE(rowsInTable(), 1);
}

/// A scan killed with the process commits nothing and abandons nothing: no
/// error path ran. Its rows are invisible for ever, so the next scan of the
/// volume sweeps them out -- otherwise the file grows by a dead scan each time.
void TestIndexDatabase::aScanNothingFinishedIsSweptUpByTheNext()
{
    const qint64 volume = seedVolume(QStringLiteral("file:///data"), { QStringLiteral("/data/settled.txt") });
    QVERIFY(volume >= 0);

    const Result<qint64> lost = m_db->beginScan(volume);
    QVERIFY(lost.ok());
    QVERIFY(m_db->insertBatch(volume, lost.value(),
                    { makeFile(QStringLiteral("/data/x.txt")), makeFile(QStringLiteral("/data/y.txt")) })
                .ok());
    QCOMPARE(rowsInTable(), 3);

    const Result<qint64> next = m_db->beginScan(volume);
    QVERIFY(next.ok());
    QVERIFY2(next.value() != lost.value(), "a second scan reused the generation of the first");
    QCOMPARE(rowsInTable(), 1); // the settled row, and nothing the lost scan wrote

    // And the contents it was going to replace are still the contents.
    QCOMPARE(m_db->fileCount(volume).value(), 1);
}

void TestIndexDatabase::aRescanTouchesOnlyItsOwnVolume()
{
    const qint64 first = seedVolume(QStringLiteral("file:///one"), { QStringLiteral("/one/a.txt") });
    const qint64 second = seedVolume(QStringLiteral("file:///two"), { QStringLiteral("/two/b.txt") });
    QVERIFY(first >= 0 && second >= 0);

    QVERIFY(rescan(first, QStringList { QStringLiteral("/one/c.txt") }));
    QCOMPARE(m_db->fileCount(first).value(), 1);
    QCOMPARE(m_db->fileCount(second).value(), 1);
    // The volume row itself survives so a rescan reuses the same id.
    QCOMPARE(m_db->volumes().value().size(), 2);

    QCOMPARE(m_db->search(named(QStringLiteral("b.txt"))).value().size(), 1);
    QVERIFY(m_db->search(named(QStringLiteral("a.txt"))).value().isEmpty());
}

void TestIndexDatabase::removeVolumeDropsEverything()
{
    const qint64 volume = seedVolume(QStringLiteral("file:///one"), { QStringLiteral("/one/a.txt") });
    QVERIFY(volume >= 0);

    QVERIFY(m_db->removeVolume(volume).ok());
    QVERIFY(m_db->volumes().value().isEmpty());
    QCOMPARE(m_db->fileCount().value(), 0);
}

void TestIndexDatabase::commitScanRecordsTheCountAndTheTime()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///one")), QStringLiteral("vol"));
    QVERIFY(volume.ok());

    const Result<qint64> scan = m_db->beginScan(volume.value());
    QVERIFY(scan.ok());
    QVERIFY(m_db->insertBatch(volume.value(), scan.value(),
                    { makeFile(QStringLiteral("/one/a.txt")), makeFile(QStringLiteral("/one/b.txt")) })
                .ok());

    // The volume says nothing has been scanned until the scan is committed --
    // a date on it is a claim that what it holds is that old, and while a scan
    // is running the claim would be for contents nobody can see yet.
    QVERIFY(!m_db->volumes().value().first().lastScan.isValid());
    QCOMPARE(m_db->volumes().value().first().fileCount, 0);

    const QDateTime when = QDateTime::fromSecsSinceEpoch(1700000000);
    QVERIFY(m_db->commitScan(volume.value(), scan.value(), when, ScanOptions {}).ok());

    const QList<IndexVolume> volumes = m_db->volumes().value();
    QCOMPARE(volumes.size(), 1);
    QCOMPARE(volumes.first().fileCount, 2);
    QCOMPARE(volumes.first().lastScan, when);
}

/// An index a user already has, opened by a version that knows about
/// generations. Both columns default to nought, which is what every row and
/// every volume in it already reads as -- so it stays visible in full. Getting
/// this wrong empties every index in the world on upgrade, silently.
void TestIndexDatabase::anIndexWrittenBeforeGenerationsStaysVisible()
{
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("old.sqlite"));
    const QString name = QStringLiteral("schema_one");
    {
        // The schema exactly as version 1 shipped it, written by hand: the
        // migration cannot be tested against a database the migration built.
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("CREATE TABLE volumes (id INTEGER PRIMARY KEY AUTOINCREMENT, "
                                          "root_uri TEXT NOT NULL UNIQUE, label TEXT NOT NULL, "
                                          "last_scan INTEGER, file_count INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE files (id INTEGER PRIMARY KEY AUTOINCREMENT, volume_id INTEGER NOT NULL "
            "REFERENCES volumes(id) ON DELETE CASCADE, name TEXT NOT NULL, name_folded TEXT NOT NULL, "
            "path TEXT NOT NULL, parent_path TEXT NOT NULL, extension TEXT, "
            "is_dir INTEGER NOT NULL DEFAULT 0, size INTEGER NOT NULL DEFAULT 0, "
            "mtime INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(query.exec(QStringLiteral(
            "INSERT INTO volumes (root_uri, label, last_scan, file_count) VALUES ('file:///old', 'old', "
            "1700000000, 2)")));
        QVERIFY(query.exec(QStringLiteral(
            "INSERT INTO files (volume_id, name, name_folded, path, parent_path, extension) VALUES "
            "(1, 'kept.txt', 'kept.txt', '/old/kept.txt', '/old', 'txt'), "
            "(1, 'also.txt', 'also.txt', '/old/also.txt', '/old', 'txt')")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=1")));
    }
    QSqlDatabase::removeDatabase(name);

    IndexDatabase upgraded(path);
    QVERIFY2(upgraded.open().ok(), "an index from the previous schema must still open");

    QCOMPARE(upgraded.fileCount().value(), 2);
    SearchQuery query;
    query.add(SearchPredicate::name(QStringLiteral("kept")));
    QCOMPARE(upgraded.search(query).value().size(), 1);
    QCOMPARE(upgraded.volumes().value().first().fileCount, 2);

    // And it can still be rescanned, which is where its rows finally get a
    // generation of their own.
    const qint64 volume = upgraded.volumes().value().first().id;
    const Result<qint64> scan = upgraded.beginScan(volume);
    QVERIFY(scan.ok());
    QVERIFY(upgraded.insertBatch(volume, scan.value(), { makeFile(QStringLiteral("/old/new.txt")) }).ok());
    QCOMPARE(upgraded.fileCount().value(), 2); // still the old two, mid-scan
    QVERIFY(upgraded.commitScan(volume, scan.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());
    QCOMPARE(upgraded.fileCount().value(), 1);
}

/// A migration that died half way used to make the index unopenable for ever.
///
/// Each block ran in its own committed transaction and `PRAGMA user_version` was
/// written once, after all of them. A failure in block 3 -- a disk that filled
/// mid-migration, the MOLE-306 class -- left the version at 0 with blocks 1 and
/// 2 already applied. The next open re-ran block 2, `ALTER TABLE files ADD
/// COLUMN generation` failed with "duplicate column name", and every open from
/// then on failed at "Applying migration 2" until the user deleted the file.
///
/// So the file here is exactly that wreckage, built by hand: version 0 with the
/// generation columns already there. It cannot be produced by the migration
/// under test, which is the point of writing it out.
void TestIndexDatabase::anIndexInterruptedHalfWayUpTheSchemaOpensAgain()
{
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("half-migrated.sqlite"));
    const QString name = QStringLiteral("half_migrated");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE volumes (id INTEGER PRIMARY KEY AUTOINCREMENT, root_uri TEXT NOT NULL UNIQUE, "
            "label TEXT NOT NULL, last_scan INTEGER, file_count INTEGER NOT NULL DEFAULT 0, "
            "generation INTEGER NOT NULL DEFAULT 0, next_generation INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE files (id INTEGER PRIMARY KEY AUTOINCREMENT, volume_id INTEGER NOT NULL "
            "REFERENCES volumes(id) ON DELETE CASCADE, name TEXT NOT NULL, name_folded TEXT NOT NULL, "
            "path TEXT NOT NULL, parent_path TEXT NOT NULL, extension TEXT, "
            "is_dir INTEGER NOT NULL DEFAULT 0, size INTEGER NOT NULL DEFAULT 0, "
            "mtime INTEGER NOT NULL DEFAULT 0, generation INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(query.exec(QStringLiteral(
            "INSERT INTO volumes (root_uri, label, last_scan, file_count) VALUES ('file:///half', 'half', "
            "1700000000, 1)")));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO files (volume_id, name, name_folded, path, parent_path, extension) "
                           "VALUES (1, 'kept.txt', 'kept.txt', '/half/kept.txt', '/half', 'txt')")));
        // The part that makes it wreckage rather than an old index: the columns
        // are there and nothing recorded that they are.
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=0")));
    }
    QSqlDatabase::removeDatabase(name);

    IndexDatabase recovered(path);
    const Result<void> opened = recovered.open();
    QVERIFY2(opened.ok(), qPrintable(opened.ok() ? QString() : opened.error().message));
    QCOMPARE(recovered.fileCount().value(), 1);

    // And it really is up to date afterwards, rather than opening and stopping.
    QCOMPARE(recovered.pragmaValue(QStringLiteral("user_version")).toInt(), IndexDatabase::kSchemaVersion);
    const qint64 volume = recovered.volumes().value().first().id;
    QVERIFY(recovered.beginScan(volume).ok());
}

/// A file from the future is refused, not written to.
///
/// It used to be accepted without a word -- unlike the credential store, which
/// has said so since it shipped -- and then written to on a schema this build
/// does not understand. See ADR-0093.
void TestIndexDatabase::anIndexFromANewerBuildIsRefusedRatherThanWrittenTo()
{
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("from-the-future.sqlite"));
    {
        IndexDatabase current(path);
        QVERIFY(current.open().ok());
        QVERIFY(
            current.upsertVolume(VfsUri::fromString(QStringLiteral("file:///later")), QStringLiteral("later"))
                .ok());
    }
    const QString name = QStringLiteral("from_the_future");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=99")));
        db.close();
    }
    QSqlDatabase::removeDatabase(name);

    IndexDatabase older(path);
    const Result<void> opened = older.open();
    QVERIFY2(!opened.ok(), "an index written by a newer build was opened and would have been written to");
    QCOMPARE(opened.error().code, VfsError::NotSupported);
    QVERIFY2(
        opened.error().message.contains(QStringLiteral("newer version")), qPrintable(opened.error().message));
}

/// WAL on the connection a scan writes through, not just on the one open() made.
///
/// `PRAGMA journal_mode=WAL` was executed and its answer thrown away. An index
/// on a filesystem that will not have it ran in rollback-journal mode instead,
/// readers queued behind writers, and the whole of ADR-0065 was undone with
/// nothing said. The claim has to be made from a pool thread, because that is
/// where a scan writes from and a connection carries its own settings.
void TestIndexDatabase::everyThreadsConnectionIsInWalMode()
{
    QCOMPARE(m_db->pragmaValue(QStringLiteral("journal_mode")).toLower(), QStringLiteral("wal"));

    QString journal;
    int timeout = 0;
    std::thread worker([&] {
        journal = m_db->pragmaValue(QStringLiteral("journal_mode")).toLower();
        timeout = m_db->pragmaValue(QStringLiteral("busy_timeout")).toInt();
    });
    worker.join();

    QCOMPARE(journal, QStringLiteral("wal"));
    QCOMPARE(timeout, 5000);
}

/// A pool thread that touched the index and then expired used to leave its
/// connection behind for the rest of the session.
///
/// The registry was keyed on QThread*, and a stale entry was erased from the
/// hash without QSqlDatabase::removeDatabase() -- so close() could not see it
/// either. A long session accumulated an open handle per expired thread, each
/// with its page cache and its -shm mapping, and Qt printed "requested database
/// does not belong to the calling thread" every time an address came round
/// again.
void TestIndexDatabase::aConnectionGoesWhenTheThreadThatOpenedItDoes()
{
    const QStringList before = QSqlDatabase::connectionNames();

    QThread worker;
    QObject context;
    context.moveToThread(&worker);
    QObject::connect(&worker, &QThread::started, &context, [this] {
        // Anything that opens this thread's connection will do.
        m_db->pragmaValue(QStringLiteral("journal_mode"));
    });
    worker.start();
    QVERIFY(waitFor([&] { return QSqlDatabase::connectionNames().size() > before.size(); }, 5000));

    worker.quit();
    QVERIFY(worker.wait(5000));

    QVERIFY2(waitFor([&] { return QSqlDatabase::connectionNames().size() == before.size(); }, 5000),
        qPrintable(QSqlDatabase::connectionNames().join(QLatin1Char(' '))));
}

/// Metadata is the one thing worth indexing precisely because the contents are
/// not: a camera and a date taken are a few dozen bytes where the photograph is
/// eight megabytes.
void TestIndexDatabase::whatAFileSaysAboutItselfIsStoredAndAskedFor()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///photos")), QStringLiteral("vol"));
    QVERIFY(volume.ok());

    IndexedFile canon = makeFile(QStringLiteral("/photos/a.jpg"));
    canon.facts = { SearchFact { QStringLiteral("image.camera"), QStringLiteral("Canon EOS 5D"), 0, false },
        SearchFact { QStringLiteral("image.iso"), QStringLiteral("ISO 400"), 400, true } };
    IndexedFile nikon = makeFile(QStringLiteral("/photos/b.jpg"));
    nikon.facts = { SearchFact { QStringLiteral("image.camera"), QStringLiteral("Nikon Z6"), 0, false },
        SearchFact { QStringLiteral("image.iso"), QStringLiteral("ISO 3200"), 3200, true } };
    IndexedFile plain = makeFile(QStringLiteral("/photos/notes.txt"));

    QVERIFY(rescan(volume.value(), { canon, nikon, plain }));

    // Text, folded, and only the file that said it.
    SearchQuery byCamera;
    byCamera.add(SearchPredicate::metadataIs(QStringLiteral("image.camera"), QStringLiteral("canon")));
    QCOMPARE(m_db->search(byCamera).value().size(), 1);
    QCOMPARE(m_db->search(byCamera).value().first().name, QStringLiteral("a.jpg"));

    // A range, which is what the number column exists for.
    SearchQuery fast;
    fast.add(SearchPredicate::metadataAtLeast(QStringLiteral("image.iso"), 1000));
    QCOMPARE(m_db->search(fast).value().size(), 1);
    QCOMPARE(m_db->search(fast).value().first().name, QStringLiteral("b.jpg"));

    SearchQuery slow;
    slow.add(SearchPredicate::metadataAtMost(QStringLiteral("image.iso"), 1000));
    QCOMPARE(m_db->search(slow).value().size(), 1);
    QCOMPARE(m_db->search(slow).value().first().name, QStringLiteral("a.jpg"));

    // A file that says nothing is not a file that says everything.
    SearchQuery anyCamera;
    anyCamera.add(SearchPredicate::metadataIs(QStringLiteral("image.camera"), QStringLiteral("o")));
    QCOMPARE(m_db->search(anyCamera).value().size(), 2);

    // A value that is not ASCII. Facts were stored once and folded at query time
    // by SQLite's lower(), which folds ASCII only in Qt's bundled build, against
    // a term folded by foldForSearch(), which does not -- so the walk matched and
    // the index did not. Names are stored twice for exactly this reason and facts
    // now are too. See MOLE-372.
    IndexedFile polish = makeFile(QStringLiteral("/photos/c.jpg"));
    polish.facts
        = { SearchFact { QStringLiteral("doc.author"), QString::fromUtf8("\u0141ukasz Gajos"), 0, false } };
    QVERIFY(rescan(volume.value(), { canon, nikon, plain, polish }));

    SearchQuery byAuthor;
    byAuthor.add(SearchPredicate::metadataIs(QStringLiteral("doc.author"), QString::fromUtf8("\u0142ukasz")));
    QCOMPARE(m_db->search(byAuthor).value().size(), 1);
    QCOMPARE(m_db->search(byAuthor).value().first().name, QStringLiteral("c.jpg"));

    // And exactly as typed, which is the other half of the same column pair.
    SearchQuery exactly;
    SearchPredicate cased
        = SearchPredicate::metadataIs(QStringLiteral("doc.author"), QString::fromUtf8("\u0141ukasz"));
    cased.caseSensitive = true;
    exactly.add(cased);
    QCOMPARE(m_db->search(exactly).value().size(), 1);

    SearchQuery wrongCase;
    SearchPredicate lowered
        = SearchPredicate::metadataIs(QStringLiteral("doc.author"), QString::fromUtf8("\u0142ukasz"));
    lowered.caseSensitive = true;
    wrongCase.add(lowered);
    QVERIFY(m_db->search(wrongCase).value().isEmpty());

    // A negation, as NOT EXISTS. The clause read only the key, the match and the
    // value while the planner pushed it down whatever the flags, so the index
    // used to return the inverse of the walk -- on a criterion that can feed a
    // chain that deletes.
    SearchQuery notCanon;
    SearchPredicate negated
        = SearchPredicate::metadataIs(QStringLiteral("image.camera"), QStringLiteral("canon"));
    negated.negate = true;
    notCanon.add(negated);
    const QStringList without = [&] {
        // The Result is held in a local: `search(q).value()` as a range
        // expression is a reference into a temporary that has already gone.
        const Result<QList<IndexSearchHit>> hits = m_db->search(notCanon);
        QStringList names;
        for (const IndexSearchHit& hit : hits.value())
            names.append(hit.name);
        names.sort();
        return names;
    }();
    QCOMPARE(without,
        QStringList({ QStringLiteral("b.jpg"), QStringLiteral("c.jpg"), QStringLiteral("notes.txt") }));

    // Back to the three the rest of this case is about.
    QVERIFY(rescan(volume.value(), { canon, nikon, plain }));

    // And the index answers it rather than handing it back to be checked.
    QVERIFY(planSearch(byCamera, SearchSource::Index).pushedDownEverything());
    QVERIFY(planSearch(fast, SearchSource::Index).pushedDownEverything());

    // A rescan replaces the facts with the rows they belong to.
    QVERIFY(rescan(volume.value(), { plain }));
    QVERIFY(m_db->search(byCamera).value().isEmpty());
    QCOMPARE(rowsInTable(), 1);
}

/// A file inside an archive does not live on the volume's own scheme, and
/// rebuilding its uri from the volume's would put it loose on the disk.
void TestIndexDatabase::aRowInsideAContainerKeepsItsOwnAddress()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());

    IndexedFile loose = makeFile(QStringLiteral("/data/notes.txt"));
    IndexedFile member = makeFile(QStringLiteral("/inside.txt"));
    member.uri = QStringLiteral("archive://%2Fdata%2Fbackup.zip/inside.txt");

    QVERIFY(rescan(volume.value(), { loose, member }));

    SearchQuery all;
    all.add(SearchPredicate::name(QStringLiteral(".txt")));
    // Held in a local: Result hands back a reference into itself, so ranging
    // over the value of a temporary reads memory that has already gone.
    const Result<QList<IndexSearchHit>> found = m_db->search(all);
    QVERIFY(found.ok());
    QStringList uris;
    for (const IndexSearchHit& hit : found.value())
        uris.append(hit.uri);
    uris.sort();

    QCOMPARE(uris.size(), 2);
    QCOMPARE(uris.at(0), QStringLiteral("archive://%2Fdata%2Fbackup.zip/inside.txt"));
    QCOMPARE(uris.at(1), QStringLiteral("file:///data/notes.txt"));
}

/// A member is somewhere, and where it is is inside the folder holding its
/// container.
///
/// The `Under` criterion used to be answered nowhere near the index: it was
/// evaluated in memory against the row's uri, and a member's uri is on the
/// archive's own authority -- `archive://%2Fdata%2Fbackup.zip/inside.txt` is
/// under nothing at all as far as a string prefix is concerned. So searching a
/// folder could never return anything inside an archive in it, however
/// thoroughly the scan had recorded it. It is answered on the path column now,
/// which is the one column that says where a row really sits.
void TestIndexDatabase::aFolderScopedSearchFindsWhatIsInsideAnArchiveInThatFolder()
{
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());

    IndexedFile here = makeFile(QStringLiteral("/data/reports/loose.txt"));
    IndexedFile member = makeFile(QStringLiteral("/data/reports/backup.zip!/inside.txt"));
    member.name = QStringLiteral("inside.txt");
    member.parentPath = QStringLiteral("/data/reports/backup.zip");
    member.uri = QStringLiteral("archive://%2Fdata%2Freports%2Fbackup.zip/inside.txt");
    IndexedFile elsewhere = makeFile(QStringLiteral("/data/other/loose.txt"));

    QVERIFY(rescan(volume.value(), { here, member, elsewhere }));

    const auto namesUnder = [this](const QString& folder) {
        SearchQuery query;
        query.add(SearchPredicate::underPath(folder));
        const Result<QList<IndexSearchHit>> found = m_db->search(query);
        QStringList names;
        if (!found.ok())
            return names;
        for (const IndexSearchHit& hit : found.value())
            names.append(hit.name);
        names.sort();
        return names;
    };

    QCOMPARE(namesUnder(QStringLiteral("file:///data/reports")),
        QStringList({ QStringLiteral("inside.txt"), QStringLiteral("loose.txt") }));
    // And the scope still means something: the other folder's file is not in it.
    QCOMPARE(namesUnder(QStringLiteral("file:///data/other")), QStringList { QStringLiteral("loose.txt") });
    // The archive itself is a folder to look in as much as any other name is.
    QCOMPARE(namesUnder(QStringLiteral("file:///data/reports/backup.zip")),
        QStringList { QStringLiteral("inside.txt") });
}

/// A carry that could not be written has to say so, because the caller acts on
/// the answer.
///
/// ScanTask reads this result to decide whether the subtree it just skipped is
/// safely in the new generation. A failure reported as a count of zero would be
/// indistinguishable from an empty folder -- and the scan would go on to commit
/// a generation the subtree is missing from.
void TestIndexDatabase::carryingASubtreeForwardIntoALockedIndexSaysSoRatherThanCarryingNothing()
{
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));
    const qint64 volume = seedVolume(QStringLiteral("file:///data"),
        { QStringLiteral("/data/steady"), QStringLiteral("/data/steady/kept.txt") });
    QVERIFY(volume >= 0);

    QSqlDatabase writing = test::sqlite::connectionOn(path);
    QVERIFY2(writing.isValid(), "the index's connection has to be findable, or this case tests nothing");
    QVERIFY(test::sqlite::stopWaitingForLocks(writing));

    const Result<qint64> generation = m_db->beginScan(volume);
    QVERIFY(generation.ok());

    test::sqlite::WriteLock held(path);
    QVERIFY2(held.isHeld(), "the lock has to be taken, or the carry below is unhindered");

    const Result<qint64> carried
        = m_db->carryForward(volume, generation.value(), QStringLiteral("/data/steady"));

    QVERIFY2(!carried.ok(), "a carry into a locked index was reported as a carry of nothing");
}

/// The migration every user takes, from the schema the generations arrived in.
void TestIndexDatabase::anIndexWrittenBeforeFactsMigratesWithoutLosingARow()
{
    const qint64 volume = seedVolume(
        QStringLiteral("file:///data"), { QStringLiteral("/data/a.txt"), QStringLiteral("/data/b.txt") });
    QVERIFY(volume >= 0);
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));
    m_db.reset();

    // Wound back to the schema before this one, the way a database written by
    // the previous version really is.
    const QString name = QStringLiteral("wound_back");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("DROP TABLE IF EXISTS file_facts")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=2")));
        // Nor did it record what a scan was asked for. A column left behind here
        // would make the migration that adds it fail, which is not what a
        // database written by the previous version looks like.
        for (const QString& column : { QStringLiteral("scan_incremental"), QStringLiteral("scan_metadata"),
                 QStringLiteral("scan_archives") }) {
            QVERIFY(query.exec(QStringLiteral("ALTER TABLE volumes DROP COLUMN %1").arg(column)));
        }
        // Version 2 had no `uri` column either; SQLite cannot drop one, so the
        // table is rebuilt the way the previous schema really had it.
        QVERIFY(query.exec(QStringLiteral("CREATE TABLE files_v2 AS SELECT id, volume_id, generation, "
                                          "name, name_folded, path, parent_path, extension, is_dir, "
                                          "size, mtime FROM files")));
        QVERIFY(query.exec(QStringLiteral("DROP TABLE files")));
        QVERIFY(query.exec(QStringLiteral("ALTER TABLE files_v2 RENAME TO files")));
    }
    QSqlDatabase::removeDatabase(name);

    auto upgraded = std::make_unique<IndexDatabase>(path);
    QVERIFY2(upgraded->open().ok(), "an index from the previous schema must still open");
    QCOMPARE(upgraded->fileCount().value(), 2);
    QCOMPARE(upgraded->search(named(QStringLiteral("a.txt"))).value().size(), 1);

    // And opening it a second time changes nothing.
    upgraded.reset();
    auto again = std::make_unique<IndexDatabase>(path);
    QVERIFY(again->open().ok());
    QCOMPARE(again->fileCount().value(), 2);
}

/// Two indexes over two trees, one of which can answer a question about a camera
/// and one of which cannot, are different things and used to be
/// indistinguishable -- factKeys() is a proxy and cannot tell "scanned without
/// metadata" from "scanned with it over files that carry none". See MOLE-229.
void TestIndexDatabase::aVolumeRemembersWhatKindOfScanBuiltIt()
{
    const Result<qint64> photos
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///photos")), QStringLiteral("photos"));
    const Result<qint64> plain
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///plain")), QStringLiteral("plain"));
    QVERIFY(photos.ok());
    QVERIFY(plain.ok());

    ScanOptions everything;
    everything.incremental = true;
    everything.metadata = true;
    everything.archives = true;
    QVERIFY(rescan(photos.value(), { makeFile(QStringLiteral("/photos/a.jpg")) }, everything));
    QVERIFY(rescan(plain.value(), { makeFile(QStringLiteral("/plain/a.txt")) }, ScanOptions {}));

    const QList<IndexVolume> volumes = m_db->volumes().value();
    QCOMPARE(volumes.size(), 2);
    const auto found = [&volumes](const QString& label) {
        for (const IndexVolume& volume : volumes) {
            if (volume.label == label)
                return volume;
        }
        return IndexVolume {};
    };

    const IndexVolume rich = found(QStringLiteral("photos"));
    QVERIFY(rich.scan.has_value());
    QVERIFY(rich.scan->metadata);
    QVERIFY(rich.scan->archives);
    QVERIFY(rich.scan->incremental);

    const IndexVolume bare = found(QStringLiteral("plain"));
    QVERIFY(bare.scan.has_value());
    QVERIFY(!bare.scan->metadata);
    QVERIFY(!bare.scan->archives);
    QVERIFY(!bare.scan->incremental);
}

/// A scan that is abandoned or killed leaves the volume exactly as it was, and
/// what it was asked for is part of "as it was" -- the same property the
/// generation swap exists for, which should not gain an exception.
void TestIndexDatabase::anAbandonedScanLeavesTheRecordedOptionsAlone()
{
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///tree")), QStringLiteral("tree"));
    QVERIFY(volume.ok());

    ScanOptions withMetadata;
    withMetadata.metadata = true;
    QVERIFY(rescan(volume.value(), { makeFile(QStringLiteral("/tree/a.jpg")) }, withMetadata));
    const QDateTime committed = m_db->volumes().value().first().lastScan;
    QVERIFY(committed.isValid());

    // A poorer scan, begun and thrown away.
    const Result<qint64> abandoned = m_db->beginScan(volume.value());
    QVERIFY(abandoned.ok());
    QVERIFY(m_db->insertBatch(volume.value(), abandoned.value(), { makeFile(QStringLiteral("/tree/b.jpg")) })
                .ok());
    QVERIFY(m_db->abandonScan(volume.value(), abandoned.value()).ok());

    const IndexVolume after = m_db->volumes().value().first();
    QCOMPARE(after.lastScan, committed);
    QVERIFY(after.scan.has_value());
    QVERIFY2(after.scan->metadata, "an abandoned scan must not rewrite what the volume was asked for");
}

/// An index somebody already has says "not known" rather than "no metadata",
/// because the second is a lie about a tree indexed with it last week. One
/// rescan replaces the unknown with the truth.
void TestIndexDatabase::anIndexWrittenBeforeTheOptionsAnswersNotKnown()
{
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("no-options.sqlite"));
    const QString name = QStringLiteral("schema_four");
    {
        // The schema as version 4 shipped it, written by hand: the migration
        // cannot be tested against a database the migration built.
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE volumes (id INTEGER PRIMARY KEY AUTOINCREMENT, root_uri TEXT NOT NULL UNIQUE, "
            "label TEXT NOT NULL, last_scan INTEGER, file_count INTEGER NOT NULL DEFAULT 0, "
            "generation INTEGER NOT NULL DEFAULT 0, next_generation INTEGER NOT NULL DEFAULT 0)")));
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE files (id INTEGER PRIMARY KEY AUTOINCREMENT, volume_id INTEGER NOT NULL "
            "REFERENCES volumes(id) ON DELETE CASCADE, name TEXT NOT NULL, name_folded TEXT NOT NULL, "
            "path TEXT NOT NULL, parent_path TEXT NOT NULL, extension TEXT, "
            "is_dir INTEGER NOT NULL DEFAULT 0, size INTEGER NOT NULL DEFAULT 0, "
            "mtime INTEGER NOT NULL DEFAULT 0, generation INTEGER NOT NULL DEFAULT 0, uri TEXT)")));
        QVERIFY(query.exec(QStringLiteral("CREATE TABLE file_facts (file_id INTEGER NOT NULL "
                                          "REFERENCES files(id) ON DELETE CASCADE, key TEXT NOT NULL, "
                                          "text TEXT, num REAL)")));
        QVERIFY(query.exec(QStringLiteral(
            "INSERT INTO volumes (root_uri, label, last_scan, file_count) VALUES ('file:///old', 'old', "
            "1700000000, 1)")));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO files (volume_id, name, name_folded, path, parent_path, extension) "
                           "VALUES (1, 'kept.jpg', 'kept.jpg', '/old/kept.jpg', '/old', 'jpg')")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=4")));
    }
    QSqlDatabase::removeDatabase(name);

    IndexDatabase upgraded(path);
    QVERIFY2(upgraded.open().ok(), "an index from the previous schema must still open");

    // The migration loses no volume and no row.
    const QList<IndexVolume> volumes = upgraded.volumes().value();
    QCOMPARE(volumes.size(), 1);
    QCOMPARE(volumes.first().fileCount, 1);
    QCOMPARE(upgraded.fileCount().value(), 1);

    // And says it cannot tell, which is neither of the two answers a scanned
    // volume gives.
    QVERIFY2(!volumes.first().scan.has_value(),
        "a volume written before the options were recorded cannot claim to have none");

    // One rescan replaces the unknown with the truth.
    const qint64 volume = volumes.first().id;
    const Result<qint64> scan = upgraded.beginScan(volume);
    QVERIFY(scan.ok());
    QVERIFY(upgraded.insertBatch(volume, scan.value(), { makeFile(QStringLiteral("/old/kept.jpg")) }).ok());
    ScanOptions withMetadata;
    withMetadata.metadata = true;
    QVERIFY(upgraded.commitScan(volume, scan.value(), QDateTime::currentDateTime(), withMetadata).ok());

    const IndexVolume rescanned = upgraded.volumes().value().first();
    QVERIFY(rescanned.scan.has_value());
    QVERIFY(rescanned.scan->metadata);
}

qint64 TestIndexDatabase::rawCount(const QString& table) const
{
    const QString name = QStringLiteral("raw_table_count");
    qint64 rows = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite")));
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)) && query.next())
                rows = query.value(0).toLongLong();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return rows;
}

/// Schema 7 adds what a scan derives from contents, and an index from the
/// version before it has to open with every row it had and nothing derived --
/// the migration cannot be tested against a database the migration built, so
/// the version 7 parts are taken out by hand first.
void TestIndexDatabase::anIndexFromSchemaSixMigratesWithEveryRowAndNothingDerived()
{
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots"));
    QVERIFY(volume.ok());
    ScanOptions asked;
    asked.metadata = true;
    QVERIFY(rescan(volume.value(),
        { makeFile(QStringLiteral("/shots/a.png"), 10), makeFile(QStringLiteral("/shots/b.png"), 20),
            makeFile(QStringLiteral("/shots/c.txt"), 30) },
        asked));
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));
    m_db.reset();

    const QString name = QStringLiteral("wound_back_to_6");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("DROP TABLE derived_text")));
        QVERIFY(query.exec(QStringLiteral("DROP TABLE derived_vectors")));
        QVERIFY(query.exec(QStringLiteral("DROP TABLE derived")));
        // Neither index existed at schema 6: step 7 made the first, step 8
        // replaced it.
        QVERIFY(query.exec(QStringLiteral("DROP INDEX IF EXISTS idx_files_volume_path")));
        QVERIFY(query.exec(QStringLiteral("DROP INDEX IF EXISTS idx_files_volume_path_generation")));
        QVERIFY(query.exec(QStringLiteral("ALTER TABLE volumes DROP COLUMN scan_image_text")));
        QVERIFY(query.exec(QStringLiteral("ALTER TABLE volumes DROP COLUMN scan_image_search")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=6")));
    }
    QSqlDatabase::removeDatabase(name);

    m_db = std::make_unique<IndexDatabase>(path);
    QVERIFY2(m_db->open().ok(), "an index from schema 6 must still open");
    QCOMPARE(m_db->pragmaValue(QStringLiteral("user_version")).toInt(), IndexDatabase::kSchemaVersion);

    // Every row it had.
    QCOMPARE(m_db->fileCount().value(), 3);
    QCOMPARE(m_db->search(named(QStringLiteral("b.png"))).value().size(), 1);
    const IndexVolume migrated = m_db->volumes().value().first();
    QVERIFY(migrated.scan.has_value());
    QVERIFY(migrated.scan->metadata);
    // It was never asked about images, which is not the same as "no".
    QVERIFY(!migrated.imageOptionsKnown);

    // And the derived tables, there and empty.
    QCOMPARE(rawCount(QStringLiteral("derived")), 0);
    QCOMPARE(rawCount(QStringLiteral("derived_vectors")), 0);
    QCOMPARE(rawCount(QStringLiteral("derived_text")), 0);
    QVERIFY(m_db->derivedStamps(volume.value(), DerivedKind::Text, QStringLiteral("any")).value().isEmpty());
}

/// A result is keyed by the file's volume, path, size and modification time. It
/// is answered while all four match the current scan, not answered once they do
/// not, and swept out by the next commit -- in that order, because the sweep is
/// a tidy-up and the join is what keeps a search honest in between.
void TestIndexDatabase::aFolderAtTheRootOfADriveHoldsTheVolumesInsideIt()
{
    // A search from the top of a drive -- file:/// -- over a volume scanned
    // somewhere below it. The clause appended a separator to the folder, and a
    // folder that already ends in one became `file:////`, which no volume's root
    // begins with: the index answered nothing, and plain words lost every row the
    // walk cannot find by name. See MOLE-495.
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots"));
    QVERIFY(volume.ok());
    QVERIFY(rescan(volume.value(), { makeFile(QStringLiteral("/shots/a.png"), 10) }));

    SearchQuery fromTheTop;
    fromTheTop.add(SearchPredicate::underPath(QStringLiteral("file:///")));
    const Result<QList<IndexSearchHit>> hits = m_db->search(fromTheTop);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);

    // And the same from a folder that is written with a trailing separator.
    SearchQuery slashed;
    slashed.add(SearchPredicate::underPath(QStringLiteral("file:///shots/")));
    QCOMPARE(m_db->search(slashed).value().size(), 1);
}

void TestIndexDatabase::plainWordsFindANameATranscriptAndAFactAndSayWhich()
{
    // Plain words used to be a name and nothing else, so a name over a folder of
    // screenshots showing it found nothing, and `text:` with the name found 75. They
    // now ask everything the index answers quickly. See MOLE-493.
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots"));
    QVERIFY(volume.ok());
    IndexedFile byName = makeFile(QStringLiteral("/shots/kowalski-cv.pdf"), 100);
    IndexedFile byText = makeFile(QStringLiteral("/shots/chat.png"), 200);
    IndexedFile byFact = makeFile(QStringLiteral("/shots/scan.jpg"), 300);
    byFact.facts = { SearchFact { QStringLiteral("doc.author"), QStringLiteral("Jan Kowalski"), 0, false } };
    IndexedFile both = makeFile(QStringLiteral("/shots/kowalski.png"), 400);
    IndexedFile neither = makeFile(QStringLiteral("/shots/cat.png"), 500);
    QVERIFY(rescan(volume.value(), { byName, byText, byFact, both, neither }));
    QVERIFY(m_db->writeDerived({ textFor(volume.value(), byText, QStringLiteral("Dzień dobry,\nPanie Kowalskiego sprawa")),
                                   textFor(volume.value(), both, QStringLiteral("Kowalski")),
                                   textFor(volume.value(), neither, QStringLiteral("kot na kanapie")) })
                .ok());

    SearchQuery query;
    query.add(SearchPredicate::anything(QStringLiteral("kowalski")));
    const Result<QList<IndexSearchHit>> hits = m_db->search(query);
    QVERIFY2(hits.ok(), qPrintable(hits.ok() ? QString() : hits.error().message));

    QStringList names;
    QHash<QString, int> sources;
    for (const IndexSearchHit& hit : hits.value()) {
        names.append(hit.name);
        sources.insert(hit.name, hit.sources);
    }
    // Names first, in name order; then transcripts, best first; then facts.
    QCOMPARE(names,
        (QStringList { QStringLiteral("kowalski-cv.pdf"), QStringLiteral("kowalski.png"), QStringLiteral("chat.png"),
            QStringLiteral("scan.jpg") }));
    QCOMPARE(sources.value(QStringLiteral("kowalski-cv.pdf")), int(MatchedName));
    QCOMPARE(sources.value(QStringLiteral("kowalski.png")), MatchedName | MatchedImageText);
    QCOMPARE(sources.value(QStringLiteral("chat.png")), int(MatchedImageText));
    QCOMPARE(sources.value(QStringLiteral("scan.jpg")), int(MatchedMetadata));
    // A row found by its transcript carries the snippet, wherever it first came.
    for (const IndexSearchHit& hit : hits.value()) {
        if (hit.sources & MatchedImageText)
            QVERIFY2(hit.snippet.contains(IndexDatabase::kMatchOpen), qPrintable(hit.name + hit.snippet));
    }

    // The other criteria narrow all three.
    SearchQuery narrowed = query;
    narrowed.add(SearchPredicate::extensions({ QStringLiteral("png") }));
    const Result<QList<IndexSearchHit>> pngs = m_db->search(narrowed);
    QVERIFY(pngs.ok());
    QCOMPARE(pngs.value().size(), 2);

    // And the stored name is what a saved query reads back.
    const std::optional<SearchQuery> again = SearchQuery::fromJson(query.toJson());
    QVERIFY(again);
    QCOMPARE(again->predicates.first().field, SearchPredicate::Field::Anything);
}

void TestIndexDatabase::aTranscriptIsAnsweredOnlyWhileItsFileIsUnchanged()
{
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots"));
    QVERIFY(volume.ok());
    IndexedFile shot = makeFile(QStringLiteral("/shots/chat.png"), 4096);
    QVERIFY(rescan(volume.value(), { shot }));

    QVERIFY(m_db->writeDerived({ textFor(volume.value(), shot, QStringLiteral("Prezentacja wyników kwartalnych")) })
                .ok());
    Result<QList<DerivedTextHit>> hits = m_db->matchText(QStringLiteral("wyników"), {}, {}, 10);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);
    QCOMPARE(hits.value().first().file.name, QStringLiteral("chat.png"));
    QCOMPARE(hits.value().first().file.uri, QStringLiteral("file:///shots/chat.png"));
    QVERIFY2(hits.value().first().snippet.contains(QStringLiteral("[wyników]")), qPrintable(hits.value().first().snippet));

    // The file changes. The next scan has written its new row but not committed:
    // the volume still serves the old scan, and the transcript still describes it.
    IndexedFile changed = shot;
    changed.modifiedEpoch += 60;
    const Result<qint64> scan = m_db->beginScan(volume.value());
    QVERIFY(scan.ok());
    QVERIFY(m_db->insertBatch(volume.value(), scan.value(), { changed }).ok());
    QCOMPARE(m_db->matchText(QStringLiteral("wyników"), {}, {}, 10).value().size(), 1);

    // Committed, the transcript describes a file that is no longer there: not
    // answered, and gone from the table.
    QVERIFY(m_db->commitScan(volume.value(), scan.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());
    QCOMPARE(m_db->matchText(QStringLiteral("wyników"), {}, {}, 10).value().size(), 0);
    QCOMPARE(rawCount(QStringLiteral("derived")), 0);
    QCOMPARE(rawCount(QStringLiteral("derived_text")), 0);

    // The other half of the key, without a commit to tidy up after it: a
    // transcript written for a stamp the current scan does not have is kept and
    // never answered.
    IndexedFile older = changed;
    older.size = 1;
    QVERIFY(m_db->writeDerived({ textFor(volume.value(), older, QStringLiteral("stare wyniki")) }).ok());
    QCOMPARE(rawCount(QStringLiteral("derived")), 1);
    QCOMPARE(m_db->matchText(QStringLiteral("wyniki"), {}, {}, 10).value().size(), 0);
}

/// An abandoned scan throws away its rows, and must not throw away what it read
/// from images: that is the reason results are keyed apart from the rows. The
/// next scan of the same unchanged file finds them and has nothing to ask for.
void TestIndexDatabase::anAbandonedScanKeepsWhatWasReadFromItsImages()
{
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots"));
    QVERIFY(volume.ok());
    const IndexedFile shot = makeFile(QStringLiteral("/shots/list.png"), 2048);
    const IndexedFile blank = makeFile(QStringLiteral("/shots/blank.png"), 512);

    const Result<qint64> first = m_db->beginScan(volume.value());
    QVERIFY(first.ok());
    QVERIFY(m_db->insertBatch(volume.value(), first.value(), { shot, blank }).ok());
    // An image with no text is a result too: read, found empty, not to be read
    // again.
    QVERIFY(m_db->writeDerived({ textFor(volume.value(), shot, QStringLiteral("Faktura za prąd")),
                                   textFor(volume.value(), blank, QString()) })
                .ok());
    QVERIFY(m_db->abandonScan(volume.value(), first.value()).ok());
    QCOMPARE(rawCount(QStringLiteral("derived")), 2);

    // The next scan of the same files.
    const Result<qint64> second = m_db->beginScan(volume.value());
    QVERIFY(second.ok());
    QVERIFY(m_db->insertBatch(volume.value(), second.value(), { shot, blank }).ok());
    const QHash<QString, DerivedStamp> done
        = m_db->derivedStamps(volume.value(), DerivedKind::Text, QStringLiteral("ppocr-test-1")).value();
    QCOMPARE(done.size(), 2);
    QCOMPARE(done.value(shot.path), (DerivedStamp { shot.size, shot.modifiedEpoch }));
    QCOMPARE(done.value(blank.path), (DerivedStamp { blank.size, blank.modifiedEpoch }));
    // Another model's revision has nothing, so a scan with it would ask again.
    QVERIFY(m_db->derivedStamps(volume.value(), DerivedKind::Text, QStringLiteral("ppocr-test-2")).value().isEmpty());

    QVERIFY(m_db->commitScan(volume.value(), second.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());
    QCOMPARE(m_db->matchText(QStringLiteral("faktura"), {}, {}, 10).value().size(), 1);
    QCOMPARE(m_db->transcript(volume.value(), blank.path).value(), std::optional<QString>(QString()));
}

/// The bound is enforced here rather than trusted to the caller: a transcript is
/// cut at 32 KiB of UTF-8, where a character starts, so what is stored is still
/// text. Three-byte characters, so the limit falls inside one.
void TestIndexDatabase::aTranscriptOverTheBoundIsCutWhereACharacterStarts()
{
    const qint64 volume = seedVolume(QStringLiteral("file:///shots"), { QStringLiteral("/shots/long.png") });
    QVERIFY(volume >= 0);
    const QString euros(20000, QChar(0x20AC)); // € is three bytes of UTF-8
    QVERIFY(m_db->writeDerived({ textFor(volume, makeFile(QStringLiteral("/shots/long.png")), euros) }).ok());

    const std::optional<QString> stored = m_db->transcript(volume, QStringLiteral("/shots/long.png")).value();
    QVERIFY(stored.has_value());
    QCOMPARE(stored->size(), IndexDatabase::kMaxDerivedTextBytes / 3); // 10,922 whole characters
    QCOMPARE(stored->toUtf8().size(), 32766);
    QVERIFY(stored->toUtf8().size() <= IndexDatabase::kMaxDerivedTextBytes);
    QCOMPARE(*stored, euros.left(stored->size()));
}

/// Vectors go in at unit length and half precision, two bytes a dimension, and
/// one past the bound is refused with nothing of its batch written.
void TestIndexDatabase::aVectorIsKeptAtUnitLengthInHalfPrecisionAndAnOversizedOneIsRefused()
{
    const qint64 volume = seedVolume(QStringLiteral("file:///photos"),
        { QStringLiteral("/photos/dog.jpg"), QStringLiteral("/photos/cat.jpg") });
    QVERIFY(volume >= 0);
    DerivedResult dog;
    dog.volumeId = volume;
    dog.path = QStringLiteral("/photos/dog.jpg");
    dog.modifiedEpoch = 1700000000;
    dog.kind = DerivedKind::Vector;
    dog.revision = QStringLiteral("siglip2-test-1");
    dog.vector = { 3.0f, 4.0f };
    QVERIFY(m_db->writeDerived({ dog }).ok());

    const QList<DerivedVector> read
        = m_db->vectors(volume, { dog.path, QStringLiteral("/photos/cat.jpg") }, dog.revision).value();
    QCOMPARE(read.size(), 1);
    QCOMPARE(read.first().path, dog.path);
    QCOMPARE(read.first().dimension, 2);
    QCOMPARE(read.first().halves.size(), 4);
    const QList<float> values = read.first().values();
    QVERIFY(qAbs(values.at(0) - 0.6f) < 1e-3f);
    QVERIFY(qAbs(values.at(1) - 0.8f) < 1e-3f);
    // Another revision's vectors are another model's, and are not handed out.
    QVERIFY(m_db->vectors(volume, { dog.path }, QStringLiteral("siglip2-test-2")).value().isEmpty());

    // 4,096 dimensions, beside a perfectly good vector: the batch is refused
    // whole, so the good one is not written either.
    DerivedResult cat = dog;
    cat.path = QStringLiteral("/photos/cat.jpg");
    DerivedResult huge = dog;
    huge.vector = QList<float>(4096, 1.0f);
    const Result<void> refused = m_db->writeDerived({ cat, huge });
    QVERIFY(!refused.ok());
    QVERIFY2(refused.error().message.contains(QStringLiteral("4096")), qPrintable(refused.error().message));
    QCOMPARE(m_db->vectors(volume, { cat.path }, dog.revision).value().size(), 0);

    // And one with no length has no direction to keep.
    DerivedResult zero = cat;
    zero.vector = { 0.0f, 0.0f };
    QVERIFY(!m_db->writeDerived({ zero }).ok());
}

/// The read side MOLE-480 builds on: a match restricted to volumes and to a
/// folder, ranked, with diacritics folded on both sides -- OCR drops and invents
/// them, so wynikow has to find wyników.
void TestIndexDatabase::aDerivedResultFindsItsFileByPathRatherThanByWalkingTheVolume()
{
    // MOLE-484. Every query meeting a transcript or a vector with its file has
    // the volume, the path and the generation as equalities. With an index on
    // (volume_id, generation) and another on (volume_id, path), SQLite -- with
    // no statistics -- took the first, and each derived row walked every file of
    // the volume: 10,000 vectors scored in 10.5 s, and a rescan's sweep of stale
    // results grew with the square of the volume.
    //
    // Asked of SQLite's own planner, on its own connection, over the join shapes
    // the class uses -- the sweep in commitScan(), the join in matchText() and
    // vectors(), and the one search() adds for text: and shows:. The shapes are
    // written out again here because a plan is a property of the shape, and
    // these are the ones that must never walk the volume.
    const qint64 volume = seedVolume(QStringLiteral("file:///photos"),
        { QStringLiteral("/photos/a.png"), QStringLiteral("/photos/b.png") });
    QVERIFY(volume >= 0);
    QVERIFY(m_db->writeDerived({ textFor(volume, makeFile(QStringLiteral("/photos/a.png")), QStringLiteral("x")) })
                .ok());

    const QStringList shapes {
        QStringLiteral("SELECT d.id FROM derived d WHERE d.volume_id = 1 AND NOT EXISTS (SELECT 1 FROM files f "
                       "WHERE f.volume_id = d.volume_id AND f.generation = 1 AND f.path = d.path "
                       "AND f.size = d.size AND f.mtime = d.modified)"),
        QStringLiteral("SELECT d.id FROM derived d JOIN derived_vectors x ON x.derived_id = d.id "
                       "JOIN files f ON f.volume_id = d.volume_id AND f.path = d.path AND f.size = d.size "
                       "AND f.mtime = d.modified JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation "
                       "WHERE d.volume_id = 1 AND d.kind = 'vector'"),
        QStringLiteral("SELECT f.name FROM files f JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation "
                       "JOIN derived dv ON dv.volume_id = f.volume_id AND dv.path = f.path AND dv.size = f.size "
                       "AND dv.modified = f.mtime AND dv.kind = 'vector' JOIN derived_vectors x ON x.derived_id = dv.id "
                       "WHERE 1=1"),
    };
    const QString name = QStringLiteral("raw_plan");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite")));
        QVERIFY(db.open());
        for (const QString& shape : shapes) {
            QSqlQuery plan(db);
            QVERIFY2(plan.exec(QStringLiteral("EXPLAIN QUERY PLAN ") + shape), qPrintable(plan.lastError().text()));
            // Walking the files of the current scan once, as the outer loop, is
            // linear and fine. Walking them again for every derived row is the
            // fault: so once a derived table has been entered, the file must be
            // found by its path.
            QString lookup;
            bool derivedFirst = false;
            while (plan.next()) {
                const QString step = plan.value(3).toString();
                if (step.contains(QLatin1String(" d ")) || step.contains(QLatin1String(" dv ")))
                    derivedFirst = derivedFirst || lookup.isEmpty();
                if (step.contains(QLatin1String(" f ")))
                    lookup = step;
            }
            QVERIFY2(!derivedFirst || lookup.contains(QLatin1String("path=?")),
                qPrintable(QStringLiteral("the file is looked up as \"%1\" in %2").arg(lookup, shape)));
        }
    }
    QSqlDatabase::removeDatabase(name);
}

void TestIndexDatabase::aSearchOfTranscriptsIsScopedAndFoldsDiacritics()
{
    const qint64 work = seedVolume(QStringLiteral("file:///work"),
        { QStringLiteral("/work/q3/slide.png"), QStringLiteral("/work/q3_old/slide.png"), QStringLiteral("/work/misc.png") });
    const qint64 home = seedVolume(QStringLiteral("file:///home"), { QStringLiteral("/home/note.png") });
    QVERIFY(work >= 0 && home >= 0);
    QVERIFY(m_db->writeDerived({
                                   textFor(work, makeFile(QStringLiteral("/work/q3/slide.png")),
                                       QStringLiteral("Prezentacja wyników kwartalnych dla zarządu")),
                                   textFor(work, makeFile(QStringLiteral("/work/q3_old/slide.png")),
                                       QStringLiteral("Stare wyniki")),
                                   textFor(work, makeFile(QStringLiteral("/work/misc.png")),
                                       QStringLiteral("wyniki wyniki wyniki, i nic więcej")),
                                   textFor(home, makeFile(QStringLiteral("/home/note.png")),
                                       QStringLiteral("Wyniki badań")),
                               })
                .ok());

    // Without the marks, as somebody types it.
    QCOMPARE(m_db->matchText(QStringLiteral("wynikow"), {}, {}, 10).value().size(), 1);
    QCOMPARE(m_db->matchText(QStringLiteral("wyniki"), {}, {}, 10).value().size(), 3);

    // One volume.
    QCOMPARE(m_db->matchText(QStringLiteral("wyniki"), { home }, {}, 10).value().size(), 1);
    // One folder, and not the folder whose name merely starts the same way.
    const QList<DerivedTextHit> folder = m_db->matchText(QStringLiteral("wyniki"), { work }, QStringLiteral("/work/q3_old"), 10).value();
    QCOMPARE(folder.size(), 1);
    QCOMPARE(folder.first().file.uri, QStringLiteral("file:///work/q3_old/slide.png"));
    QCOMPARE(m_db->matchText(QStringLiteral("wyniki"), { work }, QStringLiteral("/work/q3"), 10).value().size(), 0);

    // Best first: the transcript that says it three times outranks the one that
    // says it once.
    const QList<DerivedTextHit> ranked = m_db->matchText(QStringLiteral("wyniki"), { work }, {}, 10).value();
    QCOMPARE(ranked.size(), 2);
    QCOMPARE(ranked.first().file.name, QStringLiteral("misc.png"));
    QVERIFY(ranked.first().rank < ranked.last().rank);
}

void TestIndexDatabase::forgettingAVolumeTakesWhatWasReadFromItsImages()
{
    const qint64 gone = seedVolume(QStringLiteral("file:///gone"), { QStringLiteral("/gone/a.png") });
    const qint64 kept = seedVolume(QStringLiteral("file:///kept"), { QStringLiteral("/kept/a.png") });
    QVERIFY(gone >= 0 && kept >= 0);
    DerivedResult vector;
    vector.volumeId = gone;
    vector.path = QStringLiteral("/gone/a.png");
    vector.modifiedEpoch = 1700000000;
    vector.kind = DerivedKind::Vector;
    vector.revision = QStringLiteral("siglip2-test-1");
    vector.vector = { 1.0f, 0.0f };
    QVERIFY(m_db->writeDerived({ textFor(gone, makeFile(QStringLiteral("/gone/a.png")), QStringLiteral("pożegnanie")),
                                   vector,
                                   textFor(kept, makeFile(QStringLiteral("/kept/a.png")), QStringLiteral("zostaje")) })
                .ok());
    QCOMPARE(rawCount(QStringLiteral("derived")), 3);

    QVERIFY(m_db->removeVolume(gone).ok());
    QCOMPARE(rawCount(QStringLiteral("derived")), 1);
    QCOMPARE(rawCount(QStringLiteral("derived_vectors")), 0);
    QCOMPARE(rawCount(QStringLiteral("derived_text")), 1);
    QCOMPARE(m_db->matchText(QStringLiteral("zostaje"), {}, {}, 10).value().size(), 1);
}

void TestIndexDatabase::aVolumeRecordsWhetherItsImagesWereRead()
{
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots"));
    QVERIFY(volume.ok());
    ScanOptions asked;
    asked.imageText = true;
    QVERIFY(rescan(volume.value(), { makeFile(QStringLiteral("/shots/a.png")) }, asked));

    IndexVolume recorded = m_db->volumes().value().first();
    QVERIFY(recorded.imageOptionsKnown);
    QVERIFY(recorded.scan->imageText);
    QVERIFY(!recorded.scan->imageSearch);

    asked.imageText = false;
    asked.imageSearch = true;
    QVERIFY(rescan(volume.value(), { makeFile(QStringLiteral("/shots/a.png")) }, asked));
    recorded = m_db->volumes().value().first();
    QVERIFY(!recorded.scan->imageText);
    QVERIFY(recorded.scan->imageSearch);
}

/// FTS5 is probed, not assumed. Without it the index opens, says so, and keeps
/// everything else -- vectors included. Opened again where SQLite has it, the
/// table appears without a migration.
void TestIndexDatabase::withoutFullTextTheIndexOpensAndSaysTextSearchIsUnavailable()
{
    QVERIFY(m_db->fullTextAvailable());
    m_db.reset();
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    const QString path = QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite"));

    m_db = std::make_unique<IndexDatabase>(path);
    m_db->setFullTextProbe([](const QSqlDatabase&) { return false; });
    QVERIFY2(m_db->open().ok(), "an index on a SQLite without FTS5 must still open");
    QVERIFY(!m_db->fullTextAvailable());
    QCOMPARE(rawCount(QStringLiteral("derived_text")), -1); // no such table

    const qint64 volume = seedVolume(QStringLiteral("file:///shots"), { QStringLiteral("/shots/a.png") });
    QVERIFY(volume >= 0);
    const Result<void> text = m_db->writeDerived({ textFor(volume, makeFile(QStringLiteral("/shots/a.png")), QStringLiteral("x")) });
    QVERIFY(!text.ok());
    QCOMPARE(text.error().message, QStringLiteral("This build's SQLite cannot search text"));
    QVERIFY(!m_db->matchText(QStringLiteral("x"), {}, {}, 10).ok());

    DerivedResult vector;
    vector.volumeId = volume;
    vector.path = QStringLiteral("/shots/a.png");
    vector.modifiedEpoch = 1700000000;
    vector.kind = DerivedKind::Vector;
    vector.revision = QStringLiteral("siglip2-test-1");
    vector.vector = { 1.0f, 1.0f };
    QVERIFY(m_db->writeDerived({ vector }).ok());
    QVERIFY(rescan(volume, { makeFile(QStringLiteral("/shots/a.png")) }));
    QCOMPARE(m_db->vectors(volume, { vector.path }, vector.revision).value().size(), 1);
    QVERIFY(m_db->removeVolume(volume).ok());

    // The same file, where SQLite has FTS5.
    m_db.reset();
    m_db = std::make_unique<IndexDatabase>(path);
    QVERIFY(m_db->open().ok());
    QVERIFY(m_db->fullTextAvailable());
    QCOMPARE(rawCount(QStringLiteral("derived_text")), 0);
}

void TestIndexDatabase::survivesAccessFromSeveralThreads()
{
    // A QSqlDatabase connection belongs to the thread that opened it. Scans
    // run on pool threads while the UI searches from the main one, so the
    // index has to hand out a connection per thread -- this is the regression
    // test for that, and it fails loudly (not subtly) if it ever regresses.
    Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    const Result<qint64> scan = m_db->beginScan(volume.value());
    QVERIFY(scan.ok());

    constexpr int kWriters = 4;
    constexpr int kRowsEach = 50;

    std::atomic_int failures { 0 };
    std::vector<std::thread> writers;
    writers.reserve(kWriters);

    for (int w = 0; w < kWriters; ++w) {
        writers.emplace_back([this, &failures, volumeId = volume.value(), generation = scan.value(), w] {
            QList<IndexedFile> rows;
            for (int i = 0; i < kRowsEach; ++i)
                rows.append(makeFile(QStringLiteral("/data/w%1-f%2.txt").arg(w).arg(i)));
            if (!m_db->insertBatch(volumeId, generation, rows).ok())
                ++failures;
        });
    }
    for (std::thread& writer : writers)
        writer.join();

    QCOMPARE(failures.load(), 0);
    QVERIFY(
        m_db->commitScan(volume.value(), scan.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());
    QCOMPARE(m_db->fileCount().value(), kWriters * kRowsEach);

    // Reading from yet another thread must work too.
    std::atomic_int seen { -1 };
    std::thread reader([this, &seen] {
        SearchQuery query;
        query.add(SearchPredicate::name(QStringLiteral("w0-")));
        Result<QList<IndexSearchHit>> hits = m_db->search(query);
        seen = hits.ok() ? hits.value().size() : -1;
    });
    reader.join();

    QCOMPARE(seen.load(), kRowsEach);
}

void TestIndexDatabase::aReadDoesNotWaitForAWriteInFlight()
{
    // The index opens its database in WAL mode so that a scan can write while
    // the interface reads, and then used to put both behind one mutex, which
    // handed that concurrency straight back. Measured on an index of 723,405
    // files, the thread that draws the window sat at 0% CPU for sixty seconds
    // while the scan ran at 99.9% and the window never appeared. See ADR-0065.
    //
    // The claim is a condition and not a clock: **the read returns while the
    // write is still in flight**. Both directions of that rest on orderings with
    // margins of a thousandfold, not on a scheduler being fair:
    //
    //  - the writer holds the lock before the reader asks for it, because it
    //    acquires nanoseconds after setting writeStarted while the reader is
    //    still being spawned, which is microseconds;
    //  - under one lock the read cannot return until the write ends, and by then
    //    writeDone is set -- the writer sets it nanoseconds after releasing,
    //    while the woken reader still has a select to run;
    //  - under two, the read returns inside a transaction that has hundreds of
    //    milliseconds left.
    //
    // Two earlier shapes of this test were thrown away for asserting nothing.
    // One built its rows inside the writer's loop, which left a gap on every
    // iteration and passed 20 times out of 20 against the fault. The other read
    // in a tight loop, which barged the writer out of its own lock: it was the
    // *writer* that starved, writeDone never came, and every read counted.
    constexpr int kRows = 50000;

    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///data")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    const Result<qint64> scan = m_db->beginScan(volume.value());
    QVERIFY(scan.ok());

    // Built by hand rather than through makeFile(): fifty thousand VfsUri
    // parses would be the test's runtime rather than its subject.
    QList<IndexedFile> rows;
    rows.reserve(kRows);
    for (int i = 0; i < kRows; ++i) {
        IndexedFile row;
        row.name = QStringLiteral("f%1.txt").arg(i);
        row.parentPath = QStringLiteral("/data");
        row.path = row.parentPath + QLatin1Char('/') + row.name;
        row.extension = QStringLiteral("txt");
        row.size = i;
        row.modifiedEpoch = 1700000000;
        rows.append(std::move(row));
    }

    std::atomic_bool writeStarted { false };
    std::atomic_bool writeDone { false };
    std::atomic_bool writeOk { false };

    std::thread writer([this, &writeStarted, &writeDone, &writeOk, &rows, volumeId = volume.value(),
                           generation = scan.value()] {
        writeStarted = true;
        writeOk = m_db->insertBatch(volumeId, generation, rows).ok();
        writeDone = true;
    });

    // Wait for the writer to be underway, not for a length of time.
    while (!writeStarted.load())
        std::this_thread::yield();

    std::atomic_bool readOk { false };
    std::atomic_bool writerStillWorking { false };
    std::thread reader([this, &readOk, &writeDone, &writerStillWorking] {
        // volumes() is the read the window makes on startup: a select over a
        // handful of rows, which is why sixty seconds of it was never the
        // query's fault. Its own connection is opened here, under no lock of
        // ours, which is itself part of what changed.
        const bool ok = m_db->volumes().ok();
        // Sampled the instant the read returns, before anything else can move.
        writerStillWorking = !writeDone.load();
        readOk = ok;
    });

    reader.join();
    writer.join();

    QVERIFY2(writeOk.load(), "the writer's batch must have gone in");
    QVERIFY2(readOk.load(), "the read must have succeeded");
    QVERIFY2(writerStillWorking.load(),
        "the read did not return until the write had finished -- it is queueing behind the writer "
        "instead of taking its own snapshot");

    // And the write was real, so the read was not racing an idle thread.
    QCOMPARE(rowsInTable(), qint64(kRows));
}

void TestIndexDatabase::operationsFailCleanlyWhenClosed()
{
    m_db->close();
    QVERIFY(!m_db->isOpen());

    // Every entry point must report a plain error instead of crashing.
    QVERIFY(!m_db->volumes().ok());
    QVERIFY(!m_db->fileCount().ok());
    QVERIFY(!m_db->search(SearchQuery {}).ok());
    QVERIFY(!m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///x")), QString()).ok());
    QVERIFY(!m_db->beginScan(1).ok());
    QVERIFY(!m_db->insertBatch(1, 1, { makeFile(QStringLiteral("/x/a")) }).ok());
    QVERIFY(!m_db->commitScan(1, 1, QDateTime::currentDateTime(), ScanOptions {}).ok());
    QVERIFY(!m_db->abandonScan(1, 1).ok());
}

/// What a scan asked to read images looks at in a folder it carried across.
///
/// It used to be every file under the folder, collected into one list -- a few
/// million rows from an unchanged top-level folder, most thrown away as not
/// images. The rows come one at a time now, and only those whose extension
/// could be an image, or which have none, leave SQLite. See MOLE-538.
void TestIndexDatabase::filesUnderAFolderComeOneAtATimeAndOnlyThoseThatMayBeImages()
{
    const Result<qint64> volume
        = m_db->upsertVolume(VfsUri::fromString(QStringLiteral("file:///")), QStringLiteral("vol"));
    QVERIFY(volume.ok());
    const Result<qint64> scan = m_db->beginScan(volume.value());
    QVERIFY(scan.ok());
    QVERIFY(
        m_db->insertBatch(volume.value(), scan.value(),
                { makeFile(QStringLiteral("/photos"), 0, true),
                    makeFile(QStringLiteral("/photos/beach.JPG"), 10),
                    makeFile(QStringLiteral("/photos/notes.txt"), 10),
                    makeFile(QStringLiteral("/photos/raw"), 10),
                    makeFile(QStringLiteral("/photos/deeper/map.png"), 10),
                    makeFile(QStringLiteral("/photos/deeper/film.mp4"), 10),
                    makeFile(QStringLiteral("/elsewhere/other.png"), 10) })
            .ok());

    QStringList seen;
    int calls = 0;
    const Result<void> walked
        = m_db->forEachFileUnder(volume.value(), scan.value(), QStringLiteral("/photos"),
            { QStringLiteral("jpg"), QStringLiteral("png") }, [&](const IndexedFile& row) {
                ++calls;
                seen.append(row.path);
            });
    QVERIFY2(walked.ok(), qPrintable(walked.error().message));
    seen.sort();
    QCOMPARE(seen,
        (QStringList { QStringLiteral("/photos/beach.JPG"), QStringLiteral("/photos/deeper/map.png"),
            QStringLiteral("/photos/raw") }));
    QCOMPARE(calls, 3);
}

MOLE_TEST_MAIN(TestIndexDatabase)
#include "tst_IndexDatabase.moc"
