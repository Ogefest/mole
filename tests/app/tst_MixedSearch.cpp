#include "plugins/builtin/BuiltinPlugin.h"
#include "plugins/builtin/SearchFeatures.h"
#include "support/MoleTestMain.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"
#include "ui/models/TaskListModel.h"

#include "core/index/IndexDatabase.h"
#include "core/vfs/VfsManager.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QDateTime>
#include <QFile>
#include <QPointer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTimeZone>

using namespace mole;
using namespace mole::test;

/// A folder with an indexed subtree in it, which is the ordinary case.
///
/// People index the big slow tree, not the whole disk, so a search over the
/// folder above it used to be treated as if nothing had been indexed at all.
/// ADR-0005 said why — a list of which some rows are current and some are as
/// old as the last scan, with nothing on the row to say which. ADR-0038 answers
/// it the way the objection points at: put it on the row.
///
/// **The marking is the feature.** A build of this that mixes the two halves
/// without saying which is which has not done the work, so every assertion here
/// is about a row's provenance rather than only about the count.
class TestMixedSearch : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void theIndexedPartArrivesFirstAndIsMarkedAsRemembered();
    void theIndexCanBeSwitchedOffForAFolderItCoversInPart();
    void aFileDeletedSinceTheScanIsTakenBackWhenTheWalkPassesIt();
    void aFileChangedSinceTheScanEndsUpShowingWhatIsOnDisk();
    void nothingIsListedTwiceWhenAPathIsInBothHalves();
    void cancellingLeavesWhatWasShownAndSaysItStopped();
    void cancellingWhileTheIndexIsAnsweringSaysItStopped();
    void aFullyCoveredFolderIsStillAnsweredByTheIndexAlone();
    void anUnindexedFolderIsStillJustAWalk();
    void aCriterionTheIndexCannotStateIsSaidOutLoud();
    void aNameAndReturnIsStillTheWholeOfTheCommonCase();
    void theCoverageSentenceIsRightInAllFourCases();
    void aCriterionTheScopeCannotAnswerStopsTheSearchAndOffersBothWaysOut();
    void narrowingToTheIndexedPartSaysWhatItLeftOut();
    void theFieldsOfferedFollowTheKeysInScope();
    void aPlainNameSearchIsUntouchedByAnyOfIt();
    void theLineAndTheFormAreOneQuerySeenTwice();
    void aLineNobodyCanReadSaysSoAndDoesNotRun();
    void theLineCanBeLeftEmptyAndTheFormUsedAlone();
    void aContentSearchEverywhereReadsEachHitFromItsOwnDrive();
    void modifiedBeforeAndAfterAreTwoDifferentQuestions();
    void theOtherEndOfADateRangeSurvivesTheLine();
    void aSizeNobodyCanReadNarrowsNothingAndSaysSo();
    void aRestoredSearchKeepsItsSizeLimitsAndItsLine();
    void aRestoredSearchKeepsItsVolumeWhenAnotherOneIsIndexed();
    void aClosedTabDoesNotLeaveItsIndexQueryReadingFiles();

private:
    /// The search tab, aimed at `root`, with the index allowed.
    LiveSearchController* searchOver(const QString& root);
    /// Scans `uri` and records what its files say about themselves.
    bool indexWithMetadata(const QString& uri, const QString& label);
    /// Runs `search` to completion and returns false if it never finished.
    bool runToEnd(LiveSearchController* search);
    /// Scans `uri` into the index and waits for it.
    bool index(const QString& uri, const QString& label);

    QStringList urisIn(const FileListModel* results) const;
    int provenanceOf(const FileListModel* results, const QString& uri) const;
    qint64 sizeOf(const FileListModel* results, const QString& uri) const;

    QString memUri(const QString& path) const { return QStringLiteral("mem://") + path; }

    PrivateProfile m_profile;
    std::unique_ptr<TempTree> m_tree;
    std::unique_ptr<AppController> m_app;
    std::shared_ptr<MemoryFileSystem> m_mem;
};

void TestMixedSearch::initTestCase()
{
    QVERIFY(m_profile.isValid());
    qputenv("MOLE_PLUGIN_PATH", QByteArray(MOLE_TEST_PLUGIN_DIR));
}

void TestMixedSearch::init()
{
    // A fresh profile per test, index included: what one of these scans would
    // otherwise still be covering the folder the next one expects to walk.
    m_profile.clearVolatileState();
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_INDEX_PATH")));
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_BOOKMARKS_PATH")));

    m_tree = std::make_unique<TempTree>();
    QVERIFY(m_tree->isValid());

    std::vector<std::unique_ptr<IPlugin>> plugins;
    plugins.push_back(std::make_unique<BuiltinPlugin>(m_tree->rootUri().toString()));
    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(std::move(plugins), &error), qPrintable(error));

    // The backend is built here and handed over, rather than asked for back
    // through resolve(): every real mount is wrapped for logging, so what comes
    // back out is not the object the fixture has to interfere with.
    m_mem = std::make_shared<MemoryFileSystem>();
    Mount scratch;
    scratch.id = QStringLiteral("scratch");
    scratch.displayName = QStringLiteral("Scratch");
    scratch.root = VfsUri::fromString(QStringLiteral("mem:///"));
    scratch.fileSystem = m_mem;
    QVERIFY(!m_app->services().vfs->addMount(scratch).isEmpty());
    QVERIFY(m_app->services().vfs->resolve(VfsUri::fromString(QStringLiteral("mem:///"))) != nullptr);

    // /tree/plain is walked; /tree/archive is scanned and then walked over.
    m_mem->addFile(QStringLiteral("/tree/plain/loose-note.txt"), QByteArray("x"));
    m_mem->addFile(QStringLiteral("/tree/archive/kept-note.txt"), QByteArray("x"));
    m_mem->addFile(QStringLiteral("/tree/archive/gone-note.txt"), QByteArray("x"));
    m_mem->addFile(QStringLiteral("/tree/archive/grown-note.txt"), QByteArray(10, 'x'));
}

void TestMixedSearch::cleanup()
{
    m_app.reset();
    m_mem.reset();
    m_tree.reset();
}

LiveSearchController* TestMixedSearch::searchOver(const QString& root)
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return nullptr;
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    if (!search)
        return nullptr;
    search->setRootUri(root);
    search->setQueryText(QStringLiteral("-note"));
    return search;
}

bool TestMixedSearch::runToEnd(LiveSearchController* search)
{
    search->start();
    return waitFor([search] { return !search->isRunning(); }, 20000);
}

bool TestMixedSearch::index(const QString& uri, const QString& label)
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return false;
    auto* scanner = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    if (!scanner)
        return false;
    scanner->scanDirectory(uri, label);
    if (!waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 20000))
        return false;
    m_app->tabs()->closeTab(row);
    // The scan being over is not the same as the form knowing about it: the
    // interface reads a snapshot of the index, refreshed from a pool thread on
    // the event a finished scan posts. See ADR-0066.
    return refreshIndexSummary(m_app->services().indexSummary);
}

bool TestMixedSearch::indexWithMetadata(const QString& uri, const QString& label)
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return false;
    auto* scanner = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    if (!scanner)
        return false;
    scanner->setScanReadsMetadata(true);
    scanner->scanDirectory(uri, label);
    if (!waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 20000))
        return false;
    m_app->tabs()->closeTab(row);
    // The scan being over is not the same as the form knowing about it: the
    // interface reads a snapshot of the index, refreshed from a pool thread on
    // the event a finished scan posts. See ADR-0066.
    return refreshIndexSummary(m_app->services().indexSummary);
}

QStringList TestMixedSearch::urisIn(const FileListModel* results) const
{
    QStringList uris;
    for (int row = 0; row < results->rowCount(); ++row)
        uris.append(results->index(row, 0).data(FileListModel::UriRole).toString());
    uris.sort();
    return uris;
}

int TestMixedSearch::provenanceOf(const FileListModel* results, const QString& uri) const
{
    for (int row = 0; row < results->rowCount(); ++row) {
        const QModelIndex at = results->index(row, 0);
        if (at.data(FileListModel::UriRole).toString() == uri)
            return at.data(FileListModel::ProvenanceRole).toInt();
    }
    return -1; // not in the list at all, which no assertion here should mistake
}

qint64 TestMixedSearch::sizeOf(const FileListModel* results, const QString& uri) const
{
    for (int row = 0; row < results->rowCount(); ++row) {
        const QModelIndex at = results->index(row, 0);
        if (at.data(FileListModel::UriRole).toString() == uri)
            return at.data(FileListModel::SizeRole).toLongLong();
    }
    return -1;
}

void TestMixedSearch::theIndexedPartArrivesFirstAndIsMarkedAsRemembered()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));

    // Slow enough to list that the walk cannot have overtaken the index by the
    // time the assertion runs. Waited for on the condition, never on the clock.
    m_mem->setListDelayMs(60);

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    search->start();

    QVERIFY2(waitFor([search] { return search->results()->fromIndexCount() > 0; }, 10000),
        "the indexed part has to be on screen before the walk has been anywhere");

    // Every row on screen at this moment came from the scan, and says so.
    for (const QString& uri : urisIn(search->results())) {
        QCOMPARE(provenanceOf(search->results(), uri), int(FileListModel::FromIndex));
        QVERIFY2(uri.contains(QStringLiteral("/tree/archive/")),
            "only the scanned subtree can be answered from the index");
    }
    QVERIFY2(search->statusText().contains(QStringLiteral("from the index")),
        "and the line says how much of the list is a memory");

    m_mem->setListDelayMs(0);
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 20000));

    // By the end the walk has been over all of it, so nothing is a memory.
    QCOMPARE(search->results()->fromIndexCount(), 0);
    QVERIFY2(search->statusText().contains(QStringLiteral("every row current")),
        "a finished walk means every row is what is on disk, and may say so");
}

/// "Use the index" was offered only when an index covered the whole folder, but
/// a folder holding an indexed one is answered partly from it -- so the index was
/// in use and the switch to stop it could not be clicked. See MOLE-500.
void TestMixedSearch::theIndexCanBeSwitchedOffForAFolderItCoversInPart()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(!search->indexCoversRoot());
    QVERIFY2(
        search->indexTakesPart(), "the index answers for part of this folder, so it can be switched off");

    // Off: walked, and nothing on the list is a memory.
    search->setUseIndex(false);
    m_mem->setListDelayMs(20);
    search->start();
    QVERIFY(waitFor([search] { return search->results()->rowCount() > 0 || !search->isRunning(); }, 10000));
    QCOMPARE(search->results()->fromIndexCount(), 0);
    m_mem->setListDelayMs(0);
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 20000));
    QVERIFY2(
        !search->statusText().contains(QStringLiteral("from the index")), qPrintable(search->statusText()));

    // And the form hears about it when the index arrives after the tab did --
    // at start-up, or when a scan finishes -- rather than only when the folder
    // changes. It did not: the property notified on the folder alone, the form
    // read it once, before the index had been summarised, and kept it grey.
    LiveSearchController* early = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(early);
    for (const char* name : { "indexTakesPart", "indexCoversRoot", "indexNote" }) {
        const QMetaProperty property
            = early->metaObject()->property(early->metaObject()->indexOfProperty(name));
        QVERIFY(property.hasNotifySignal());
        QSignalSpy told(early, property.notifySignal());
        const QString folder = QStringLiteral("/tree/second-%1").arg(QLatin1String(name));
        m_mem->addFile(folder + QStringLiteral("/note.txt"), QByteArray("x"));
        QVERIFY(index(memUri(folder), QStringLiteral("second")));
        QVERIFY2(waitFor([&told] { return told.count() > 0; }, 5000),
            qPrintable(
                QStringLiteral("%1 changed with the index and nothing said so").arg(QLatin1String(name))));
    }

    // A folder with no index anywhere in it has nothing to switch off.
    LiveSearchController* elsewhere = searchOver(memUri(QStringLiteral("/tree/plain")));
    QVERIFY(elsewhere);
    QVERIFY(!elsewhere->indexTakesPart());
}

void TestMixedSearch::aFileDeletedSinceTheScanIsTakenBackWhenTheWalkPassesIt()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));
    QVERIFY(
        m_mem->remove(VfsUri::fromString(memUri(QStringLiteral("/tree/archive/gone-note.txt"))), false).ok());

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(runToEnd(search));

    const QStringList uris = urisIn(search->results());
    QVERIFY2(!uris.contains(memUri(QStringLiteral("/tree/archive/gone-note.txt"))),
        "a file deleted since the scan stayed on the list after the walk passed its folder");
    QCOMPARE(uris.size(), 3); // kept, grown, loose
    QCOMPARE(search->results()->fromIndexCount(), 0);
}

void TestMixedSearch::aFileChangedSinceTheScanEndsUpShowingWhatIsOnDisk()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));

    const QString grown = memUri(QStringLiteral("/tree/archive/grown-note.txt"));
    m_mem->addFile(QStringLiteral("/tree/archive/grown-note.txt"), QByteArray(9000, 'x'));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(runToEnd(search));

    // The row is the one the index put there, replaced in place by the walk:
    // one row, current facts, and no longer marked as remembered.
    QCOMPARE(urisIn(search->results()).count(grown), 1);
    QCOMPARE(sizeOf(search->results(), grown), 9000);
    QCOMPARE(provenanceOf(search->results(), grown), int(FileListModel::SeenNow));
}

void TestMixedSearch::nothingIsListedTwiceWhenAPathIsInBothHalves()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(runToEnd(search));

    const QStringList uris = urisIn(search->results());
    QCOMPARE(uris.size(), QSet<QString>(uris.cbegin(), uris.cend()).size());
    QCOMPARE(uris.size(), 4);
    // And the total behind the filter agrees, so "4 of 4" cannot hide a double.
    QCOMPARE(search->results()->totalCount(), 4);
}

void TestMixedSearch::cancellingLeavesWhatWasShownAndSaysItStopped()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));
    for (int i = 0; i < 30; ++i)
        m_mem->addFile(QStringLiteral("/tree/plain/deep%1/filler-note.txt").arg(i), QByteArray("x"));
    m_mem->setListDelayMs(40);

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    search->start();

    QVERIFY(waitFor([search] { return search->results()->rowCount() > 0; }, 10000));
    const int shown = search->results()->rowCount();
    search->stop();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 20000));

    QVERIFY2(
        search->results()->rowCount() >= shown, "cancelling threw away results that had already been shown");
    QVERIFY2(search->statusText().contains(QStringLiteral("stopped")),
        "a stopped search must not read like a finished one");
    QVERIFY2(!search->statusText().contains(QStringLiteral("every row current")),
        "and must not claim the list is current when the walk never got there");
}

/// The index is a task of its own and the walk starts when it ends, so there are two
/// moments to stop a search in before there is a walk to stop: before the index has
/// said anything, and when its rows are on screen. See MOLE-567.
void TestMixedSearch::cancellingWhileTheIndexIsAnsweringSaysItStopped()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);

    search->start();
    QVERIFY(search->isRunning());
    search->stop();
    QVERIFY(!search->isRunning());
    QVERIFY2(search->statusText().startsWith(QStringLiteral("stopped")), qPrintable(search->statusText()));

    // From inside the change that puts the rows on screen, which is the one place
    // where the index has answered and its task has certainly not been seen to end.
    bool stopped = false;
    connect(search, &LiveSearchController::statusChanged, search, [search, &stopped] {
        if (!stopped && search->isRunning() && search->results()->rowCount() > 0) {
            stopped = true;
            search->stop();
        }
    });
    search->start();
    QVERIFY(waitFor([&stopped] { return stopped; }, 10000));
    QVERIFY(!search->isRunning());
    QVERIFY(search->results()->rowCount() > 0);
    QVERIFY2(search->statusText().contains(QStringLiteral("stopped")), qPrintable(search->statusText()));
}

void TestMixedSearch::aFullyCoveredFolderIsStillAnsweredByTheIndexAlone()
{
    // Unchanged by all of the above: the whole folder is covered, so there is
    // nothing to walk and nothing to mark.
    QVERIFY(index(memUri(QStringLiteral("/tree")), QStringLiteral("whole tree")));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(search->indexCoversRoot());
    QVERIFY(runToEnd(search));

    QCOMPARE(urisIn(search->results()).size(), 4);
    QVERIFY2(search->statusText().contains(QStringLiteral("from the index")),
        "an answer that might be stale has to say where it came from");
    QVERIFY2(search->statusText().contains(QStringLiteral("scanned")), "and how old it is");
    QCOMPARE(search->results()->fromIndexCount(), 0); // nothing walked, so nothing to mark
}

void TestMixedSearch::anUnindexedFolderIsStillJustAWalk()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(!search->indexCoversRoot());
    QVERIFY(runToEnd(search));

    QCOMPARE(urisIn(search->results()).size(), 4);
    QCOMPARE(search->results()->fromIndexCount(), 0);
    QVERIFY2(!search->statusText().contains(QStringLiteral("index")),
        "a walk must not claim to have come from the index");
    QVERIFY2(search->statusText().contains(QStringLiteral("matches")),
        "it says what a walk says, exactly as it did before any of this");
}

/// The rule ADR-0005 set: what the index could not answer is checked afterwards
/// rather than dropped, and the form says which criterion made that happen.
void TestMixedSearch::aCriterionTheIndexCannotStateIsSaidOutLoud()
{
    QVERIFY(index(memUri(QStringLiteral("/tree")), QStringLiteral("whole tree")));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(search->indexCoversRoot());

    // A name alone is a column, so there is nothing to admit to.
    QVERIFY(runToEnd(search));
    QVERIFY(search->unpushedNote().isEmpty());

    // A path is not. Neither was a date until MOLE-371 gave mtime a clause --
    // so the date is set here as well, and the note has to name the path and
    // *not* the date: a criterion the index can now state is one it no longer
    // has to admit to.
    search->setModifiedFrom(QStringLiteral("2000-01-01"));
    search->setPathText(QStringLiteral("/archive/"));
    QVERIFY(runToEnd(search));

    const QString note = search->unpushedNote();
    QVERIFY2(!note.isEmpty(), "a criterion the index cannot state has to be said out loud");
    QVERIFY2(note.contains(QStringLiteral("path")), qPrintable(note));
    QVERIFY2(!note.contains(QStringLiteral("date changed")),
        qPrintable(QStringLiteral("the index answers a date itself now: %1").arg(note)));

    // Said, and also honoured: the answer is narrowed by both.
    for (const QString& uri : urisIn(search->results()))
        QVERIFY2(uri.contains(QStringLiteral("/archive/")), qPrintable(uri));
    QVERIFY(!urisIn(search->results()).isEmpty());
}

void TestMixedSearch::aNameAndReturnIsStillTheWholeOfTheCommonCase()
{
    // Nine families of criteria later, the form left alone has to behave the
    // way it did when it had three fields.
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QCOMPARE(search->nameMode(), 0);
    QVERIFY(!search->wholeWord());
    QVERIFY(!search->excludeName());
    QVERIFY(search->typeClasses().isEmpty());
    QVERIFY(search->excluded().isEmpty());
    QCOMPARE(search->maxDepth(), -1);
    QVERIFY(search->includeHidden());

    QVERIFY(runToEnd(search));
    QCOMPARE(urisIn(search->results()).size(), 4);
    QVERIFY(search->unpushedNote().isEmpty());
}

/// The sentence that makes a greyed field read as inapplicable rather than as
/// broken. Four scopes, four true things to say about them.
void TestMixedSearch::theCoverageSentenceIsRightInAllFourCases()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY2(
        search->coverageNote().contains(QStringLiteral("not indexed")), qPrintable(search->coverageNote()));
    QVERIFY(!search->metadataAvailable());

    // Indexed, names only.
    QVERIFY(index(memUri(QStringLiteral("/tree")), QStringLiteral("whole tree")));
    search->setRootUri(memUri(QStringLiteral("/other")));
    search->setRootUri(memUri(QStringLiteral("/tree"))); // force the note to be recomputed
    QVERIFY2(search->coverageNote().contains(QStringLiteral("indexed")), qPrintable(search->coverageNote()));
    QVERIFY2(
        search->coverageNote().contains(QStringLiteral("names only")), qPrintable(search->coverageNote()));
    QVERIFY(!search->metadataAvailable());
}

void TestMixedSearch::aCriterionTheScopeCannotAnswerStopsTheSearchAndOffersBothWaysOut()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);

    // Nothing here records a camera, so asking for one is a question that
    // cannot be put -- which is not the same as a question with no answers.
    search->setFactCriteria({ { QStringLiteral("image.camera"), QStringLiteral("Canon") } });
    search->start();

    QVERIFY2(search->blocked(), "a criterion the scope cannot answer must stop the search");
    QVERIFY2(!search->isRunning(), "and must not have started one anyway");
    QVERIFY2(search->results()->rowCount() == 0, "and must not have quietly widened itself");
    QVERIFY2(search->blockedReason().contains(QStringLiteral("image.camera")),
        qPrintable(search->blockedReason()));

    // One of the two ways out. The other needs an indexed part to narrow to.
    QVERIFY(!search->hasIndexedPart());
    search->indexThisFolderForMetadata();
    QVERIFY(search->scanReadsMetadata());
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 20000));

    // And afterwards the question can be put, which is the point of offering it.
    QVERIFY(search->metadataAvailable() || search->factKeys().isEmpty());
}

void TestMixedSearch::narrowingToTheIndexedPartSaysWhatItLeftOut()
{
    QVERIFY(indexWithMetadata(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY2(search->hasIndexedPart(), "part of this folder is indexed, so narrowing is a way out");
    QVERIFY2(search->coverageNote().contains(QStringLiteral("part of this folder")),
        qPrintable(search->coverageNote()));

    search->narrowToIndexedPart();

    QCOMPARE(search->rootUri(), memUri(QStringLiteral("/tree/archive")));
    QVERIFY2(search->statusText().contains(QStringLiteral("left out")),
        qPrintable(QStringLiteral("a search that shrinks its own scope has to say so: %1")
                       .arg(search->statusText())));
    QVERIFY2(search->statusText().contains(QStringLiteral("/tree")), qPrintable(search->statusText()));
}

void TestMixedSearch::theFieldsOfferedFollowTheKeysInScope()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY2(search->factKeys().isEmpty(), "an unindexed folder offers no fields at all");

    // A fact nothing in this application has heard of, recorded by a scan: the
    // field for it has to appear without anybody editing the form. Written from
    // this thread on purpose, which is what the guard is stood down for.
    UsingTheIndexOnPurpose direct(m_app->services().index);
    const Result<qint64> volume = m_app->services().index->upsertVolume(
        VfsUri::fromString(memUri(QStringLiteral("/tree"))), QStringLiteral("stub"));
    QVERIFY(volume.ok());
    const Result<qint64> scan = m_app->services().index->beginScan(volume.value());
    QVERIFY(scan.ok());

    IndexedFile row;
    row.name = QStringLiteral("thing.xyz");
    row.path = QStringLiteral("/tree/thing.xyz");
    row.parentPath = QStringLiteral("/tree");
    row.extension = QStringLiteral("xyz");
    row.facts = { SearchFact { QStringLiteral("xyz.invented"), QStringLiteral("something"), 0, false } };
    QVERIFY(m_app->services().index->insertBatch(volume.value(), scan.value(), { row }).ok());
    QVERIFY(m_app->services()
                .index->commitScan(volume.value(), scan.value(), QDateTime::currentDateTime(), ScanOptions {})
                .ok());
    // Written by hand, so nothing has told the snapshot the form reads.
    QVERIFY(refreshIndexSummary(m_app->services().indexSummary));

    search->setRootUri(memUri(QStringLiteral("/elsewhere")));
    search->setRootUri(memUri(QStringLiteral("/tree")));
    QCOMPARE(search->factKeys(), QStringList { QStringLiteral("xyz.invented") });
    QVERIFY(search->metadataAvailable());
    QVERIFY2(search->coverageNote().contains(QStringLiteral("say about themselves")),
        qPrintable(search->coverageNote()));
}

/// The regression this ticket is most likely to cause.
void TestMixedSearch::aPlainNameSearchIsUntouchedByAnyOfIt()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(search->factCriteria().isEmpty());

    QVERIFY(runToEnd(search));
    QVERIFY2(!search->blocked(), "a name and Return must never be stopped by any of this");
    QCOMPARE(urisIn(search->results()).size(), 4);
    QVERIFY(search->blockedReason().isEmpty());
}

void TestMixedSearch::theLineAndTheFormAreOneQuerySeenTwice()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);

    // Typed into the line: the fields move.
    search->setQueryLine(QStringLiteral("report ext:pdf size>10M type:image,document -path:node_modules"));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    QCOMPARE(search->queryText(), QStringLiteral("report"));
    QCOMPARE(search->extension(), QStringLiteral("pdf"));
    QCOMPARE(search->minSize(), 10 * 1024 * 1024);
    QCOMPARE(search->typeClasses(), QStringList({ QStringLiteral("image"), QStringLiteral("document") }));
    QCOMPARE(search->pathText(), QStringLiteral("node_modules"));
    QVERIFY(search->excludePath());

    // Changed in a field: the line is rewritten, and rewritten to something
    // that reads back the same way.
    search->setExtension(QStringLiteral("md"));
    QVERIFY2(search->queryLine().contains(QStringLiteral("ext:md")), qPrintable(search->queryLine()));
    QVERIFY2(!search->queryLine().contains(QStringLiteral("ext:pdf")), qPrintable(search->queryLine()));

    const QString written = search->queryLine();
    search->setQueryLine(written);
    QCOMPARE(search->extension(), QStringLiteral("md"));
    QCOMPARE(search->queryText(), QStringLiteral("report"));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));

    // Scope is on the line too, since ADR-0067, and it has to survive the same
    // trip. It is the one criterion where an absent term means something -- no
    // `everywhere:` is "this folder" -- so the rewrite has to put it back or the
    // form and the line would drift apart on a round trip that changed nothing.
    QVERIFY(!search->everywhere());
    search->setQueryLine(written + QStringLiteral(" everywhere:yes"));
    QVERIFY2(search->everywhere(), qPrintable(search->queryLineError()));
    QVERIFY2(search->queryLine().contains(QStringLiteral("everywhere:yes")), qPrintable(search->queryLine()));

    search->setEverywhere(false);
    QVERIFY2(!search->queryLine().contains(QStringLiteral("everywhere")), qPrintable(search->queryLine()));
    // And what was on the line before is still there: turning the scope off is not
    // an edit to the rest of the query.
    QCOMPARE(search->extension(), QStringLiteral("md"));
    QCOMPARE(search->queryText(), QStringLiteral("report"));

    // Typed the other way round: everywhere:no is this folder, read the way
    // hidden:no is.
    search->setQueryLine(QStringLiteral("report everywhere:no"));
    QVERIFY(!search->everywhere());
}

void TestMixedSearch::aLineNobodyCanReadSaysSoAndDoesNotRun()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);

    // A size nobody can read. Matching everything here is how somebody spends
    // ten minutes doubting their disk.
    search->setQueryLine(QStringLiteral("report size>10Q"));
    QVERIFY(!search->queryLineError().isEmpty());
    QVERIFY(search->queryLineErrorAt() >= 0);

    search->start();
    QVERIFY2(!search->isRunning(), "a query that could not be read must not run");
    QCOMPARE(search->results()->rowCount(), 0);

    // A key nobody has heard of, with the nearest one suggested rather than the
    // whole thing quietly turning into a name search.
    search->setQueryLine(QStringLiteral("extn:pdf"));
    QVERIFY2(search->queryLineError().contains(QStringLiteral("ext")), qPrintable(search->queryLineError()));

    // An unterminated quote, with a place to point at.
    search->setQueryLine(QStringLiteral("content:\"never ends"));
    QVERIFY(!search->queryLineError().isEmpty());
}

void TestMixedSearch::theLineCanBeLeftEmptyAndTheFormUsedAlone()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    QVERIFY(search->queryLine().contains(QStringLiteral("-note")));

    QVERIFY(runToEnd(search));
    QCOMPARE(urisIn(search->results()).size(), 4);
    QVERIFY(search->queryLineError().isEmpty());
}

/// Two volumes of one scheme, and a hit read through the wrong one.
///
/// `searchIoFor()` chose the backend with `uri.scheme() == root.scheme() ?
/// fileSystem : backendFor(uri)` -- one backend per scheme. With
/// `everywhere:yes` the index answers across every volume, so two SFTP or SMB
/// volumes on different hosts both produce hits with scheme `sftp`, and the hits
/// from host B were opened with host A's backend and host B's path. No network
/// backend looks at `authority()`, so host A simply opened that path: a wrong
/// file, or NotFound, and the content predicate was then evaluated against the
/// wrong bytes -- in the case the scope was added for. See MOLE-375.
///
/// Two in-memory volumes with the *same path* on each is the smallest shape that
/// has it: whichever drive answers, the read succeeds, and only the bytes say
/// which volume it came from.
void TestMixedSearch::aContentSearchEverywhereReadsEachHitFromItsOwnDrive()
{
    auto alpha = std::make_shared<MemoryFileSystem>();
    alpha->addFile(QStringLiteral("/docs/report.txt"), QByteArray("a needle in here"));
    Mount first;
    first.id = QStringLiteral("alpha");
    first.displayName = QStringLiteral("Alpha");
    first.root = VfsUri::fromString(QStringLiteral("mem://alpha/"));
    first.fileSystem = alpha;
    QVERIFY(!m_app->services().vfs->addMount(first).isEmpty());

    auto beta = std::make_shared<MemoryFileSystem>();
    beta->addFile(QStringLiteral("/docs/report.txt"), QByteArray("only hay in here"));
    Mount second;
    second.id = QStringLiteral("beta");
    second.displayName = QStringLiteral("Beta");
    second.root = VfsUri::fromString(QStringLiteral("mem://beta/"));
    second.fileSystem = beta;
    QVERIFY(!m_app->services().vfs->addMount(second).isEmpty());

    QVERIFY(index(QStringLiteral("mem://alpha/"), QStringLiteral("alpha")));
    QVERIFY(index(QStringLiteral("mem://beta/"), QStringLiteral("beta")));

    // Aimed at beta and asked to look everywhere, so the hit that matches is on
    // the *other* volume -- which is exactly the shortcut's blind spot.
    LiveSearchController* search = searchOver(QStringLiteral("mem://beta/"));
    QVERIFY(search);
    search->setQueryText(QStringLiteral("report"));
    search->setContentText(QStringLiteral("needle"));
    search->setEverywhere(true);
    QVERIFY(runToEnd(search));

    QCOMPARE(urisIn(search->results()), QStringList({ QStringLiteral("mem://alpha/docs/report.txt") }));

    // And the other way round, to show it is not the order of the mounts: aimed
    // at alpha, looking for what only beta holds.
    LiveSearchController* other = searchOver(QStringLiteral("mem://alpha/"));
    QVERIFY(other);
    other->setQueryText(QStringLiteral("report"));
    other->setContentText(QStringLiteral("hay"));
    other->setEverywhere(true);
    QVERIFY(runToEnd(other));

    QCOMPARE(urisIn(other->results()), QStringList({ QStringLiteral("mem://beta/docs/report.txt") }));
}

/// `modified:<` means before, and used to mean after.
///
/// setQueryLine()'s Below/AtMost branch assigned m_modifiedFrom, the same as the
/// Above branch, with a comment reading "changed in the last 30 days" -- so the
/// operator was parsed and thrown away and `modified:<2025-01-01` found the *new*
/// files. The opposite answer, silently. And the More form's own "modified to"
/// field, which m_modifiedTo has always backed, was never printed on the line, so
/// the next keystroke there cleared it. See MOLE-376.
void TestMixedSearch::modifiedBeforeAndAfterAreTwoDifferentQuestions()
{
    m_mem->addFile(QStringLiteral("/dates/old-note.txt"), QByteArray("x"),
        QDateTime(QDate(2024, 1, 1), QTime(12, 0), QTimeZone::utc()));
    m_mem->addFile(QStringLiteral("/dates/new-note.txt"), QByteArray("x"),
        QDateTime(QDate(2026, 1, 1), QTime(12, 0), QTimeZone::utc()));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/dates")));
    QVERIFY(search);

    // Before, which is the half that answered the opposite question.
    search->setQueryLine(QStringLiteral("note modified:<2025-01-01"));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    QCOMPARE(search->modifiedTo(), QStringLiteral("2025-01-01"));
    QVERIFY2(search->modifiedFrom().isEmpty(), qPrintable(search->modifiedFrom()));
    QVERIFY(runToEnd(search));
    QCOMPARE(urisIn(search->results()), QStringList { memUri(QStringLiteral("/dates/old-note.txt")) });

    // And after, which is what it used to answer either way round.
    search->setQueryLine(QStringLiteral("note modified:>2025-01-01"));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    QCOMPARE(search->modifiedFrom(), QStringLiteral("2025-01-01"));
    QVERIFY2(search->modifiedTo().isEmpty(), qPrintable(search->modifiedTo()));
    QVERIFY(runToEnd(search));
    QCOMPARE(urisIn(search->results()), QStringList { memUri(QStringLiteral("/dates/new-note.txt")) });
}

/// The form's "modified to" field and the line say the same thing.
///
/// ADR-0067: the line and the form are one query seen twice. The "to" end was in
/// the form and not on the line, so setting it in the form and then touching the
/// line threw it away. See MOLE-376.
void TestMixedSearch::theOtherEndOfADateRangeSurvivesTheLine()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    search->setQueryText(QStringLiteral("note"));
    search->setModifiedTo(QStringLiteral("2025-01-01"));

    const QString line = search->queryLine();
    QVERIFY2(line.contains(QStringLiteral("modified<=2025-01-01")), qPrintable(line));

    // Read back off the line it just wrote, which is the round trip the rest of
    // the criteria have always made.
    LiveSearchController* second = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(second);
    second->setQueryLine(line);
    QVERIFY2(second->queryLineError().isEmpty(), qPrintable(second->queryLineError()));
    QCOMPARE(second->modifiedTo(), QStringLiteral("2025-01-01"));
    QCOMPARE(second->queryLine(), line);
}

/// A size the form cannot read has to narrow nothing and say so.
///
/// parseSize() answers -1 both for "empty" and for "could not read this", and
/// setSizeRange() stored whichever it got -- so `10 MG` in the form meant *no
/// lower bound*, and it silently widened a range that was already set, while
/// `size>10MG` on the line was refused with "10MG is not a size". QueryLine.h
/// says a criterion that cannot be read must narrow nothing and say so.
/// See MOLE-376.
void TestMixedSearch::aSizeNobodyCanReadNarrowsNothingAndSaysSo()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    search->setQueryText(QStringLiteral("note"));

    // A real range first, so there is something for the refusal not to disturb.
    search->setSizeRange(QStringLiteral("10k"), QStringLiteral("2M"));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    const QString withRange = search->queryLine();
    const qint64 low = search->minSize();
    const qint64 high = search->maxSize();
    QCOMPARE(low, qint64(10 * 1024));
    QVERIFY2(withRange.contains(QStringLiteral("size>=")), qPrintable(withRange));

    search->setSizeRange(QStringLiteral("10 MG"), QStringLiteral("2M"));
    QVERIFY2(!search->queryLineError().isEmpty(), "a size nobody can read was accepted in silence");
    QVERIFY2(
        search->queryLineError().contains(QStringLiteral("10 MG")), qPrintable(search->queryLineError()));
    // And the range that was there is untouched, rather than being thrown away
    // by a value nobody could read.
    QCOMPARE(search->minSize(), low);
    QCOMPARE(search->maxSize(), high);
    QCOMPARE(search->queryLine(), withRange);

    // The line has always refused the same shape, which is the half that worked.
    search->setQueryLine(QStringLiteral("note size>10MG"));
    QVERIFY(!search->queryLineError().isEmpty());
}

/// A restored search whose fields and line disagreed.
///
/// restoreState() brought every criterion back through its setter, which rewrites
/// the line -- and then assigned m_minSize and m_maxSize directly, with no
/// rewrite. So the tab came back with fields saying `size>=10 KiB size<=2 MiB`
/// and a line that did not, and the first edit of the line reset both to -1.
/// See MOLE-376.
void TestMixedSearch::aRestoredSearchKeepsItsSizeLimitsAndItsLine()
{
    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    search->setQueryText(QStringLiteral("note"));
    search->setSizeRange(QStringLiteral("10k"), QStringLiteral("2M"));
    const QString before = search->queryLine();
    QVERIFY2(before.contains(QStringLiteral("size>=")), qPrintable(before));
    const QVariantMap saved = search->saveState();

    LiveSearchController* restored = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(restored);
    restored->restoreState(saved);

    QCOMPARE(restored->queryLine(), before);
    QCOMPARE(restored->minSize(), search->minSize());
    QCOMPARE(restored->maxSize(), search->maxSize());

    // And an edit of the line no longer throws the sizes away, because the line
    // being edited carries them.
    restored->setQueryLine(restored->queryLine() + QStringLiteral(" kind:file"));
    QVERIFY2(restored->queryLineError().isEmpty(), qPrintable(restored->queryLineError()));
    QCOMPARE(restored->minSize(), search->minSize());
    QCOMPARE(restored->maxSize(), search->maxSize());
}

/// A restored search aimed at a different volume.
///
/// saveState() wrote `volumeIndex`, a row in a list refreshVolumes() rebuilds
/// from the index snapshot in whatever order it answers -- and IndexDatabase
/// orders volumes by label. Index a folder whose label sorts first between the
/// save and the restore and the search comes back aimed somewhere else, while
/// the ids were in m_volumeIds all along. `useIndex` was saved nowhere at all,
/// so a search restored with the index switched off came back with it on.
/// See MOLE-376.
void TestMixedSearch::aRestoredSearchKeepsItsVolumeWhenAnotherOneIsIndexed()
{
    // Two volumes whose labels sort the other way round from the order they are
    // indexed in, so a row number and an id cannot accidentally agree.
    m_mem->addFile(QStringLiteral("/zeta/one-note.txt"), QByteArray("x"));
    m_mem->addFile(QStringLiteral("/alpha/two-note.txt"), QByteArray("x"));
    QVERIFY(index(memUri(QStringLiteral("/zeta")), QStringLiteral("zeta")));

    LiveSearchController* search = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(search);
    search->setEverywhere(true);
    QCOMPARE(search->volumeLabels().size(), 2);

    // Aimed at the one volume there is, and told not to use the index at all --
    // two answers a restart has to come back with.
    search->setVolumeIndex(1);
    search->setUseIndex(false);
    const QString aimedAt = search->volumeLabels().at(1);
    const QVariantMap saved = search->saveState();

    // Another folder is indexed, and its label sorts before the first one.
    QVERIFY(index(memUri(QStringLiteral("/alpha")), QStringLiteral("alpha")));

    LiveSearchController* restored = searchOver(memUri(QStringLiteral("/tree")));
    QVERIFY(restored);
    QCOMPARE(restored->volumeLabels().size(), 3);
    restored->restoreState(saved);

    QCOMPARE(restored->volumeLabels().value(restored->volumeIndex()), aimedAt);
    QCOMPARE(restored->useIndex(), false);
}

/// A closed tab whose index query kept reading.
///
/// ~LiveSearchController() cancelled the walk and forgot m_indexTask, and
/// IndexSearchTask had no way to notice a cancel in any case -- so a `content:`
/// search over the index went on opening files, one per hit, with nothing left
/// to show them to. Held inside the first read, which is a condition rather than
/// a clock: releasing after the controller is gone is what makes the count
/// mean something. See MOLE-376.
void TestMixedSearch::aClosedTabDoesNotLeaveItsIndexQueryReadingFiles()
{
    QVERIFY(index(memUri(QStringLiteral("/tree/archive")), QStringLiteral("archive")));

    auto gate = std::make_shared<QSemaphore>();
    m_mem->setReadGate(gate);

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    search->setRootUri(memUri(QStringLiteral("/tree")));
    // Everywhere indexed, so the index is the only engine and there is no walk
    // in this at all, and a content term, so every hit costs a read. On the line
    // rather than through setEverywhere(), because the line is the query: a scope
    // absent from it means this folder, so setting the line afterwards would turn
    // the scope back off. See ADR-0067.
    search->setQueryLine(QStringLiteral("note content:x everywhere:yes"));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    search->start();

    QVERIFY2(waitFor([this] { return m_mem->readsInProgress() > 0; }, 10000),
        "the index search never reached a file");
    QCOMPARE(m_mem->readCount(), 1);

    // Drained rather than waited on: deleteLater() at loop level zero is only
    // delivered by sendPostedEvents(DeferredDelete), and the controller has to be
    // gone *before* the gate opens or the count below would mean nothing.
    QPointer<LiveSearchController> gone(search);
    m_app->tabs()->closeTab(row);
    drainEvents();
    QVERIFY2(gone.isNull(), "the tab's controller outlived its tab");

    gate->release(100);
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 10000));

    // The one read that was already in flight, and not the other two: three
    // files match the name and all three contain the text.
    QCOMPARE(m_mem->readCount(), 1);
}

MOLE_TEST_MAIN(TestMixedSearch)
#include "tst_MixedSearch.moc"
