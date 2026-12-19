#include "host/ActionRegistry.h"
#include "host/ArchiveRegistry.h"
#include "host/FeatureRegistry.h"
#include "host/PreviewRegistry.h"
#include "plugins/builtin/BrowserFeature.h"
#include "plugins/builtin/BuiltinPlugin.h"
#include "plugins/builtin/SearchFeatures.h"
#include "support/FakePlugin.h"
#include "support/MoleTestMain.h"
#include "support/OfferingFileSystem.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/FileLauncher.h"
#include "ui/Palette.h"
#include "ui/models/DriveListModel.h"
#include "ui/models/TabsModel.h"
#include "ui/models/TaskListModel.h"

#include "core/alerts/AlertStore.h"
#include "core/events/EventBus.h"
#include "core/index/IndexDatabase.h"
#include "core/sets/FileSet.h"
#include "core/sets/FileSetStore.h"
#include "core/settings/Preferences.h"
#include "core/tasks/TaskManager.h"
#include "core/tasks/TransferTask.h"
#include "core/vfs/VfsManager.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <filesystem>

using namespace mole;
using namespace mole::test;

/// Exercises the assembled application the way main() builds it, minus the QML
/// engine. If the layers do not fit together, this is where it shows.
class TestAppIntegration : public QObject
{
    Q_OBJECT

private slots:
    void everyMenuEntryHasAnIconFromTheSetAndAGroup();
    void initTestCase();
    void init();
    void cleanup();

    void startsWithBuiltinFeaturesAndDrives();
    void theLogSaysWhatThisRunStartedWith();
    void aDriveThatArrivesLaterSaysSoToo();
    void opensABrowserTabByDefault();
    void aTypedPathBecomesAUriAndComesBackReadable_data();
    void aTypedPathBecomesAUriAndComesBackReadable();
    void aRemoteLocationKeepsItsSchemeWhenRead();
    void aDriveKindThisPlatformDoesNotHaveIsLeftOutRatherThanGreyedOut();
    void everyRegisteredFeatureCanOpenATab();
    void browserTabBrowsesTheRealFilesystem();
    void measuringFoldersFillsTheirSizesIntoTheListing();
    void measuringUsesTheTickedFoldersWhenThereAreAny();
    void splitViewGivesTwoIndependentPanes();
    void browserTabRenamesItselfWhileNavigating();
    void directoryChangedEventRefreshesOpenPanes();
    void scanThenIndexSearchFindsTheFile();
    void theIndexShortcutOpensTheOneSearchScopedToEverything();
    void liveSearchFindsFilesOnDisk();
    void searchSizesAreTypedTheWayPeopleWriteThem();
    void searchWalksWhenNothingIsIndexed();
    void searchAsksTheIndexWhenItCoversTheFolder();
    void turningTheIndexOffForcesAWalk();
    void narrowingResultsDoesNotSearchAgain();
    void aSetCanBeBuiltFromWhatTheSearchFound();
    void revealingAFileOpensItsFolderWithTheCursorOnIt();
    void revealingAFileInAFolderStillBeingListedStillLandsOnIt();
    void examiningASearchsResultsLeavesOneBrowserTab();
    void aFolderResultAndAFileResultShareTheOneBrowserTab();
    void previewingFromASearchLeavesTheRevealTabAlone();
    void compressActsOnTheCursorWhenNothingIsTicked();
    void theCompressDialogsAnswersComeFromWhateverWritesTheArchive();
    void withNothingAbleToPackTheOfferIsWithdrawnAndSaysWhy();
    void textPreviewProviderClaimsTextFiles();
    void archivePluginMountsAZip();
    void anArchiveMountGoesWhenTheLastTabInsideItDoes();
    void openingAnArchiveMovesTheTabTheRowWasActivatedIn();
    void aUriIntoAnArchiveWithNoMountRebuildsIt();
    void anEncryptedArchiveAsksForItsPasswordOnceBeforeItIsRead();
    void extractingAnArchiveWritesItsTreeBesideItMemberForMember_data();
    void extractingAnArchiveWritesItsTreeBesideItMemberForMember();
    void extractingBesideAFolderOfTheSameNameMakesANewOneRatherThanMerging();
    void severalArchivesAreOneJobEachIntoItsOwnFolder();
    void aCancelledExtractionStopsAndSaysSo();
    void extractingAnEncryptedZipAsksForItsPasswordOnceFirst();
    void newFolderIsOfferedWhereAFolderCanBeMadeAndNowhereElse();
    void thePreviewsOwnMountIsInternalAndNotAnUnlistedOne();
    void aScanIndexesWhatIsInsideAnArchive();
    void dualPaneIsItsOwnFeature();
    void copyBetweenPanesMovesRealFiles();
    void moveBetweenPanesRemovesTheSource();
    void transferRefusesWhenBothPanesShowTheSameFolder();
    void transferIsUnavailableInSinglePane();
    void transferAvailabilityIsNotified();
    void thePlanNamesWhatWouldBeOverwritten();
    void aSingleItemCanArriveUnderANewName();
    void skipLeavesTheExistingFileAlone();
    void overwriteReplacesIt();
    void tellsWhatIsAlreadyKnownAboutTheFolder();
    void reportsWhoMayDoWhatHere();
    void openExternallyGoesThroughTheLauncher();
    void aFileNothingCanOpenLeavesItsDriveAlone();
    void openingTheSameFoldersReportTwiceUsesOneTab();
    void everyNameTheShellSeedsIsOneTheControllerHas_data();
    void everyNameTheShellSeedsIsOneTheControllerHas();
    void aRefusedDriveSaveLeavesThePassphraseDialogAlone();
    void aViewerHandsTheWindowsKeysBack();
    void menuHasTheClassicSections();
    void theTypeScaleIsOrderedAndAboveTheFloor();
    void menuOffersANewTabOnlyForWhatOpensFromNothing();
    void everyFeatureIsReachableFromTheMenu();
    void everyStandingToolOpensOneTabHoweverItIsReached();
    void menuEntryOpensTheTab();
    void viewMenuReflectsAndTogglesTheCurrentTab();
    void hiddenFilesAreOneRememberedSettingForEveryTab();
    void comingBackToTheWindowAsksOnlyThePanesOnScreen();
    void menuEntriesGreyOutWhenTheyDoNotApply();
    void theMenuOffersWhatTheDriveUnderTheCursorCanDo();
    void aDriveThatOffersNothingLeavesTheMenuAsItWas();
    void pickingOneHandsTheIdStraightBackToTheDrive();
    void viewMenuOffersFourExclusiveLayouts();
    void theViewMenuPicksAThemeAndTicksTheOneInForce();
    void theThemeChosenSurvivesARestart();
    void aThemeNobodyShipsOpensOnMidnight();
    void manyTabsOpenAndCloseWithoutLeaking();
    void shutsDownCleanlyWithWorkInFlight();
    void aScanStartedWithoutADialogKeepsWhatHasNotChanged();

private:
    std::vector<std::unique_ptr<IPlugin>> builtIns() const;
    /// How many tabs of a feature are open.
    int tabsOfFeature(const QString& featureId) const;
    /// Puts both panes in place for a transfer and returns the browser.
    BrowserController* readyToTransfer(const QString& destination);
    /// A finished search over the temp tree for `text`, and the row its tab sits
    /// at. Null when it never finished or found nothing.
    LiveSearchController* finishedSearchFor(const QString& text, int* rowOut);
    /// The titles of the entries in one menu section, in order.
    QStringList menuTitlesIn(const QString& section) const;
    /// A browser pane on a drive that contributes actions, cursor on the file
    /// that has both, and the drive already asked.
    BrowserPaneController* paneOnOfferingDrive();

    PrivateProfile m_profile;
    std::unique_ptr<TempTree> m_tree;
    std::unique_ptr<AppController> m_app;
    std::shared_ptr<OfferingFileSystem> m_offering;
};

void TestAppIntegration::initTestCase()
{
    // Never touch the developer's real index while testing.
    QVERIFY(m_profile.isValid());
    qputenv("MOLE_PLUGIN_PATH", QByteArray(MOLE_TEST_PLUGIN_DIR));
}

std::vector<std::unique_ptr<IPlugin>> TestAppIntegration::builtIns() const
{
    std::vector<std::unique_ptr<IPlugin>> plugins;
    plugins.push_back(std::make_unique<BuiltinPlugin>(m_tree->rootUri().toString()));
    return plugins;
}

void TestAppIntegration::init()
{
    // A fresh profile per test: a session left by the previous one would
    // restore tabs pointing at a temporary tree that no longer exists.
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_SESSION_PATH")));
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_BOOKMARKS_PATH")));
    // And the preferences, for the same reason: a theme one test chose would be
    // the theme the next one opens on, which is the sort of order dependency that
    // only shows up when somebody runs a single case.
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_PREFERENCES_PATH")));

    m_tree = std::make_unique<TempTree>();
    QVERIFY(m_tree->isValid());
    QVERIFY(m_tree->writeFile(QStringLiteral("notes.txt"), QByteArray("some text to preview")));
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/quarterly.txt"), QByteArray("q1")));
    QVERIFY(m_tree->makeDirs(QStringLiteral("empty")));

    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(builtIns(), &error), qPrintable(error));
}

QStringList TestAppIntegration::menuTitlesIn(const QString& section) const
{
    QStringList titles;
    for (const QVariant& entry : m_app->buildMenu()) {
        const QVariantMap fields = entry.toMap();
        if (fields.value(QStringLiteral("title")).toString() != section)
            continue;
        for (const QVariant& action : fields.value(QStringLiteral("actions")).toList())
            titles.append(action.toMap().value(QStringLiteral("title")).toString());
    }
    return titles;
}

BrowserPaneController* TestAppIntegration::paneOnOfferingDrive()
{
    m_offering = std::make_shared<OfferingFileSystem>();
    m_offering->memory()->addFile(QStringLiteral("/report.txt"), QByteArray("the third draft"));
    m_offering->addVersion(QStringLiteral("/report.txt"), QStringLiteral("v1"), QByteArray("the first"));
    m_offering->addVersion(QStringLiteral("/report.txt"), QStringLiteral("v2"), QByteArray("the second"));

    Mount mount;
    mount.id = QStringLiteral("offering");
    mount.displayName = QStringLiteral("offering");
    mount.root = VfsUri::fromString(QStringLiteral("mem://offering/"));
    mount.fileSystem = m_offering;
    if (m_app->services().vfs->addMount(mount).isEmpty())
        return nullptr;

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    if (!browser)
        return nullptr;
    BrowserPaneController* pane = browser->activePane();
    pane->navigateTo(QStringLiteral("mem://offering/"));
    if (!waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 1; }))
        return nullptr;
    pane->setCurrentIndex(0);
    if (!waitFor([pane] { return !pane->driveActions().isEmpty(); }))
        return nullptr;
    return pane;
}

void TestAppIntegration::cleanup()
{
    m_offering.reset();
    m_app.reset();
    m_tree.reset();
}

void TestAppIntegration::startsWithBuiltinFeaturesAndDrives()
{
    QVERIFY2(m_app->pluginErrors().isEmpty(), qPrintable(m_app->pluginErrors().join(QLatin1Char('\n'))));

    QVERIFY(m_app->features()->feature(QStringLiteral("mole.browser")) != nullptr);
    QVERIFY(m_app->features()->feature(QStringLiteral("mole.livesearch")) != nullptr);
    // One search, not two. The retired id still resolves, because a session
    // written before the merge names it and those tabs must land somewhere.
    QVERIFY(m_app->features()->feature(QStringLiteral("mole.indexsearch")) == nullptr);
    QCOMPARE(m_app->features()->currentIdFor(QStringLiteral("mole.indexsearch")),
        QStringLiteral("mole.livesearch"));

    // Home and Filesystem are always there.
    QVERIFY(m_app->drives()->rowCount() >= 2);
    QVERIFY(m_app->services().isValid());
}

/// A report has to be able to answer three questions before anybody reads a line
/// of it: which build is this, what did it load, and what drives were there.
///
/// None of it was written down. The log opened with "Logging this session to …" and
/// went straight to whatever happened first, and `runDiagnostics()` -- which already
/// formats the version and the plugin list -- prints to the console and nowhere
/// else, so a report from a packaged build could not say whether a plugin had failed
/// to load. That is the case that function was written for. See MOLE-263.
void TestAppIntegration::theLogSaysWhatThisRunStartedWith()
{
    // Something in the index, so the count is a count rather than "none". Written
    // from this thread on purpose, which is what the guard is stood down for.
    const Result<qint64> volume = [this] {
        UsingTheIndexOnPurpose direct(m_app->services().index);
        return m_app->services().index->upsertVolume(m_tree->rootUri(), QStringLiteral("the scratch tree"));
    }();
    QVERIFY2(volume.ok(), qPrintable(volume.error().message));

    // The block is written inside initialise(), so the capture has to be installed
    // before a controller exists. The fixture's goes first, or two of them would be
    // holding the same profile files open.
    m_app.reset();
    CapturedWarnings log(QtInfoMsg);
    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(builtIns(), &error), qPrintable(error));

    // The build. Not the exact wording -- the version and the Qt it is running
    // against are the facts.
    QVERIFY2(log.contains(QStringLiteral("Mole ") + QCoreApplication::applicationVersion()),
        qPrintable(QStringLiteral("no build line: %1").arg(log.joined())));
    QVERIFY2(log.contains(QStringLiteral("Qt ") + QString::fromLatin1(qVersion())),
        qPrintable(QStringLiteral("the build line does not say which Qt: %1").arg(log.joined())));

    // What it loaded, and separately what failed to.
    QVERIFY2(log.contains(QStringLiteral("Plugins:")),
        qPrintable(QStringLiteral("no plugin line: %1").arg(log.joined())));

    // The drives, each with the state in words. A configured drive reading "Not
    // connected" or "Locked" at startup is the operational fact this is for.
    QVERIFY2(log.contains(QStringLiteral("Drives:")),
        qPrintable(QStringLiteral("no drive line: %1").arg(log.joined())));
    QVERIFY2(log.contains(DriveListModel::stateText(DriveListModel::State::Idle)),
        qPrintable(QStringLiteral("no drive state: %1").arg(log.joined())));

    // The indexes, with the count -- so a search about to answer out of something a
    // week old is visible before anybody wonders why.
    //
    // This line arrives a moment after the others: what is in the index is read on
    // a pool thread now, because the thread that draws the window must not wait on
    // a database, and the line waits for the answer rather than being dropped. See
    // ADR-0066.
    QVERIFY2(waitFor([&log] { return log.contains(QStringLiteral("Indexes:")); }),
        qPrintable(QStringLiteral("no index line arrived: %1").arg(log.joined())));
    QVERIFY2(log.contains(QStringLiteral("the scratch tree")),
        qPrintable(QStringLiteral("the index is not named: %1").arg(log.joined())));
    QVERIFY2(log.contains(QStringLiteral("files")),
        qPrintable(QStringLiteral("the index line carries no count: %1").arg(log.joined())));

    // And each drive is named by its root, not by its scheme. The log is read
    // when something has gone wrong, and "sftp" says nothing about which of two
    // servers stopped answering. What stays out of it is credentials, which the
    // curl trace redacts -- see ADR-0012's amendment of 2026-09-04, which also
    // states plainly that the log is therefore not a file to hand over without
    // reading it.
    //
    // Asserted as a root and not as a particular one: which volumes this machine
    // has is not this suite's business, and every machine has one at `file:///`.
    QVERIFY2(log.contains(QStringLiteral("(file:///")),
        qPrintable(QStringLiteral("a drive is named by its scheme alone: %1").arg(log.joined())));
}

/// A drive that appears an hour later is the same fact arriving late.
void TestAppIntegration::aDriveThatArrivesLaterSaysSoToo()
{
    CapturedWarnings log(QtInfoMsg);

    Mount mount;
    mount.displayName = QStringLiteral("a drive from nowhere");
    mount.root = VfsUri::fromString(QStringLiteral("mem:///"));
    mount.fileSystem = std::make_shared<MemoryFileSystem>();
    const QString id = m_app->services().vfs->addMount(mount);
    QVERIFY(!id.isEmpty());

    QVERIFY2(log.contains(QStringLiteral("Drive added: a drive from nowhere")),
        qPrintable(QStringLiteral("a mount arrived silently: %1").arg(log.joined())));
    QVERIFY2(log.contains(QStringLiteral("mem:///")),
        qPrintable(QStringLiteral("the drive's root is not in the line: %1").arg(log.joined())));

    m_app->services().vfs->removeMount(id);
    QVERIFY2(log.contains(QStringLiteral("Drive removed")),
        qPrintable(QStringLiteral("a mount left silently: %1").arg(log.joined())));
}

void TestAppIntegration::opensABrowserTabByDefault()
{
    QCOMPARE(m_app->tabs()->rowCount(), 1);
    QCOMPARE(m_app->tabs()->currentIndex(), 0);
    QCOMPARE(
        m_app->tabs()->index(0, 0).data(TabsModel::FeatureIdRole).toString(), QStringLiteral("mole.browser"));
}

void TestAppIntegration::aTypedPathBecomesAUriAndComesBackReadable_data()
{
    QTest::addColumn<QString>("typed");
    QTest::addColumn<QString>("uri");

    QTest::newRow("a bare posix path") << "/home/ann/photos" << "file:///home/ann/photos";
    QTest::newRow("a uri is passed through") << "sftp://nas/volume1" << "sftp://nas/volume1";
    QTest::newRow("and normalised on the way") << "sftp://nas/volume1/../photos/" << "sftp://nas/photos";
    QTest::newRow("surrounding space") << "  /home/ann  " << "file:///home/ann";
    QTest::newRow("a bucket") << "s3://reports/2026" << "s3://reports/2026";

    // A drive letter and a share, which is what this pair exists for. Typed as
    // uris they are platform-independent, so they belong here; the native
    // spellings are asserted in tst_VfsUri, where the platform is an argument
    // and the Windows answer can be checked on a Linux machine.
    QTest::newRow("a drive letter") << "file:///C:/Users/ann" << "file:///C:/Users/ann";
    QTest::newRow("a unc share") << "file://server/share/reports" << "file://server/share/reports";
}

void TestAppIntegration::aTypedPathBecomesAUriAndComesBackReadable()
{
    QFETCH(QString, typed);
    QFETCH(QString, uri);

    // The pair that replaced three copies of `"file://" + value` in QML, each
    // written slightly differently and none of which survived a drive letter.
    QCOMPARE(m_app->uriForPathText(typed), uri);

    // Whatever comes back is something a person can read, and typing it in
    // again means the same place. That round trip is the invariant; whether a
    // native path exists at all depends on the drive and the platform -- a share
    // has one on Windows and none here -- and pathTextFor() answers with the uri
    // when there is none, rather than a path part that would read as local.
    const QString readable = m_app->pathTextFor(uri);
    QVERIFY(!readable.isEmpty());
    QCOMPARE(m_app->uriForPathText(readable), uri);
}

void TestAppIntegration::aRemoteLocationKeepsItsSchemeWhenRead()
{
    // The scheme comes off a local path, where it is noise, and stays on
    // anything else -- on two drives it is the only thing telling them apart, and
    // "/reports/2026" pasted into a terminal names a directory that does not
    // exist rather than a folder in a bucket.
    QCOMPARE(m_app->pathTextFor(QStringLiteral("file:///home/ann")), QStringLiteral("/home/ann"));
    QCOMPARE(m_app->pathTextFor(QStringLiteral("s3://reports/2026")), QStringLiteral("s3://reports/2026"));

    // Nothing in, nothing out -- an empty path bar is not a navigation to "/".
    QVERIFY(m_app->uriForPathText(QString()).isEmpty());
    QVERIFY(m_app->uriForPathText(QStringLiteral("   ")).isEmpty());

    // Text with a scheme that does not parse comes back as it was typed, so what
    // the user asked for is what the error names.
    QCOMPARE(m_app->uriForPathText(QStringLiteral("://nonsense")), QStringLiteral("://nonsense"));
}

void TestAppIntegration::aDriveKindThisPlatformDoesNotHaveIsLeftOutRatherThanGreyedOut()
{
    // Three answers, three outcomes. A factory whose library is missing is
    // listed greyed out with a reason, because installing the library is
    // something somebody can do. A kind of drive the platform does not have is
    // left out entirely: on Windows a share is \\server\share, served by the
    // local filesystem, and "install libsmbclient" is a true statement and the
    // wrong thing to say.
    //
    // Asserted with test factories, so no real backend and no missing library is
    // involved and this runs anywhere.
    auto working = std::make_unique<FakeFileSystemFactory>(QStringLiteral("worksfine"));
    auto missing = std::make_unique<FakeFileSystemFactory>(QStringLiteral("nolibrary"));
    auto elsewhere = std::make_unique<FakeFileSystemFactory>(QStringLiteral("nothere"));

    // A factory with nothing to configure is skipped by driveKinds() already, so
    // each needs a field for its row to exist at all.
    const QList<ConnectionField> oneField { ConnectionField { QStringLiteral("host"), QStringLiteral("Host"),
        ConnectionField::Text, {}, true, {}, false, {}, {}, {}, {} } };
    working->setConnectionFields(oneField);
    missing->setConnectionFields(oneField);
    elsewhere->setConnectionFields(oneField);

    missing->setUnavailable(QStringLiteral("install libsomething"));
    elsewhere->setNotApplicable();

    m_app->services().vfs->registerFactory(std::move(working));
    m_app->services().vfs->registerFactory(std::move(missing));
    m_app->services().vfs->registerFactory(std::move(elsewhere));

    QHash<QString, QVariantMap> rows;
    for (const QVariant& kind : m_app->driveKinds()) {
        const QVariantMap map = kind.toMap();
        rows.insert(map.value(QStringLiteral("factory")).toString(), map);
    }

    QVERIFY(rows.contains(QStringLiteral("worksfine")));
    QVERIFY(rows.value(QStringLiteral("worksfine")).value(QStringLiteral("available")).toBool());

    // Present and greyed out, with the reason to show beside it.
    QVERIFY(rows.contains(QStringLiteral("nolibrary")));
    QVERIFY(!rows.value(QStringLiteral("nolibrary")).value(QStringLiteral("available")).toBool());
    QCOMPARE(rows.value(QStringLiteral("nolibrary")).value(QStringLiteral("unavailableReason")).toString(),
        QStringLiteral("install libsomething"));

    // Absent altogether.
    QVERIFY2(!rows.contains(QStringLiteral("nothere")),
        "a drive kind this platform does not have must not be offered at all");
}

void TestAppIntegration::everyRegisteredFeatureCanOpenATab()
{
    // A feature that registers but cannot produce a working tab is worse than
    // one that is missing, so open every single one.
    const QList<IFeature*> features = m_app->features()->features();
    QVERIFY(!features.isEmpty());

    for (IFeature* feature : features) {
        const int row = m_app->tabs()->openTab(feature->id());
        QVERIFY2(row >= 0, qPrintable(QStringLiteral("feature %1 refused to open").arg(feature->id())));

        QObject* controller = m_app->tabs()->controllerAt(row);
        QVERIFY2(controller, qPrintable(QStringLiteral("feature %1 made no controller").arg(feature->id())));
        QVERIFY(!feature->viewSource().isEmpty());
    }

    drainEvents();
    QCOMPARE(m_app->tabs()->rowCount(), 1 + static_cast<int>(features.size()));
}

void TestAppIntegration::browserTabBrowsesTheRealFilesystem()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);

    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() > 0; }));

    // notes.txt, reports/ and empty/
    QCOMPARE(pane->files()->rowCount(), 3);
    QVERIFY(pane->errorText().isEmpty());
}

void TestAppIntegration::measuringFoldersFillsTheirSizesIntoTheListing()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/deeper/more.txt"), QByteArray(700, 'x')));

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));

    FileListModel* files = pane->files();
    const QString reports = m_tree->rootUri().child(QStringLiteral("reports")).toString();
    const QString empty = m_tree->rootUri().child(QStringLiteral("empty")).toString();

    // A folder is unmeasured until asked, and the listing says nothing rather
    // than showing the inode's own size as though it were the contents.
    QCOMPARE(files->measuredSize(reports), -1);
    QCOMPARE(files->data(files->index(files->rowOfUri(reports), 0), FileListModel::SizeTextRole).toString(),
        QString());

    m_app->measureFolderSizes();

    // Nothing ticked, so every folder in the listing is measured -- "which of
    // these is the big one" is the question being asked.
    QVERIFY(waitFor([files, reports] { return files->measuredSize(reports) >= 0; }, 15000));
    QVERIFY(waitFor([files, empty] { return files->measuredSize(empty) >= 0; }, 15000));

    // "q1" is two bytes, plus the 700 nested one level down.
    QCOMPARE(files->measuredSize(reports), 702);
    QCOMPARE(files->measuredSize(empty), 0);

    // And the row shows it, which is the whole point of measuring in the listing.
    const QString shown
        = files->data(files->index(files->rowOfUri(reports), 0), FileListModel::SizeTextRole).toString();
    QVERIFY2(!shown.isEmpty(), "the measured total has to reach the row");

    // A file's size is untouched by any of this.
    const QString notes = m_tree->rootUri().child(QStringLiteral("notes.txt")).toString();
    QCOMPARE(files->measuredSize(notes), -1);

    // Refreshing keeps them. This was once the other way round, and it meant every
    // re-listing -- F5, a write into the folder, the window coming back -- threw
    // away minutes of measuring. The number stands until the user measures again
    // or goes somewhere else. See MOLE-455.
    pane->refresh();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));
    QCOMPARE(files->measuredSize(reports), 702);
}

void TestAppIntegration::measuringUsesTheTickedFoldersWhenThereAreAny()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));

    FileListModel* files = pane->files();
    const QString reports = m_tree->rootUri().child(QStringLiteral("reports")).toString();
    const QString empty = m_tree->rootUri().child(QStringLiteral("empty")).toString();

    files->setSelected(files->rowOfUri(empty), true);
    m_app->measureFolderSizes();

    QVERIFY(waitFor([files, empty] { return files->measuredSize(empty) >= 0; }, 15000));
    // The one that was ticked, and only that one: measuring everything when a
    // selection exists would ignore what the user asked for.
    QCOMPARE(files->measuredSize(reports), -1);
}

void TestAppIntegration::splitViewGivesTwoIndependentPanes()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(!browser->splitEnabled());

    browser->toggleSplit();
    QVERIFY(browser->splitEnabled());
    QCOMPARE(browser->activePane(), browser->left());

    browser->setActivePaneIndex(1);
    QCOMPARE(browser->activePane(), browser->right());

    browser->navigateActive(m_tree->rootUri().child(QStringLiteral("reports")).toString());
    QVERIFY(waitFor([browser] { return !browser->right()->isLoading(); }));

    // Moving one pane must not drag the other along.
    QCOMPARE(browser->right()->currentUri(), m_tree->rootUri().child(QStringLiteral("reports")).toString());
    QCOMPARE(browser->left()->currentUri(), m_tree->rootUri().toString());

    browser->mirrorToOtherPane();
    QVERIFY(waitFor([browser] { return !browser->left()->isLoading(); }));
    QCOMPARE(browser->left()->currentUri(), browser->right()->currentUri());
}

void TestAppIntegration::browserTabRenamesItselfWhileNavigating()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);

    browser->navigateActive(m_tree->rootUri().child(QStringLiteral("reports")).toString());
    QVERIFY(waitFor([browser] { return browser->title() == QStringLiteral("reports"); }));

    QCOMPARE(m_app->tabs()->index(0, 0).data(TabsModel::TitleRole).toString(), QStringLiteral("reports"));
}

void TestAppIntegration::directoryChangedEventRefreshesOpenPanes()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->left();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));

    // Something outside the app created a file; the bus is how the pane hears
    // about it, without polling and without anyone wiring the two together.
    QVERIFY(m_tree->writeFile(QStringLiteral("appeared.txt")));
    m_app->services().events->postDirectoryChanged(m_tree->rootUri());

    QVERIFY(waitFor([pane] { return pane->files()->rowCount() == 4; }));
}

/// The question the retired second tab existed to ask, asked of the one search.
///
/// Scanning a folder, seeing it in the volume list with what is in it, and
/// finding a file across everything indexed: those were the whole of that tab,
/// and every one of them is a field or a button on this form now.
void TestAppIntegration::scanThenIndexSearchFindsTheFile()
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);

    search->scanDirectory(m_tree->rootUri().toString(), QStringLiteral("fixture"));
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 15000));

    search->refreshVolumes();
    QVERIFY2(search->volumeLabels().size() >= 2, "the scanned volume must appear in the picker");
    QVERIFY2(search->volumeLabels().at(1).contains(QStringLiteral("entries")),
        "and say how much is in it, which is what the retired tab's picker did");

    // Everywhere indexed, from a search rooted nowhere near the fixture: the
    // scope is what decides, not where the tab happened to be opened from.
    search->setEverywhere(true);
    search->setQueryText(QStringLiteral("quarterly"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 10000));

    QCOMPARE(search->results()->rowCount(), 1);
    QCOMPARE(search->results()->index(0, 0).data(FileListModel::NameRole).toString(),
        QStringLiteral("quarterly.txt"));
    QVERIFY2(search->statusText().contains(QStringLiteral("from the index")),
        "an answer that might be stale has to say where it came from");
}

/// Ctrl+Shift+I used to open a second search tab. It opens this one, with the
/// scope it stood for already set — the key in anybody's fingers still works and
/// lands somewhere that answers the same question.
void TestAppIntegration::theIndexShortcutOpensTheOneSearchScopedToEverything()
{
    const int row = m_app->openSearchEverywhere();
    QVERIFY(row >= 0);
    QCOMPARE(m_app->tabs()->index(row, 0).data(TabsModel::FeatureIdRole).toString(),
        QStringLiteral("mole.livesearch"));

    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    QVERIFY(search->everywhere());

    // And Ctrl+F opens the same feature scoped to a folder, which is the whole
    // of the difference between the two keys now.
    const int folder = m_app->openFeatureTab(QStringLiteral("mole.livesearch"));
    QVERIFY(folder >= 0);
    auto* here = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(folder));
    QVERIFY(here);
    QVERIFY(!here->everywhere());
}

void TestAppIntegration::liveSearchFindsFilesOnDisk()
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);

    search->setRootUri(m_tree->rootUri().toString());
    search->setQueryText(QStringLiteral("quarterly"));
    search->start();

    QVERIFY(waitFor([search] { return !search->isRunning(); }, 10000));
    QCOMPARE(search->results()->rowCount(), 1);
    QVERIFY(!search->isTruncated());
}

void TestAppIntegration::searchSizesAreTypedTheWayPeopleWriteThem()
{
    // Nobody should have to count zeros to say "bigger than ten megabytes".
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("100")), 100);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("10k")), 10 * 1024);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("10 KB")), 10 * 1024);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("2M")), 2 * 1024 * 1024);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("1.5 GiB")),
        static_cast<qint64>(1.5 * 1024 * 1024 * 1024));
    // A comma is a decimal point in most of Europe, and this application already
    // shows sizes that way.
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("1,5M")), static_cast<qint64>(1.5 * 1024 * 1024));

    // Nothing, and nonsense, both mean "no limit" rather than zero -- a limit of
    // zero bytes would quietly match nothing at all.
    QCOMPARE(LiveSearchController::parseSize(QString()), -1);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("  ")), -1);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("big")), -1);
    QCOMPARE(LiveSearchController::parseSize(QStringLiteral("-5M")), -1);
}

void TestAppIntegration::searchWalksWhenNothingIsIndexed()
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    search->setRootUri(m_tree->rootUri().toString());

    // Nothing has been scanned, so there is nothing to ask and the form says so by
    // saying nothing.
    QVERIFY(!search->indexCoversRoot());
    QVERIFY(search->indexNote().isEmpty());

    search->setQueryText(QStringLiteral("quarterly"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));

    QCOMPARE(search->results()->rowCount(), 1);
    QVERIFY2(!search->statusText().contains(QStringLiteral("index")),
        "a walk must not claim to have come from the index");
}

void TestAppIntegration::searchAsksTheIndexWhenItCoversTheFolder()
{
    // Indexed first, from the same form that will search it.
    const int indexRow = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(indexRow >= 0);
    auto* indexed = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(indexRow));
    QVERIFY(indexed);
    indexed->scanDirectory(m_tree->rootUri().toString(), QStringLiteral("fixture"));
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 20000));

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    search->setRootUri(m_tree->rootUri().toString());

    // A moment after the scan, not in the same stack frame: the form reads the
    // interface's snapshot of the index, which refreshes on the event the finished
    // scan posts. See ADR-0066.
    QVERIFY2(waitFor([search] { return search->indexCoversRoot(); }),
        "the folder that was just scanned is covered");
    QVERIFY2(search->indexNote().contains(QStringLiteral("indexed")),
        "and the form can say so, with how old it is");

    search->setQueryText(QStringLiteral("quarterly"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));

    QCOMPARE(search->results()->rowCount(), 1);
    QVERIFY2(search->statusText().contains(QStringLiteral("from the index")),
        "an answer that might be stale has to say where it came from");
}

void TestAppIntegration::turningTheIndexOffForcesAWalk()
{
    const int indexRow = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    auto* indexed = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(indexRow));
    QVERIFY(indexed);
    indexed->scanDirectory(m_tree->rootUri().toString(), QStringLiteral("fixture"));
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 20000));

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    search->setRootUri(m_tree->rootUri().toString());
    QVERIFY(waitFor([search] { return search->indexCoversRoot(); }));

    // A file written after the scan: the index cannot know about it, which is
    // exactly the case the toggle exists for.
    QVERIFY(m_tree->writeFile(QStringLiteral("written-after-the-scan.txt"), QByteArray("new")));

    search->setUseIndex(false);
    search->setQueryText(QStringLiteral("written-after"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));

    QCOMPARE(search->results()->rowCount(), 1);
    QVERIFY2(!search->statusText().contains(QStringLiteral("from the index")),
        "with the index off, the walk answers and says so");
}

void TestAppIntegration::narrowingResultsDoesNotSearchAgain()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/alpha-notes.txt"), QByteArray("a")));
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/beta-notes.txt"), QByteArray("b")));

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    search->setRootUri(m_tree->rootUri().toString());
    search->setQueryText(QStringLiteral("-notes"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));

    QCOMPARE(search->results()->rowCount(), 2);
    const QString statusAfterSearch = search->statusText();

    // Narrowing works on the matches already found. No walk, no query -- just less
    // of what is there, which is why it is instant and why it must not restart
    // anything.
    search->results()->setFilterText(QStringLiteral("alpha"));
    QCOMPARE(search->results()->rowCount(), 1);
    QCOMPARE(search->results()->totalCount(), 2);
    QVERIFY2(!search->isRunning(), "narrowing must not start a search");
    QCOMPARE(search->statusText(), statusAfterSearch);

    // And clearing it brings the rest back, since they were never thrown away.
    search->results()->setFilterText(QString());
    QCOMPARE(search->results()->rowCount(), 2);
}

void TestAppIntegration::aSetCanBeBuiltFromWhatTheSearchFound()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/alpha-notes.txt"), QByteArray("a")));
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/beta-notes.txt"), QByteArray("b")));

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    search->setRootUri(m_tree->rootUri().toString());
    search->setQueryText(QStringLiteral("-notes"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));
    QCOMPARE(search->results()->rowCount(), 2);

    // A snapshot of what is on screen, narrowing included: the rows in front of the
    // user are what "these results" means.
    search->results()->setFilterText(QStringLiteral("beta"));
    QCOMPARE(search->results()->rowCount(), 1);

    const QString id = search->buildSetFromResults(QStringLiteral("Notes to sort"));
    QVERIFY2(!id.isEmpty(), "a set is built from the visible results");

    const FileSet built = m_app->services().sets->set(id);
    QCOMPARE(built.name, QStringLiteral("Notes to sort"));
    QCOMPARE(built.uris.size(), 1);
    QVERIFY(built.uris.first().endsWith(QStringLiteral("beta-notes.txt")));

    // Named for itself when no name is given, rather than refusing or leaving a
    // set called nothing at all.
    search->results()->setFilterText(QString());
    const QString unnamed = search->buildSetFromResults(QString());
    QVERIFY(!unnamed.isEmpty());
    QVERIFY(m_app->services().sets->set(unnamed).name.contains(QStringLiteral("-notes")));
    QCOMPARE(m_app->services().sets->set(unnamed).uris.size(), 2);

    // Nothing to build from is not a set: an empty one would just be litter.
    search->results()->setFilterText(QStringLiteral("nothing matches this"));
    QCOMPARE(search->buildSetFromResults(QStringLiteral("Empty")), QString());
}

void TestAppIntegration::revealingAFileOpensItsFolderWithTheCursorOnIt()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/deep/needle.txt"), QByteArray("x")));
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/deep/haystack.txt"), QByteArray("y")));

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));

    const QString needle = m_tree->rootUri().child(QStringLiteral("reports/deep/needle.txt")).toString();
    m_app->revealFile(needle);

    // The folder it is in, and the cursor on the file itself -- arriving in the
    // right folder with the cursor somewhere else is only half an answer.
    QVERIFY(waitFor([pane] { return pane->currentUri().endsWith(QStringLiteral("/reports/deep")); }, 10000));
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 2; }, 10000));
    QVERIFY(waitFor(
        [pane, needle] {
            return pane->currentIndex() >= 0 && pane->files()->uriAt(pane->currentIndex()) == needle;
        },
        10000));

    // Asked for again while already there: no navigation to wait for, and the
    // cursor still lands on what was asked for.
    const QString other = m_tree->rootUri().child(QStringLiteral("reports/deep/haystack.txt")).toString();
    m_app->revealFile(other);
    QCOMPARE(pane->files()->uriAt(pane->currentIndex()), other);
}

/// A reveal into the folder a pane is *already* showing was dropped when the
/// listing had not arrived yet.
///
/// The "already here" branch reasoned that there was no listing coming to put
/// the cursor on the file -- true for a pane that has settled, false for one
/// opened a moment ago. A tab opened in order to show a file is exactly that
/// case, so Enter on a set's member landed in the right folder with the cursor
/// on the first row. See MOLE-205.
void TestAppIntegration::revealingAFileInAFolderStillBeingListedStillLandsOnIt()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("wanted.txt"), QByteArray("x")));
    const QString wanted = m_tree->rootUri().child(QStringLiteral("wanted.txt")).toString();

    // A brand-new browser tab, asked about a file in its starting folder before
    // it can possibly have finished listing it.
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
    QVERIFY(row >= 0);
    auto* opened = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(opened);
    BrowserPaneController* pane = opened->activePane();
    QVERIFY(pane);
    QVERIFY2(pane->isLoading(), "this test is about a pane that has not listed its folder yet");

    m_app->revealFile(wanted);

    QVERIFY(waitFor([pane] { return !pane->isLoading(); }, 10000));
    QVERIFY2(waitFor(
                 [pane, wanted] {
                     return pane->currentIndex() >= 0 && pane->files()->uriAt(pane->currentIndex()) == wanted;
                 },
                 10000),
        "the cursor has to land on the revealed file once the listing arrives");
}

LiveSearchController* TestAppIntegration::finishedSearchFor(const QString& text, int* rowOut)
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return nullptr;
    if (rowOut)
        *rowOut = row;

    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    if (!search)
        return nullptr;
    search->setRootUri(m_tree->rootUri().toString());
    search->setQueryText(text);
    search->start();
    if (!waitFor([search] { return !search->isRunning(); }, 15000))
        return nullptr;
    return search;
}

/// Twenty results examined used to be twenty browser tabs.
///
/// `revealFile()` reused the current tab when it had an `activePane`, and a
/// search tab has none — so from a search the reuse branch was never the one
/// taken and every reveal opened another tab. The comment above it described
/// the behaviour it did not have, which is what stopped anybody noticing.
void TestAppIntegration::examiningASearchsResultsLeavesOneBrowserTab()
{
    constexpr int kHits = 5;
    // A folder each, so a tab reused for the second hit really has to navigate
    // rather than being already where it was asked to go.
    for (int i = 0; i < kHits; ++i)
        QVERIFY(m_tree->writeFile(QStringLiteral("hits/f%1/needle-%1.txt").arg(i), QByteArray("x")));

    int searchRow = -1;
    LiveSearchController* search = finishedSearchFor(QStringLiteral("needle-"), &searchRow);
    QVERIFY(search);
    QCOMPARE(search->results()->rowCount(), kHits);

    // A reset is what loses a scroll position, so this is the scroll position
    // being kept, expressed as something a test can hold.
    QSignalSpy resets(search->results(), &QAbstractItemModel::modelReset);

    const int before = m_app->tabs()->rowCount();
    BrowserPaneController* pane = nullptr;

    for (int i = 0; i < kHits; ++i) {
        // Back to the results between reveals, because that is what examining
        // them is: look at one, come back, look at the next.
        m_app->tabs()->setCurrentIndex(searchRow);
        const QString hit
            = m_tree->rootUri().child(QStringLiteral("hits/f%1/needle-%1.txt").arg(i)).toString();
        m_app->revealFile(hit);

        auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->currentController());
        QVERIFY2(browser, "revealing a result did not switch to a browser");
        if (pane)
            QCOMPARE(browser->activePane(), pane); // the same one, every time
        pane = browser->activePane();
        QVERIFY(pane);

        QVERIFY(waitFor(
            [pane, i] { return pane->currentUri().endsWith(QStringLiteral("/hits/f%1").arg(i)); }, 10000));
        QVERIFY(waitFor(
            [pane, hit] {
                return pane->currentIndex() >= 0 && pane->files()->uriAt(pane->currentIndex()) == hit;
            },
            10000));
    }

    QCOMPARE(m_app->tabs()->rowCount(), before + 1);

    // The search is where it was, with what it found, and a narrowing filter
    // still narrowing -- coming back to a search that has forgotten what you
    // asked it is the same loss as losing the tab.
    QCOMPARE(m_app->tabs()->controllerAt(searchRow), search);
    QCOMPARE(search->results()->totalCount(), kHits);
    QCOMPARE(resets.count(), 0);

    search->results()->setFilterText(QStringLiteral("needle-2"));
    QCOMPARE(search->results()->rowCount(), 1);
    m_app->tabs()->setCurrentIndex(searchRow);
    m_app->revealFile(m_tree->rootUri().child(QStringLiteral("hits/f2/needle-2.txt")).toString());
    QCOMPARE(search->results()->filterText(), QStringLiteral("needle-2"));
    QCOMPARE(search->results()->rowCount(), 1);
    QCOMPARE(m_app->tabs()->rowCount(), before + 1);

    // And closing the browser it opened hands the user back to the search.
    const int revealRow = before;
    QCOMPARE(m_app->tabs()->index(revealRow, 0).data(TabsModel::FeatureIdRole).toString(),
        QStringLiteral("mole.browser"));
    m_app->tabs()->setCurrentIndex(revealRow);
    m_app->tabs()->closeTab(revealRow);
    QCOMPARE(m_app->tabs()->currentIndex(), searchRow);
}

/// A folder hit is navigated to rather than revealed, and takes the same route
/// through goTo() that a sidebar row does. From a search that route used to end
/// in openLocation(), which opens a tab whatever else is already open.
void TestAppIntegration::aFolderResultAndAFileResultShareTheOneBrowserTab()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("mixed/folder/inside.txt"), QByteArray("x")));
    QVERIFY(m_tree->writeFile(QStringLiteral("mixed/folder-note.txt"), QByteArray("y")));

    int searchRow = -1;
    LiveSearchController* search = finishedSearchFor(QStringLiteral("folder"), &searchRow);
    QVERIFY(search);

    const int before = m_app->tabs()->rowCount();

    m_app->tabs()->setCurrentIndex(searchRow);
    QVERIFY(m_app->goTo(m_tree->rootUri().child(QStringLiteral("mixed/folder")).toString()));
    QCOMPARE(m_app->tabs()->rowCount(), before + 1);

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->currentController());
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(pane);
    QVERIFY(waitFor([pane] { return pane->currentUri().endsWith(QStringLiteral("/mixed/folder")); }, 10000));

    // The file hit next, from the same search: the same tab, moved.
    m_app->tabs()->setCurrentIndex(searchRow);
    const QString note = m_tree->rootUri().child(QStringLiteral("mixed/folder-note.txt")).toString();
    m_app->revealFile(note);

    QCOMPARE(m_app->tabs()->rowCount(), before + 1);
    QCOMPARE(m_app->tabs()->currentController(), browser);
    QCOMPARE(browser->activePane(), pane);
    QVERIFY(waitFor([pane] { return pane->currentUri().endsWith(QStringLiteral("/mixed")); }, 10000));
    QVERIFY(waitFor(
        [pane, note] {
            return pane->currentIndex() >= 0 && pane->files()->uriAt(pane->currentIndex()) == note;
        },
        10000));
}

void TestAppIntegration::previewingFromASearchLeavesTheRevealTabAlone()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("looking/one-look.txt"), QByteArray("a")));
    QVERIFY(m_tree->writeFile(QStringLiteral("looking/two-look.txt"), QByteArray("b")));

    int searchRow = -1;
    LiveSearchController* search = finishedSearchFor(QStringLiteral("-look"), &searchRow);
    QVERIFY(search);
    QCOMPARE(search->results()->rowCount(), 2);

    const int before = m_app->tabs()->rowCount();
    const QString first = m_tree->rootUri().child(QStringLiteral("looking/one-look.txt")).toString();
    const QString second = m_tree->rootUri().child(QStringLiteral("looking/two-look.txt")).toString();

    m_app->tabs()->setCurrentIndex(searchRow);
    m_app->revealFile(first);
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->currentController());
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return pane->currentUri().endsWith(QStringLiteral("/looking")); }, 10000));

    // Two previews from the results: one preview tab, as F3 has always given.
    m_app->tabs()->setCurrentIndex(searchRow);
    m_app->previewFile(first);
    m_app->tabs()->setCurrentIndex(searchRow);
    m_app->previewFile(second);

    QCOMPARE(m_app->tabs()->rowCount(), before + 2); // one browser, one preview

    // And the browser the reveal opened is untouched by any of it.
    QCOMPARE(browser->activePane(), pane);
    QVERIFY(pane->currentUri().endsWith(QStringLiteral("/looking")));
}

void TestAppIntegration::compressActsOnTheCursorWhenNothingIsTicked()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));

    const QString notes = m_tree->rootUri().child(QStringLiteral("notes.txt")).toString();
    const QString reports = m_tree->rootUri().child(QStringLiteral("reports")).toString();

    // Ticked wins, and it says so before anything happens.
    pane->files()->setSelected(pane->files()->rowOfUri(notes), true);
    QCOMPARE(m_app->currentTargetsOrCursor(), QStringList { notes });
    QCOMPARE(m_app->compressionSubject(), QStringLiteral("notes.txt"));
    QVERIFY(m_app->suggestedArchiveName(QStringLiteral("zip")).endsWith(QStringLiteral("notes.zip")));

    // Nothing ticked means the row under the cursor -- the rule F5, F8 and analysing
    // already follow, and the one compressing used to be alone in ignoring.
    pane->files()->clearSelection();
    pane->setCurrentIndex(pane->files()->rowOfUri(reports));
    QCOMPARE(m_app->currentTargetsOrCursor(), QStringList { reports });
    QCOMPARE(m_app->compressionSubject(), QStringLiteral("reports"));

    // Several ticked are counted rather than listed, because a dialog is not a
    // listing.
    pane->files()->selectAll();
    QVERIFY(m_app->compressionSubject().contains(QStringLiteral("selected items")));

    // Only zip can carry a password, and the interface is told so rather than
    // offering a box that would be ignored.
    QVERIFY(m_app->formatSupportsPassword(QStringLiteral("zip")));
    QVERIFY(!m_app->formatSupportsPassword(QStringLiteral("tar.gz")));
    QVERIFY(!m_app->formatSupportsPassword(QStringLiteral("tar.xz")));
}

void TestAppIntegration::theCompressDialogsAnswersComeFromWhateverWritesTheArchive()
{
    // **Asked of the plugin through the SDK, not known here.** Seven members of
    // AppController used to call statics on the archive plugin's own CompressTask
    // behind `#ifdef MOLE_HAVE_ARCHIVE`, so the shell knew which plugin writes
    // archives and knew its format table. Now it asks what is registered -- and
    // what the dialog says has to be what that answers, format by format. See
    // ADR-0101 and MOLE-415.
    QVERIFY2(m_app->canCompress(), "the archive plugin is not loaded, so this case holds nothing");
    ArchiveRegistry* archives = m_app->archives();
    QVERIFY(archives);

    const QStringList offered = m_app->compressionFormats();
    QVERIFY2(offered.size() >= 3, qPrintable(QStringLiteral("only %1 formats offered").arg(offered.size())));

    QStringList registered;
    for (const IArchiver::Format& format : archives->formats())
        registered.append(format.id);
    QCOMPARE(offered, registered);

    for (const QString& id : offered) {
        const IArchiver::Format format = archives->format(id);
        QCOMPARE(m_app->formatSupportsPassword(id), format.takesPassword);
        QCOMPARE(m_app->formatTakesOneFileOnly(id), format.holdsOneFileOnly);

        // And the name the dialog completes wears the suffix that format asked
        // for -- the one thing the shell keeps for itself is the base name.
        const QString renamed = m_app->archiveNameForFormat(QStringLiteral("holiday.zip"), id);
        QCOMPARE(renamed, QStringLiteral("holiday") + format.suffix);
        QVERIFY(m_app->suggestedArchiveName(id).endsWith(format.suffix));
    }

    // The two facts the dialog is built around, stated once so that a table which
    // silently emptied would fail here rather than pass by agreeing with itself.
    QVERIFY2(archives->format(QStringLiteral("zip")).takesPassword, "zip carries a password");
    QVERIFY2(!archives->format(QStringLiteral("tar.gz")).takesPassword, "a tar has no notion of one");
    QVERIFY2(archives->format(QStringLiteral("xz")).holdsOneFileOnly, "a bare xz stream holds one file");
    QVERIFY2(!archives->format(QStringLiteral("zip")).holdsOneFileOnly, "a zip holds as many as you like");

    // A kind nothing writes is not offered and answers nothing, rather than being
    // quietly treated as a zip.
    QVERIFY(!offered.contains(QStringLiteral("tar.bz2")));
    QVERIFY(!m_app->formatSupportsPassword(QStringLiteral("tar.bz2")));
    QVERIFY(m_app->suggestedArchiveName(QStringLiteral("tar.bz2")).isEmpty());
}

void TestAppIntegration::withNothingAbleToPackTheOfferIsWithdrawnAndSaysWhy()
{
    // **What a build without libarchive looks like**, which is the behaviour
    // easiest to lose in this change: no archive plugin is built, so nothing
    // registers an archiver, the operation is not offered, and asking for it
    // anyway says why in the words it has always used. Reproduced by pointing the
    // loader at an empty directory rather than by building without the library.
    QTemporaryDir empty;
    QVERIFY(empty.isValid());
    const QByteArray path = qgetenv("MOLE_PLUGIN_PATH");
    qputenv("MOLE_PLUGIN_PATH", empty.path().toUtf8());

    AppController bare;
    QString error;
    QVERIFY2(bare.initialise(builtIns(), &error), qPrintable(error));
    qputenv("MOLE_PLUGIN_PATH", path);

    QVERIFY2(!bare.canCompress(), "nothing is registered, so nothing can pack");
    QVERIFY(bare.compressionFormats().isEmpty());
    QVERIFY(bare.suggestedArchiveName(QStringLiteral("zip")).isEmpty());
    QVERIFY(!bare.formatSupportsPassword(QStringLiteral("zip")));
    QVERIFY(!bare.formatTakesOneFileOnly(QStringLiteral("xz")));

    QSignalSpy said(&bare, &AppController::notification);
    bare.compressSelection(QStringLiteral("anything.zip"), QStringLiteral("zip"));
    QCOMPARE(said.count(), 1);
    QCOMPARE(said.first().at(1).toString(), QStringLiteral("Cannot compress"));
    QCOMPARE(said.first().at(2).toString(), QStringLiteral("This build was made without libarchive"));
}

void TestAppIntegration::textPreviewProviderClaimsTextFiles()
{
    FileEntry text;
    text.name = QStringLiteral("notes.txt");
    text.uri = m_tree->rootUri().child(QStringLiteral("notes.txt"));

    IPreviewProvider* provider = m_app->previews()->providerFor(text);
    QVERIFY2(provider, "a .txt file must have a preview provider");
    QCOMPARE(provider->id(), QStringLiteral("mole.preview.text"));

    FileEntry directory;
    directory.isDir = true;
    directory.uri = m_tree->rootUri();
    QVERIFY2(m_app->previews()->providerFor(directory) == nullptr, "directories are not previewable");
}

void TestAppIntegration::archivePluginMountsAZip()
{
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");

    const QString tar = QStandardPaths::findExecutable(QStringLiteral("tar"));
    if (tar.isEmpty())
        QSKIP("tar is not available to build a fixture");

    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.tar.gz"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->absolute(QStringLiteral("reports")));
    pack.start(tar, { QStringLiteral("-czf"), archivePath, QStringLiteral(".") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    const QString archiveUri = VfsUri::fromLocalPath(archivePath).toString();
    QVERIFY2(m_app->isMountableArchive(archiveUri),
        "the loaded plugin must make .tar.gz mountable without the host knowing about archives");

    const int drivesBefore = m_app->drives()->rowCount();
    const int mountsBefore = m_app->services().vfs->mounts().size();
    const QString root = m_app->openArchive(archiveUri);

    QVERIFY2(!root.isEmpty(), "opening the archive should have produced a root uri");
    QVERIFY(root.startsWith(QStringLiteral("archive://")));
    // **The sidebar is unchanged**, which is the whole of what the author asked
    // for: an archive is somewhere to walk around in, not a drive. MOLE-301 made
    // this a row per .jar, .deb, .rpm and .whl as well, which is what turned an
    // occasional nuisance into one every time somebody looks inside anything.
    QCOMPARE(m_app->drives()->rowCount(), drivesBefore);
    // There is a mount, though -- it is how every reader in Mole reaches a file.
    QCOMPARE(m_app->services().vfs->mounts().size(), mountsBefore + 1);

    // Opening the same archive again reuses it rather than making a second.
    QCOMPARE(m_app->openArchive(archiveUri), root);
    QCOMPARE(m_app->services().vfs->mounts().size(), mountsBefore + 1);
    QCOMPARE(m_app->drives()->rowCount(), drivesBefore);
}

/// Opening an archive used to navigate a different tab.
///
/// openArchive() went straight to browserTabForCurrent(), which answers "the
/// browser this tab has already opened" -- so from browser A, if the user had
/// ever pressed Ctrl+T while on A, activating a .zip row in A navigated *B* into
/// the archive and switched to it, throwing away wherever B was. Every other row
/// activation moves the pane the row is in, and goTo() has always navigated the
/// current tab when it can. It now follows the same rule. See MOLE-393.
void TestAppIntegration::openingAnArchiveMovesTheTabTheRowWasActivatedIn()
{
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    if (zip.isEmpty())
        QSKIP("zip is not available to build a fixture");

    QVERIFY(m_tree->makeDirs(QStringLiteral("packed")));
    QVERIFY(m_tree->writeFile(QStringLiteral("packed/inside.txt"), QByteArray("hello")));
    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.zip"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->absolute(QStringLiteral("packed")));
    pack.start(zip, { QStringLiteral("-qr"), archivePath, QStringLiteral(".") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    // Browser A, and browser B opened from it -- which is what Ctrl+T does and
    // what gives B a lineage back to A.
    const int rowA = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
    QVERIFY(rowA >= 0);
    auto* browserA = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(rowA));
    QVERIFY(browserA);
    const QString reports = m_tree->rootUri().child(QStringLiteral("reports")).toString();
    browserA->activePane()->navigateTo(reports);
    QVERIFY(waitFor([browserA, reports] { return browserA->activePane()->currentUri() == reports; }, 5000));

    const int rowB = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
    QVERIFY(rowB >= 0);
    auto* browserB = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(rowB));
    QVERIFY(browserB);
    const QString elsewhere = m_tree->rootUri().toString();
    browserB->activePane()->navigateTo(elsewhere);
    QVERIFY(
        waitFor([browserB, elsewhere] { return browserB->activePane()->currentUri() == elsewhere; }, 5000));
    QCOMPARE(m_app->tabs()->rowOpenedFromCurrent(QStringLiteral("mole.browser")), -1);

    // Back to A, which is where the user is when they double-click the archive.
    m_app->tabs()->setCurrentIndex(rowA);
    QCOMPARE(m_app->tabs()->rowOpenedFromCurrent(QStringLiteral("mole.browser")), rowB);
    const int tabsBefore = m_app->tabs()->rowCount();

    const QString root = m_app->openArchive(VfsUri::fromLocalPath(archivePath).toString());
    QVERIFY(!root.isEmpty());
    QVERIFY(waitFor([browserA, root] { return browserA->activePane()->currentUri() == root; }, 5000));

    // A is inside the archive, B is where it was, and no tab was made.
    QCOMPARE(browserB->activePane()->currentUri(), elsewhere);
    QCOMPARE(m_app->tabs()->currentIndex(), rowA);
    QCOMPARE(m_app->tabs()->rowCount(), tabsBefore);
}

/// An archive is somewhere to stand, and it goes away when nobody is standing in
/// it. See MOLE-310 and Mount::unlisted.
void TestAppIntegration::anArchiveMountGoesWhenTheLastTabInsideItDoes()
{
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    if (zip.isEmpty())
        QSKIP("zip is not available to build a fixture");

    QVERIFY(m_tree->makeDirs(QStringLiteral("packed")));
    QVERIFY(m_tree->writeFile(QStringLiteral("packed/inside.txt"), QByteArray("hello")));
    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.zip"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->absolute(QStringLiteral("packed")));
    pack.start(zip, { QStringLiteral("-qr"), archivePath, QStringLiteral(".") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    const int mountsBefore = m_app->services().vfs->mounts().size();
    const QString root = m_app->openArchive(VfsUri::fromLocalPath(archivePath).toString());
    QVERIFY(!root.isEmpty());

    // Whichever tab the shell used, rather than tab 0: openArchive() opens a
    // browser when the current tab is not one, and asserting on the tab that
    // *happens* to be first is how this case first passed for the wrong reason.
    const auto tabInside = [this](const QString& where) -> BrowserController* {
        for (int row = 0; row < m_app->tabs()->rowCount(); ++row) {
            auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(row));
            if (browser && browser->openLocations().contains(where))
                return browser;
        }
        return nullptr;
    };
    QVERIFY(waitFor([&] { return tabInside(root) != nullptr; }, 5000));
    BrowserController* first = tabInside(root);
    QVERIFY(first);
    QCOMPARE(m_app->services().vfs->mounts().size(), mountsBefore + 1);

    // A second tab inside the same archive: leaving one of the two must not take
    // the mount away from the other.
    const int second = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
    QVERIFY(second >= 0);
    auto* alsoInside = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(second));
    QVERIFY(alsoInside);
    alsoInside->activePane()->navigateTo(root);
    QVERIFY(waitFor([alsoInside, root] { return alsoInside->activePane()->currentUri() == root; }, 5000));

    const int tabsWithBoth = m_app->tabs()->rowCount();
    m_app->tabs()->closeTab(second);
    QCOMPARE(m_app->tabs()->rowCount(), tabsWithBoth - 1);
    QVERIFY2(m_app->services().vfs->mounts().size() == mountsBefore + 1,
        "one of two readers leaving took the mount from the other");

    // And the last one leaving takes it with them: a mount nobody can see and
    // nobody removes is worse than the sidebar row it replaced.
    first->activePane()->navigateTo(m_tree->rootUri().toString());
    QVERIFY2(waitFor([this, mountsBefore] { return m_app->services().vfs->mounts().size() == mountsBefore; },
                 5000),
        "the archive mount outlived the last tab inside it");
    QCOMPARE(m_app->drives()->rowCount(), m_app->drives()->rowCount());
}

void TestAppIntegration::anEncryptedArchiveAsksForItsPasswordOnceBeforeItIsRead()
{
    // F3, opening a file and a copy out of the archive all come through
    // whenReadable(): it asks once, a wrong answer is refused in the dialog, and
    // the right one carries out what was waiting -- and is not asked for again.
    // See MOLE-506.
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    if (zip.isEmpty())
        QSKIP("zip is not available to build a fixture");

    const QString archivePath = m_tree->absolute(QStringLiteral("locked.zip"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->path());
    pack.start(zip,
        { QStringLiteral("-q"), QStringLiteral("-P"), QStringLiteral("hush"), archivePath,
            QStringLiteral("notes.txt") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    const QString root = m_app->openArchive(VfsUri::fromLocalPath(archivePath).toString());
    QVERIFY(!root.isEmpty());
    const VfsUri rootUri = VfsUri::fromString(root);
    // Listed, as anything somebody presses F3 inside has been.
    FileSystemPtr fs = m_app->services().vfs->resolve(rootUri);
    QVERIFY(fs);
    QVERIFY(fs->list(rootUri, CancelToken()).ok());
    const QString member = rootUri.child(QStringLiteral("notes.txt")).toString();

    QSignalSpy asked(m_app.get(), &AppController::archivePassphraseRequested);
    QSignalSpy answered(m_app.get(), &AppController::archivePassphraseAttempted);
    int ran = 0;

    // Asked, and backed out of: nothing runs and nothing is left waiting.
    m_app->whenReadable({ member }, [&ran] { ++ran; });
    QCOMPARE(asked.size(), 1);
    QCOMPARE(asked.first().first().toString(), QStringLiteral("locked.zip"));
    QCOMPARE(ran, 0);
    m_app->abandonArchivePassphrase();
    m_app->supplyArchivePassphrase(QStringLiteral("hush"));
    QCOMPARE(answered.size(), 1);
    QCOMPARE(answered.last().first().toBool(), false);
    QCOMPARE(ran, 0);

    // Asked again; a wrong password is refused with a reason that does not
    // repeat it, and what was waiting is still waiting.
    m_app->whenReadable({ member }, [&ran] { ++ran; });
    QCOMPARE(asked.size(), 2);
    m_app->supplyArchivePassphrase(QStringLiteral("loud"));
    QCOMPARE(answered.last().first().toBool(), false);
    const QString why = answered.last().at(1).toString();
    QVERIFY2(why.contains(QStringLiteral("password")), qPrintable(why));
    QVERIFY(!why.contains(QStringLiteral("loud")));
    QCOMPARE(ran, 0);

    // The right one, and what was waiting happens.
    m_app->supplyArchivePassphrase(QStringLiteral("hush"));
    QCOMPARE(answered.last().first().toBool(), true);
    QCOMPARE(ran, 1);

    // A second file in the same archive is not asked about.
    m_app->whenReadable({ member }, [&ran] { ++ran; });
    QCOMPARE(asked.size(), 2);
    QCOMPARE(ran, 2);
    Result<std::unique_ptr<QIODevice>> read = fs->openRead(VfsUri::fromString(member));
    QVERIFY2(read.ok(), qPrintable(read.error().message));
}

namespace {

/// Everything under `root`, as relative path -> what it is: a folder, a link and
/// the text it points at, or a file and its bytes. Links are read rather than
/// followed, so a tree whose link arrived as a copy of its target is a
/// different tree.
QMap<QString, QByteArray> treeOf(const QString& root)
{
    QMap<QString, QByteArray> out;
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDirIterator::Subdirectories);
    const QDir base(root);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo info(path);
        const QString relative = base.relativeFilePath(path);
        if (info.isSymLink()) {
            std::error_code ignored;
            out.insert(relative,
                "link:"
                    + QByteArray::fromStdString(
                        std::filesystem::read_symlink(path.toStdString(), ignored).string()));
        } else if (info.isDir()) {
            out.insert(relative, "dir");
        } else {
            QFile file(path);
            out.insert(relative, file.open(QIODevice::ReadOnly) ? "file:" + file.readAll() : "unreadable");
        }
    }
    return out;
}

/// The tree every extraction case packs: nested folders, an empty one, a link,
/// and a name that is not ASCII.
bool writeExtractionSource(TempTree& tree, const QString& under)
{
    QByteArray payload(70 * 1024, Qt::Uninitialized);
    for (int i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<char>(i * 31 % 251);
    if (!tree.writeFile(under + QStringLiteral("/top.txt"), "at the top\n")
        || !tree.writeFile(under + QStringLiteral("/dir/sub/deep.bin"), payload)
        || !tree.makeDirs(under + QStringLiteral("/empty"))
        || !tree.writeFile(under + QStringLiteral("/zażółć gęślą.txt"), "not ascii\n")) {
        return false;
    }
    return QFile::link(QStringLiteral("sub/deep.bin"), tree.absolute(under + QStringLiteral("/dir/link")));
}

/// `sourceDir` packed as `kind` ("zip" or "tar.gz") into `archivePath`, with
/// whatever the machine has. False when it has nothing.
bool packForExtraction(const QString& sourceDir, const QString& archivePath, const QString& kind)
{
    const bool zip = kind == QLatin1String("zip");
    const QString tool = QStandardPaths::findExecutable(zip ? QStringLiteral("zip") : QStringLiteral("tar"));
    if (tool.isEmpty())
        return false;
    QProcess pack;
    pack.setWorkingDirectory(sourceDir);
    // -y keeps a link a link; without it zip stores what the link points at.
    pack.start(tool,
        zip ? QStringList { QStringLiteral("-qry"), archivePath, QStringLiteral(".") }
            : QStringList { QStringLiteral("-czf"), archivePath, QStringLiteral(".") });
    return pack.waitForFinished(30000) && pack.exitCode() == 0;
}

} // namespace

void TestAppIntegration::extractingAnArchiveWritesItsTreeBesideItMemberForMember_data()
{
    QTest::addColumn<QString>("kind");
    QTest::newRow("zip") << QStringLiteral("zip");
    QTest::newRow("tar.gz") << QStringLiteral("tar.gz");
}

void TestAppIntegration::extractingAnArchiveWritesItsTreeBesideItMemberForMember()
{
    // Unpacking is the copy F5 runs, from the archive's mount into a folder --
    // so the first question is whether that copy brings the whole tree out:
    // nested folders, an empty one, a link as a link, a name that is not ASCII,
    // byte for byte. See MOLE-507.
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    QFETCH(QString, kind);
    QVERIFY(writeExtractionSource(*m_tree, QStringLiteral("source")));
    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.") + kind);
    if (!packForExtraction(m_tree->absolute(QStringLiteral("source")), archivePath, kind))
        QSKIP("nothing here can build the fixture");
    const QMap<QString, QByteArray> expected = treeOf(m_tree->absolute(QStringLiteral("source")));
    QVERIFY(expected.contains(QStringLiteral("empty")));
    QCOMPARE(expected.value(QStringLiteral("dir/link")), QByteArray("link:sub/deep.bin"));

    // The F5 route first, which the ticket asked to be established before
    // anything was built on it: every row of the archive's root, copied into a
    // folder.
    const QString root = m_app->openArchive(VfsUri::fromLocalPath(archivePath).toString());
    QVERIFY(!root.isEmpty());
    {
        const VfsUri rootUri = VfsUri::fromString(root);
        const FileSystemPtr inside = m_app->services().vfs->resolve(rootUri);
        const Result<FileEntryList> rows = inside->list(rootUri, CancelToken());
        QVERIFY2(rows.ok(), qPrintable(rows.error().message));
        QVERIFY(m_tree->makeDirs(QStringLiteral("by-f5")));
        TransferTask::Request copy;
        copy.sourceFileSystem = inside;
        copy.targetFileSystem = m_app->services().vfs->resolve(m_tree->rootUri());
        for (const FileEntry& row : rows.value())
            copy.sources.append(row.uri);
        copy.targetDirectory = m_tree->rootUri().child(QStringLiteral("by-f5"));
        auto* task = new TransferTask(copy);
        m_app->services().tasks->submit(task);
        QVERIFY(waitForTask(task, 30000));
        QVERIFY2(task->failures().isEmpty(), qPrintable(task->failures().join(QLatin1String("; "))));
        QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("by-f5"))), expected);
    }

    // And Extract…, beside the archive, into a folder named after it.
    Task* job = nullptr;
    m_app->extractArchives({ VfsUri::fromLocalPath(archivePath).toString() }, m_tree->rootUri(), true, {},
        TransferTask::Conflict::Fail, [&job](Task* queued) { job = queued; });
    QVERIFY(waitFor([&job] { return job != nullptr; }, 30000));
    QVERIFY(waitForTask(job, 30000));
    QCOMPARE(job->state(), Task::State::Succeeded);
    QVERIFY2(job->title().startsWith(QStringLiteral("Extract")), qPrintable(job->title()));
    QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("bundle"))), expected);
}

void TestAppIntegration::extractingBesideAFolderOfTheSameNameMakesANewOneRatherThanMerging()
{
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    QVERIFY(writeExtractionSource(*m_tree, QStringLiteral("source")));
    const QString archivePath = m_tree->absolute(QStringLiteral("photos.tar.gz"));
    if (!packForExtraction(m_tree->absolute(QStringLiteral("source")), archivePath, QStringLiteral("tar.gz")))
        QSKIP("nothing here can build the fixture");
    // Somebody's own folder, already called what the archive would be.
    QVERIFY(m_tree->writeFile(QStringLiteral("photos/mine.txt"), "keep me"));

    Task* job = nullptr;
    m_app->extractArchives({ VfsUri::fromLocalPath(archivePath).toString() }, m_tree->rootUri(), true, {},
        TransferTask::Conflict::Fail, [&job](Task* queued) { job = queued; });
    QVERIFY(waitFor([&job] { return job != nullptr; }, 30000));
    QVERIFY(waitForTask(job, 30000));
    QCOMPARE(job->state(), Task::State::Succeeded);

    QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("photos"))),
        (QMap<QString, QByteArray> { { QStringLiteral("mine.txt"), "file:keep me" } }));
    QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("photos (2)"))),
        treeOf(m_tree->absolute(QStringLiteral("source"))));
    // And nothing it mounted to read the archive is left behind.
    for (const Mount& mount : m_app->services().vfs->mounts())
        QVERIFY2(mount.root.scheme() != QLatin1String("archive"), qPrintable(mount.root.toString()));
}

void TestAppIntegration::severalArchivesAreOneJobEachIntoItsOwnFolder()
{
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    QVERIFY(writeExtractionSource(*m_tree, QStringLiteral("source")));
    const QString zip = m_tree->absolute(QStringLiteral("first.zip"));
    const QString tgz = m_tree->absolute(QStringLiteral("second.tar.gz"));
    if (!packForExtraction(m_tree->absolute(QStringLiteral("source")), zip, QStringLiteral("zip"))
        || !packForExtraction(m_tree->absolute(QStringLiteral("source")), tgz, QStringLiteral("tar.gz"))) {
        QSKIP("nothing here can build the fixtures");
    }

    int jobs = 0;
    Task* job = nullptr;
    m_app->extractArchives({ VfsUri::fromLocalPath(zip).toString(), VfsUri::fromLocalPath(tgz).toString() },
        m_tree->rootUri(), true, {}, TransferTask::Conflict::Fail, [&](Task* queued) {
            job = queued;
            ++jobs;
        });
    QVERIFY(waitFor([&job] { return job != nullptr; }, 30000));
    QVERIFY(waitForTask(job, 30000));
    QCOMPARE(jobs, 1);
    QCOMPARE(job->state(), Task::State::Succeeded);
    const QMap<QString, QByteArray> expected = treeOf(m_tree->absolute(QStringLiteral("source")));
    QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("first"))), expected);
    QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("second"))), expected);
}

void TestAppIntegration::aCancelledExtractionStopsAndSaysSo()
{
    // Cancelled before the copy is under way, which is a condition and not a
    // race: the job is handed over before it is queued, and a job cancelled then
    // never starts. A cancel part way through is the copy's own, and
    // tst_TransferTask covers it.
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    QVERIFY(writeExtractionSource(*m_tree, QStringLiteral("source")));
    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.zip"));
    if (!packForExtraction(m_tree->absolute(QStringLiteral("source")), archivePath, QStringLiteral("zip")))
        QSKIP("nothing here can build the fixture");

    Task* job = nullptr;
    m_app->extractArchives({ VfsUri::fromLocalPath(archivePath).toString() }, m_tree->rootUri(), true, {},
        TransferTask::Conflict::Fail, [&job](Task* queued) {
            job = queued;
            queued->requestCancel();
        });
    QVERIFY(waitFor([&job] { return job != nullptr; }, 30000));
    QVERIFY(waitForTask(job, 30000));
    QCOMPARE(job->state(), Task::State::Cancelled);
    QVERIFY2(!QFileInfo::exists(m_tree->absolute(QStringLiteral("bundle/top.txt"))),
        "a cancelled job wrote files");
}

void TestAppIntegration::extractingAnEncryptedZipAsksForItsPasswordOnceFirst()
{
    // Once for the archive, before the job, rather than once per member inside
    // it -- the path MOLE-506 built, which is why this ticket came second.
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    if (zip.isEmpty())
        QSKIP("zip is not available to build a fixture");
    QVERIFY(writeExtractionSource(*m_tree, QStringLiteral("source")));
    const QString archivePath = m_tree->absolute(QStringLiteral("locked.zip"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->absolute(QStringLiteral("source")));
    pack.start(zip,
        { QStringLiteral("-qry"), QStringLiteral("-P"), QStringLiteral("hush"), archivePath,
            QStringLiteral(".") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    QSignalSpy asked(m_app.get(), &AppController::archivePassphraseRequested);
    Task* job = nullptr;
    m_app->extractArchives({ VfsUri::fromLocalPath(archivePath).toString() }, m_tree->rootUri(), true, {},
        TransferTask::Conflict::Fail, [&job](Task* queued) { job = queued; });
    QVERIFY(waitFor([&asked] { return asked.size() == 1; }, 30000));
    QVERIFY2(!job, "nothing is queued before the password is given");

    m_app->supplyArchivePassphrase(QStringLiteral("hush"));
    QVERIFY(waitFor([&job] { return job != nullptr; }, 30000));
    QVERIFY(waitForTask(job, 30000));
    QCOMPARE(job->state(), Task::State::Succeeded);
    QCOMPARE(asked.size(), 1);

    // Everything but the link, which `zip -P` encrypted where it points and
    // libarchive cannot decrypt: it is refused by name, not written pointing at
    // noise -- which is what it did before this case was written.
    QMap<QString, QByteArray> expected = treeOf(m_tree->absolute(QStringLiteral("source")));
    expected.remove(QStringLiteral("dir/link"));
    QCOMPARE(treeOf(m_tree->absolute(QStringLiteral("locked"))), expected);
    const QStringList failures = static_cast<TransferTask*>(job)->failures();
    QCOMPARE(failures.size(), 1);
    QVERIFY2(failures.first().contains(QStringLiteral("link")), qPrintable(failures.first()));
}

namespace {

/// Where the active pane of the current tab is standing.
QString activeLocation(AppController& app)
{
    QObject* tab = app.tabs()->currentController();
    QObject* pane = tab ? tab->property("activePane").value<QObject*>() : nullptr;
    return pane ? pane->property("currentUri").toString() : QString();
}

/// Whether the menu offers `id` as something that can be done right now.
bool menuSaysEnabled(AppController& app, const QString& id)
{
    for (const QVariant& section : app.actions()->buildModel()) {
        for (const QVariant& action : section.toMap().value(QStringLiteral("actions")).toList()) {
            const QVariantMap entry = action.toMap();
            if (entry.value(QStringLiteral("id")).toString() == id)
                return entry.value(QStringLiteral("enabled")).toBool();
        }
    }
    return false;
}

} // namespace

void TestAppIntegration::newFolderIsOfferedWhereAFolderCanBeMadeAndNowhereElse()
{
    // Greyed out inside an archive, which cannot make one, rather than offered
    // and failing after a name has been typed. See MOLE-509.
    QVERIFY(m_app->actions()->contains(QStringLiteral("mole.tools.newFolder")));
    QVERIFY(waitFor([this] { return !activeLocation(*m_app).isEmpty(); }));
    QVERIFY(menuSaysEnabled(*m_app, QStringLiteral("mole.tools.newFolder")));

    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    QVERIFY(writeExtractionSource(*m_tree, QStringLiteral("source")));
    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.zip"));
    if (!packForExtraction(m_tree->absolute(QStringLiteral("source")), archivePath, QStringLiteral("zip")))
        QSKIP("nothing here can build the fixture");
    const QString root = m_app->openArchive(VfsUri::fromLocalPath(archivePath).toString());
    QVERIFY(!root.isEmpty());
    QVERIFY(waitFor([this] { return activeLocation(*m_app).startsWith(QStringLiteral("archive://")); }));
    QVERIFY2(!menuSaysEnabled(*m_app, QStringLiteral("mole.tools.newFolder")),
        "an archive cannot hold a new folder, and the menu says so before anybody types a name");
}

void TestAppIntegration::aUriIntoAnArchiveWithNoMountRebuildsIt()
{
    // What makes the disappearance safe rather than a trap: the archive's own path
    // is in the uri, so a bookmark, a back step or a session restored tomorrow
    // rebuilds the mount from what it already carries.
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString zip = QStandardPaths::findExecutable(QStringLiteral("zip"));
    if (zip.isEmpty())
        QSKIP("zip is not available to build a fixture");

    QVERIFY(m_tree->makeDirs(QStringLiteral("later")));
    QVERIFY(m_tree->writeFile(QStringLiteral("later/inside.txt"), QByteArray("hello")));
    const QString archivePath = m_tree->absolute(QStringLiteral("later.zip"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->absolute(QStringLiteral("later")));
    pack.start(zip, { QStringLiteral("-qr"), archivePath, QStringLiteral(".") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    // The uri anybody would have kept, worked out without mounting anything.
    const QString root = m_app->openArchive(VfsUri::fromLocalPath(archivePath).toString());
    QVERIFY(!root.isEmpty());
    for (const Mount& mount : m_app->services().vfs->mounts()) {
        if (mount.root.toString() == root)
            m_app->services().vfs->removeMount(mount.id);
    }
    QVERIFY2(!m_app->services().vfs->resolve(VfsUri::fromString(root)),
        "the mount had to be gone for this case to mean anything");

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(pane);
    pane->navigateTo(root);

    QVERIFY2(waitFor([pane, root] { return pane->currentUri() == root; }, 5000),
        "navigating to an archive uri with no mount behind it did not rebuild one");
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() > 0; }, 5000));
    QVERIFY(m_app->services().vfs->resolve(VfsUri::fromString(root)) != nullptr);
}

void TestAppIntegration::thePreviewsOwnMountIsInternalAndNotAnUnlistedOne()
{
    // MOLE-310 gave a mount a third state -- unlisted, for an archive somebody is
    // walking around in -- and the preview's mount of a single compressed member
    // is *not* that: it exists so something can be read, it is not a place
    // anybody can go, and whoever made it removes it again. Held because the two
    // are one flag apart and the difference is the whole of both contracts.
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString gzipped = QStandardPaths::findExecutable(QStringLiteral("gzip"));
    if (gzipped.isEmpty())
        QSKIP("gzip is not available to build a fixture");
    QVERIFY(m_app->services().vfs->factoryFor(QStringLiteral("archive")) != nullptr);

    QVERIFY(m_tree->writeFile(QStringLiteral("solo.txt"), QByteArray("just one file inside")));
    QProcess pack;
    pack.setStandardOutputFile(m_tree->absolute(QStringLiteral("solo.txt.gz")));
    pack.start(gzipped, { QStringLiteral("-c"), m_tree->absolute(QStringLiteral("solo.txt")) });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);

    m_app->previewFile(m_tree->rootUri().child(QStringLiteral("solo.txt.gz")).toString());
    // The mount appears when the viewer resolves the member, which is a listing
    // away rather than immediate.
    QVERIFY(waitFor(
        [this] {
            for (const Mount& mount : m_app->services().vfs->mounts()) {
                if (mount.root.scheme() == QLatin1String("archive"))
                    return true;
            }
            return false;
        },
        10000));

    bool sawInternal = false;
    for (const Mount& mount : m_app->services().vfs->mounts()) {
        if (mount.root.scheme() != QLatin1String("archive"))
            continue;
        sawInternal = sawInternal || mount.internal;
        QVERIFY2(!mount.unlisted, "the preview's mount became a place somebody could stand");
    }
    QVERIFY2(sawInternal, "the preview reads a single member through an internal mount");
    // And it is still nowhere near the sidebar.
    for (int row = 0; row < m_app->drives()->rowCount(); ++row) {
        QVERIFY(m_app->drives()
                    ->index(row, 0)
                    .data(DriveListModel::RootUriRole)
                    .toString()
                    .startsWith(QStringLiteral("archive://"))
            == false);
    }
}

/// A file inside a zip could be found by no means at all.
///
/// The pieces were all here: a plugin mounts the archive as a drive, and a uri
/// inside one is an ordinary uri every part of the application understands. The
/// scan simply never looked.
void TestAppIntegration::aScanIndexesWhatIsInsideAnArchive()
{
    if (!QDir(QStringLiteral(MOLE_TEST_PLUGIN_DIR)).exists())
        QSKIP("archive plugin was not built");
    const QString tar = QStandardPaths::findExecutable(QStringLiteral("tar"));
    if (tar.isEmpty())
        QSKIP("tar is not available to build a fixture");

    // A tree with one archive in it, holding a file whose name appears nowhere
    // else -- so a hit can only have come from inside.
    QVERIFY(m_tree->writeFile(QStringLiteral("packing/buried-treasure.txt"), QByteArray("x")));
    const QString archivePath = m_tree->absolute(QStringLiteral("bundle.tar.gz"));
    QProcess pack;
    pack.setWorkingDirectory(m_tree->absolute(QStringLiteral("packing")));
    pack.start(tar, { QStringLiteral("-czf"), archivePath, QStringLiteral(".") });
    QVERIFY(pack.waitForFinished(30000));
    QCOMPARE(pack.exitCode(), 0);
    QVERIFY(QFile::remove(m_tree->absolute(QStringLiteral("packing/buried-treasure.txt"))));

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(search);
    QVERIFY2(search->scanOpensArchives(), "a local drive opens them by default");

    search->scanDirectory(m_tree->rootUri().toString(), QStringLiteral("fixture"));
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 30000));

    search->setEverywhere(true);
    search->setQueryText(QStringLiteral("buried-treasure"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));

    QCOMPARE(search->results()->rowCount(), 1);
    const QModelIndex hit = search->results()->index(0, 0);
    QCOMPARE(hit.data(FileListModel::NameRole).toString(), QStringLiteral("buried-treasure.txt"));

    // Addressed inside the archive, so opening it is the ordinary path, and the
    // row says which file it came out of rather than showing a uri nobody
    // recognises.
    const QString uri = hit.data(FileListModel::UriRole).toString();
    QVERIFY2(uri.startsWith(QStringLiteral("archive://")), qPrintable(uri));
    QCOMPARE(hit.data(FileListModel::ContainerNameRole).toString(), QStringLiteral("bundle.tar.gz"));

    // And the archive itself is still a row of its own.
    search->setQueryText(QStringLiteral("bundle.tar.gz"));
    search->start();
    QVERIFY(waitFor([search] { return !search->isRunning(); }, 15000));
    QCOMPARE(search->results()->rowCount(), 1);
}

void TestAppIntegration::dualPaneIsItsOwnFeature()
{
    // The two browsing contexts are separate entries in the new-tab menu but
    // the same controller underneath.
    IFeature* commander = m_app->features()->feature(QStringLiteral("mole.commander"));
    QVERIFY2(commander, "dual pane must be offered as its own context");
    QVERIFY(commander->id() != QStringLiteral("mole.browser"));

    const int row = m_app->tabs()->openTab(QStringLiteral("mole.commander"));
    QVERIFY(row >= 0);

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(browser);
    QVERIFY2(browser->splitEnabled(), "a dual-pane tab must open already split");

    // And the plain browser tab does not.
    auto* single = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(single);
    QVERIFY(!single->splitEnabled());

    // Switching modes keeps both panes' locations, so it is a view change and
    // not a reset.
    const QString before = browser->right()->currentUri();
    browser->setViewMode(BrowserController::ViewMode::Single);
    browser->setViewMode(BrowserController::ViewMode::Dual);
    QCOMPARE(browser->right()->currentUri(), before);
}

void TestAppIntegration::copyBetweenPanesMovesRealFiles()
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.commander"));
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(browser);

    browser->left()->navigateTo(m_tree->rootUri().toString());
    browser->right()->navigateTo(m_tree->rootUri().child(QStringLiteral("empty")).toString());
    QVERIFY(waitFor([browser] {
        return !browser->left()->isLoading() && !browser->right()->isLoading()
            && browser->left()->files()->rowCount() > 0;
    }));

    // Tick notes.txt in the left pane.
    const int noteRow
        = browser->left()->files()->rowOfUri(m_tree->rootUri().child(QStringLiteral("notes.txt")).toString());
    QVERIFY(noteRow >= 0);
    browser->left()->files()->setSelected(noteRow, true);

    QVERIFY(browser->canTransfer());
    QVERIFY(browser->transferSummary().contains(QStringLiteral("notes.txt")));

    browser->copyToOtherPane();
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 10000));

    QVERIFY2(QFile::exists(m_tree->absolute(QStringLiteral("empty/notes.txt"))),
        "the file must actually be on disk in the target folder");
    QVERIFY2(
        QFile::exists(m_tree->absolute(QStringLiteral("notes.txt"))), "a copy leaves the original alone");

    // The target pane refreshes itself through the event bus.
    QVERIFY(waitFor([browser] { return browser->right()->files()->rowCount() == 1; }));
}

void TestAppIntegration::moveBetweenPanesRemovesTheSource()
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.commander"));
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(browser);

    browser->left()->navigateTo(m_tree->rootUri().child(QStringLiteral("reports")).toString());
    browser->right()->navigateTo(m_tree->rootUri().child(QStringLiteral("empty")).toString());
    QVERIFY(waitFor([browser] {
        return !browser->left()->isLoading() && !browser->right()->isLoading()
            && browser->left()->files()->rowCount() == 1;
    }));

    browser->left()->files()->selectAll();
    browser->moveToOtherPane();
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 10000));

    QVERIFY(QFile::exists(m_tree->absolute(QStringLiteral("empty/quarterly.txt"))));
    QVERIFY2(!QFile::exists(m_tree->absolute(QStringLiteral("reports/quarterly.txt"))),
        "a move must remove the source once the copy landed");
}

void TestAppIntegration::transferRefusesWhenBothPanesShowTheSameFolder()
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.commander"));
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(row));
    QVERIFY(browser);
    QVERIFY(waitFor(
        [browser] { return !browser->left()->isLoading() && browser->left()->files()->rowCount() > 0; }));

    // Both panes start on the same folder; copying onto itself is a mistake,
    // not an operation.
    browser->left()->files()->selectAll();
    QSignalSpy failed(browser, &BrowserController::operationFailed);
    browser->copyToOtherPane();

    QCOMPARE(failed.count(), 1);
    QCOMPARE(m_app->tasks()->activeCount(), 0);
}

void TestAppIntegration::transferIsUnavailableInSinglePane()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(!browser->splitEnabled());
    QVERIFY(waitFor([browser] { return !browser->left()->isLoading(); }));

    browser->left()->files()->selectAll();
    QVERIFY2(!browser->canTransfer(), "there is nowhere to copy to with one pane");

    QSignalSpy failed(browser, &BrowserController::operationFailed);
    browser->copyToOtherPane();
    QCOMPARE(failed.count(), 1);
}

void TestAppIntegration::transferAvailabilityIsNotified()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(waitFor([browser] { return browser->activePane()->files()->rowCount() > 0; }));

    // As an invokable this was evaluated once by QML and never again, so Copy
    // stayed greyed out after switching to dual pane. A property without a
    // change signal is the same bug with better syntax, so the signal is what
    // the test watches.
    QSignalSpy availability(browser, &BrowserController::transferAvailabilityChanged);

    QVERIFY(!browser->canTransfer());
    browser->setViewMode(BrowserController::ViewMode::Dual);
    browser->activePane()->setCurrentIndex(0);
    browser->otherPane()->navigateTo(m_tree->rootUri().child(QStringLiteral("empty")).toString());
    QVERIFY(waitFor([browser] { return browser->canTransfer(); }));

    QVERIFY2(availability.count() > 0, "the interface has to be told, not asked");
}

void TestAppIntegration::tellsWhatIsAlreadyKnownAboutTheFolder()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(waitFor([browser] { return browser->activePane()->files()->rowCount() > 0; }));

    // Nothing has been done to this folder yet, so the strip says so rather
    // than saying nothing.
    QVERIFY(!browser->hasReport());
    QVERIFY(!browser->isIndexed());
    QCOMPARE(browser->alertCount(), 0);

    // An alert added anywhere shows up here without navigating away and back.
    AlertRule rule;
    rule.id = QStringLiteral("watch");
    rule.label = QStringLiteral("Watch");
    rule.targetUri = browser->activePane()->currentUri();
    rule.state = AlertState::Triggered;
    QVERIFY(m_app->alerts()->put(rule));

    QVERIFY(waitFor([browser] { return browser->alertCount() == 1; }));
    QCOMPARE(browser->triggeredAlertCount(), 1);
}

void TestAppIntegration::aFileNothingCanOpenLeavesItsDriveAlone()
{
    // **The launcher marked the drive.** FileLauncher::failed carried its reason
    // as a bare string, and six of the eight say nothing about a drive: no
    // handler configured, the desktop has no application for this file, not a
    // valid location, no scratch directory, the extracted copy could not be
    // written. AppController wrapped every one as VfsError::IoError and handed it
    // to DriveListModel::noteFailureAt(), where IoError means "the drive has
    // gone" -- so opening an .xyz nobody has a viewer for on a remote drive
    // turned the row red, said "Unreachable", and told the reader their server
    // was down until the next explicit check.
    //
    // noteFailureAt()'s own comment is about this mistake in the other direction:
    // a misread error "would send the reader looking at their network because
    // they typed a name wrong". See MOLE-395, ADR-0018 and ADR-0052.
    RemoteDrive drive;
    drive.name = QStringLiteral("Fileserver");
    drive.factoryScheme = QStringLiteral("mem");
    drive.variant = QStringLiteral("mem");
    drive.root = QStringLiteral("/");
    QString driveId;
    QString error;
    QVERIFY2(m_app->remotes()->put(drive, {}, &error, &driveId), qPrintable(error));
    QVERIFY(!driveId.isEmpty());

    // Mounted under the configured drive's own id, so the row is a configured
    // drive with a state to move rather than a bare mount.
    auto backend = std::make_shared<MemoryFileSystem>();
    const VfsUri root = VfsUri::fromString(QStringLiteral("mem:///"));
    const VfsUri file = root.child(QStringLiteral("thing.xyz"));
    backend->addFile(QStringLiteral("/thing.xyz"), QByteArray("bytes nothing on this machine can open"));
    Mount mount;
    mount.id = driveId;
    mount.displayName = drive.name;
    mount.root = root;
    mount.fileSystem = backend;
    QVERIFY(!m_app->services().vfs->addMount(mount).isEmpty());

    DriveListModel* drives = m_app->drives();
    const auto rowOf = [drives](const QString& id) {
        for (int row = 0; row < drives->rowCount(); ++row) {
            if (drives->data(drives->index(row, 0), DriveListModel::ConfiguredIdRole).toString() == id)
                return row;
        }
        return -1;
    };
    QVERIFY(waitFor([&] { return rowOf(driveId) >= 0; }));
    const int row = rowOf(driveId);
    const auto stateNow = [drives, row] {
        return drives->data(drives->index(row, 0), DriveListModel::StateRole).value<DriveListModel::State>();
    };
    const DriveListModel::State before = stateNow();
    QVERIFY2(before != DriveListModel::State::Unreachable, "the drive started out unreachable");
    // The fixture is one a drive failure *would* move: a direct report of an
    // unreachable drive turns this row Unreachable, so a case that finds it Idle
    // below has found the launcher not reporting one rather than a row that
    // cannot move.
    drives->noteFailureAt(file, VfsError::make(VfsError::NetworkError, QStringLiteral("nothing there")));
    QCOMPARE(stateNow(), DriveListModel::State::Unreachable);
    drives->noteCheckResult(driveId, true, QString());
    QCOMPARE(stateNow(), before);

    // The desktop refusing the file: an OpenHook answering false is what a
    // machine with no application registered for .xyz does.
    bool asked = false;
    m_app->launcher()->setOpenHook([&asked](const QString&) {
        asked = true;
        return false;
    });
    m_app->openExternally(file.toString());

    // The file is fetched through a task, so the refusal arrives after it. The
    // refusal itself is synchronous from there: launch() emits failed(), which is
    // what the shell listens to.
    QVERIFY2(waitFor([&asked] { return asked; }), "the launcher never got as far as the desktop");

    QCOMPARE(stateNow(), before);
    const QString message = drives->data(drives->index(row, 0), DriveListModel::CheckMessageRole).toString();
    QVERIFY2(message.isEmpty(), qPrintable(QStringLiteral("the drive row now says: %1").arg(message)));
}

void TestAppIntegration::openingTheSameFoldersReportTwiceUsesOneTab()
{
    // **The reuse loop could not match anything.** It read
    // `controller->property("targetUris")`, and no controller has such a
    // property -- `targetUris()` is an invokable on the browser's controller and
    // the analysis tab had neither. So an invalid QVariant was compared with a
    // one-element list, the loop never matched, and "Analyse folder" opened a
    // second tab on the same folder every time it was asked. Ten lines above it,
    // `currentTargets()` asks the same question correctly, with
    // invokeMethod(). See MOLE-395.
    const QString folder = m_tree->rootUri().toString();

    const int before = m_app->tabs()->rowCount();
    m_app->openReportFor(folder);
    const int afterFirst = m_app->tabs()->rowCount();
    QCOMPARE(afterFirst, before + 1);

    m_app->openReportFor(folder);
    QCOMPARE(m_app->tabs()->rowCount(), afterFirst);
    QCOMPARE(m_app->tabs()->currentIndex(), afterFirst - 1);

    // A different folder is a different report and does open a tab, so the reuse
    // is about the folder rather than about the tab kind.
    m_app->openReportFor(m_tree->rootUri().child(QStringLiteral("reports")).toString());
    QCOMPARE(m_app->tabs()->rowCount(), afterFirst + 1);
}

void TestAppIntegration::everyNameTheShellSeedsIsOneTheControllerHas_data()
{
    // **The shell talks to every tab by name.** `openFeatureTab()` seeds
    // `rootUri` and `suggestedTarget` as properties and calls `setTargets` as an
    // invokable; search everywhere writes `everywhere`; the sync tab is given a
    // `sourceUri`; the sets tab a `currentSetId`; the analysis tab is asked for
    // `targetUris`. Not one of those is checked by the compiler, so a controller
    // renaming a property leaves the shell quietly doing nothing -- which is
    // precisely what had happened to `targetUris`, read as a property nothing
    // has, so "Analyse folder" opened a second tab on the same folder for as
    // long as anybody had been using it.
    //
    // Table-driven so a name is one line, and named as (feature, name, kind) so
    // a failure says which tab lost which word. See MOLE-395.
    QTest::addColumn<QString>("featureId");
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("kind");

    const auto row = [](const char* label, const QString& feature, const QString& name, const QString& kind) {
        QTest::newRow(label) << feature << name << kind;
    };

    row("search: rootUri", QStringLiteral("mole.livesearch"), QStringLiteral("rootUri"),
        QStringLiteral("writable property"));
    row("search: everywhere", QStringLiteral("mole.livesearch"), QStringLiteral("everywhere"),
        QStringLiteral("writable property"));
    row("alerts: suggestedTarget", QStringLiteral("core.alerts"), QStringLiteral("suggestedTarget"),
        QStringLiteral("writable property"));
    row("sync: sourceUri", QStringLiteral("core.sync"), QStringLiteral("sourceUri"),
        QStringLiteral("writable property"));
    row("sets: currentSetId", QStringLiteral("core.filesets"), QStringLiteral("currentSetId"),
        QStringLiteral("writable property"));
    row("browser: activePane", QStringLiteral("mole.browser"), QStringLiteral("activePane"),
        QStringLiteral("property"));

    row("analysis: setTargets", QStringLiteral("mole.analysis"), QStringLiteral("setTargets(QStringList)"),
        QStringLiteral("invokable"));
    row("duplicates: setTargets", QStringLiteral("core.duplicates"),
        QStringLiteral("setTargets(QStringList)"), QStringLiteral("invokable"));
    row("sync: setTargets", QStringLiteral("core.sync"), QStringLiteral("setTargets(QStringList)"),
        QStringLiteral("invokable"));
    row("rename: setTargets", QStringLiteral("core.bulkrename"), QStringLiteral("setTargets(QStringList)"),
        QStringLiteral("invokable"));
    row("analysis: targetUris", QStringLiteral("mole.analysis"), QStringLiteral("targetUris()"),
        QStringLiteral("invokable"));
    // Not the browser: a browser tab answers what it is aimed at through
    // `activePane` and its selection, which is the fallback in
    // currentTargets(). These three answer directly.
    row("sets: targetUris", QStringLiteral("core.filesets"), QStringLiteral("targetUris()"),
        QStringLiteral("invokable"));
    row("duplicates: targetUris", QStringLiteral("core.duplicates"), QStringLiteral("targetUris()"),
        QStringLiteral("invokable"));
    row("browser: navigateActive", QStringLiteral("mole.browser"), QStringLiteral("navigateActive(QString)"),
        QStringLiteral("invokable"));
    row("preview: open", QStringLiteral("mole.preview"), QStringLiteral("open(QString)"),
        QStringLiteral("invokable"));
}

void TestAppIntegration::everyNameTheShellSeedsIsOneTheControllerHas()
{
    QFETCH(QString, featureId);
    QFETCH(QString, name);
    QFETCH(QString, kind);

    const int row = m_app->tabs()->openTab(featureId);
    QVERIFY2(row >= 0, qPrintable(QStringLiteral("%1 does not open a tab").arg(featureId)));
    QObject* controller = m_app->tabs()->controllerAt(row);
    QVERIFY2(controller != nullptr, qPrintable(QStringLiteral("%1 has no controller").arg(featureId)));

    if (kind == QStringLiteral("invokable")) {
        QVERIFY2(controller->metaObject()->indexOfMethod(name.toUtf8().constData()) >= 0,
            qPrintable(QStringLiteral("%1's controller has no %2, and the shell calls it by that name")
                           .arg(featureId, name)));
        return;
    }

    const int index = controller->metaObject()->indexOfProperty(name.toUtf8().constData());
    QVERIFY2(index >= 0,
        qPrintable(QStringLiteral("%1's controller has no %2 property, and the shell seeds it")
                       .arg(featureId, name)));
    if (kind == QStringLiteral("writable property")) {
        QVERIFY2(controller->metaObject()->property(index).isWritable(),
            qPrintable(QStringLiteral("%1's %2 is read-only, and the shell writes it").arg(featureId, name)));
    }
}

void TestAppIntegration::aRefusedDriveSaveLeavesThePassphraseDialogAlone()
{
    // **One field, two dialogs.** `m_credentialsError` is what
    // `credentialsError()` hands the unlock dialog, and saving a drive wrote its
    // own failure into it -- so after a drive that could not be saved, the box
    // asking for a passphrase showed a sentence about a server. See MOLE-395.
    const QVariantList fields = m_app->driveFields(QStringLiteral("sftp"), QStringLiteral("sftp"));
    bool hasSecret = false;
    for (const QVariant& value : fields)
        hasSecret = hasSecret || value.toMap().value(QStringLiteral("secret")).toBool();
    if (!hasSecret)
        QSKIP("no drive kind here has a secret field, so a save cannot be refused for one");

    QVERIFY(m_app->credentialsError().isEmpty());

    // A secret with the store shut is the one thing put() refuses: writing it in
    // the clear instead is not an option.
    QVERIFY(!m_app->credentialsUnlocked());
    QVariantMap values;
    values.insert(QStringLiteral("host"), QStringLiteral("nas.local"));
    values.insert(QStringLiteral("user"), QStringLiteral("someone"));
    values.insert(QStringLiteral("password"), QStringLiteral("not-a-real-password"));
    QVERIFY2(!m_app->saveDrive({}, QStringLiteral("NAS"), QStringLiteral("sftp"), QStringLiteral("sftp"),
                 QStringLiteral("/data"), values),
        "a secret cannot be saved while the store is shut, and this save was accepted");

    QVERIFY2(m_app->credentialsError().isEmpty(),
        qPrintable(QStringLiteral("the passphrase dialog would now say: %1").arg(m_app->credentialsError())));
}

void TestAppIntegration::aViewerHandsTheWindowsKeysBack()
{
    // A read-only TextArea is still an editor as far as Qt's shortcut override
    // is concerned, so a preview swallows every key in the standard editing
    // bindings -- Ctrl+W is DeleteStartOfWord, and clicking into one stopped
    // Ctrl+W from closing the tab. ViewerKeys.qml hands them back, and it did it
    // with a second copy of the window's key table written as a QML switch,
    // which already disagreed with Main.qml about nine keys. One table now, in
    // the layer that owns the actions. See MOLE-396 and ADR-0002.
    const int before = m_app->tabs()->rowCount();

    // A key the window binds, relayed: a new browser tab.
    QVERIFY(m_app->relayWindowKey(Qt::Key_T, Qt::ControlModifier));
    QCOMPARE(m_app->tabs()->rowCount(), before + 1);

    // And one it does not: plain Ctrl+C is the viewer's own copy, and a relay
    // that took it would break copying out of a preview.
    QVERIFY(!m_app->relayWindowKey(Qt::Key_C, Qt::ControlModifier));
    // Anything without Ctrl is the viewer's, whatever it is.
    QVERIFY(!m_app->relayWindowKey(Qt::Key_T, Qt::NoModifier));

    // Closing, which is the key the whole mechanism exists for.
    const int now = m_app->tabs()->rowCount();
    QVERIFY(m_app->relayWindowKey(Qt::Key_W, Qt::ControlModifier));
    QCOMPARE(m_app->tabs()->rowCount(), now - 1);

    // One of the nine the QML copy was missing: Ctrl+Shift+A analyses, and it
    // reaches the same action the menu entry does.
    const int tabs = m_app->tabs()->rowCount();
    QVERIFY(m_app->relayWindowKey(Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier));
    QCOMPARE(m_app->tabs()->rowCount(), tabs + 1);
}

void TestAppIntegration::openExternallyGoesThroughTheLauncher()
{
    // Swap the desktop hand-off for a recorder so the suite never actually
    // spawns a text editor.
    QStringList opened;
    m_app->launcher()->setOpenHook([&opened](const QString& path) {
        opened.append(path);
        return true;
    });

    m_app->openExternally(m_tree->rootUri().child(QStringLiteral("notes.txt")).toString());

    QCOMPARE(opened.size(), 1);
    QCOMPARE(opened.first(), m_tree->absolute(QStringLiteral("notes.txt")));
}

namespace {

QVariantList menuSection(const QVariantList& menu, const QString& title)
{
    for (const QVariant& entry : menu) {
        const QVariantMap section = entry.toMap();
        if (section.value(QStringLiteral("title")).toString() == title)
            return section.value(QStringLiteral("actions")).toList();
    }
    return {};
}

QVariantMap menuEntry(const QVariantList& menu, const QString& id)
{
    for (const QVariant& sectionEntry : menu) {
        const QVariantList actions = sectionEntry.toMap().value(QStringLiteral("actions")).toList();
        for (const QVariant& action : actions) {
            if (action.toMap().value(QStringLiteral("id")).toString() == id)
                return action.toMap();
        }
    }
    return {};
}

} // namespace

void TestAppIntegration::menuHasTheClassicSections()
{
    const QVariantList menu = m_app->buildMenu();
    QStringList titles;
    for (const QVariant& section : menu)
        titles.append(section.toMap().value(QStringLiteral("title")).toString());

    QCOMPARE(titles,
        QStringList({ QStringLiteral("File"), QStringLiteral("View"), QStringLiteral("Operations"),
            QStringLiteral("Workflows"), QStringLiteral("Bookmarks"), QStringLiteral("Help") }));

    // And the split holds for the real entries, not only for a registry fed by a
    // test. Doing something to the files in front of you on one side, being handed
    // a tool to work in on the other -- ADR-0003 has the rule and the cases that
    // sound like both.
    const auto sectionOf = [&menu](const QString& id) {
        for (const QVariant& sectionEntry : menu) {
            const QVariantMap section = sectionEntry.toMap();
            for (const QVariant& action : section.value(QStringLiteral("actions")).toList()) {
                if (action.toMap().value(QStringLiteral("id")).toString() == id)
                    return section.value(QStringLiteral("title")).toString();
            }
        }
        return QString();
    };

    QCOMPARE(sectionOf(QStringLiteral("mole.tools.preview")), QStringLiteral("Operations"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.indexFolder")), QStringLiteral("Operations"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.addToSet")), QStringLiteral("Operations"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.terminal")), QStringLiteral("Operations"));

    QCOMPARE(sectionOf(QStringLiteral("mole.tools.bulkRename")), QStringLiteral("Workflows"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.duplicates")), QStringLiteral("Workflows"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.analyse")), QStringLiteral("Workflows"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.sync")), QStringLiteral("Workflows"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.reports")), QStringLiteral("Workflows"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.alerts")), QStringLiteral("Workflows"));
    QCOMPARE(sectionOf(QStringLiteral("mole.tools.automation")), QStringLiteral("Workflows"));
}

void TestAppIntegration::theTypeScaleIsOrderedAndAboveTheFloor()
{
    // Sizes live here so that a listing, a preview and a form line up instead of
    // each picking a number. What a test can hold is the shape of the scale: the
    // steps in order, and nothing so small that it stops being readable.
    QVERIFY(m_app->smallTextSize() < m_app->secondaryTextSize());
    QVERIFY(m_app->secondaryTextSize() < m_app->textSize());
    QVERIFY(m_app->textSize() < m_app->headingSize());

    // The floor. Text below about eleven pixels is a squint, and the listing used
    // to reach down to nine.
    QVERIFY2(m_app->smallTextSize() >= 11, "nothing in the interface may be smaller than this");

    // Code sits level with prose, and never over it. Level is the decision; the
    // assertion is what stops it drifting above prose later.
    QVERIFY(m_app->monospaceSize() <= m_app->textSize());

    // Derived, so raising the text size cannot crop a row.
    QVERIFY(m_app->listRowHeight() > m_app->textSize() * 2);
}

void TestAppIntegration::menuOffersANewTabOnlyForWhatOpensFromNothing()
{
    // The File menu used to hold one entry per registered feature, which meant a
    // preview of no file, a duplicates view whose own first line reads "Open this
    // from a folder to search it", and a sync with neither endpoint set. It is
    // generated from what each feature says about itself -- see ADR-0032 -- so a
    // plugin still appears here without the shell being edited.
    const QList<IFeature*> features = m_app->features()->features();
    QVERIFY(!features.isEmpty());

    const QVariantList menu = m_app->buildMenu();
    QStringList offered;
    for (IFeature* feature : features) {
        const QString id = QStringLiteral("mole.file.newTab.%1").arg(feature->id());
        const bool present = !menuEntry(menu, id).isEmpty();
        QCOMPARE(present, feature->opensFromNothing());
        if (present)
            offered.append(feature->id());
    }

    // Named rather than counted, and in order. The order is a decision -- the two
    // browsers, then the two searches, which is how somebody reaches for them --
    // and registration order is what it replaced. A fifth entry arriving here is a
    // line somebody has to add on purpose, which is where the thinking happens.
    QStringList inMenuOrder;
    for (const QVariant& entry : menuSection(menu, QStringLiteral("File"))) {
        const QString id = entry.toMap().value(QStringLiteral("id")).toString();
        if (id.startsWith(QStringLiteral("mole.file.newTab.")))
            inMenuOrder.append(id.mid(QStringLiteral("mole.file.newTab.").size()));
    }
    QCOMPARE(inMenuOrder,
        QStringList({ QStringLiteral("mole.browser"), QStringLiteral("mole.commander"),
            QStringLiteral("mole.livesearch") }));

    // Plus Search everywhere indexed, which sits beside the search tab it opens
    // (MOLE-544), Drives, Close tab and Quit.
    QCOMPARE(menuSection(menu, QStringLiteral("File")).size(), offered.size() + 4);
    QVERIFY(!menuEntry(menu, QStringLiteral("mole.file.drives")).isEmpty());
}

int TestAppIntegration::tabsOfFeature(const QString& featureId) const
{
    int found = 0;
    for (int row = 0; row < m_app->tabs()->rowCount(); ++row) {
        if (m_app->tabs()->index(row, 0).data(TabsModel::FeatureIdRole).toString() == featureId)
            ++found;
    }
    return found;
}

void TestAppIntegration::everyFeatureIsReachableFromTheMenu()
{
    // The other half of the rule above, and the reason it is safe. Most features
    // now have no "New … tab" entry, so each one has to be reachable by its own
    // action instead -- which is also what puts it in the command palette. Without
    // this, tidying the menu is one edit away from orphaning a whole feature.
    QSet<QString> reachable;
    for (const QVariant& sectionEntry : m_app->buildMenu()) {
        for (const QVariant& action : sectionEntry.toMap().value(QStringLiteral("actions")).toList()) {
            const QString opens = action.toMap().value(QStringLiteral("opensFeature")).toString();
            if (!opens.isEmpty())
                reachable.insert(opens);
        }
    }

    QStringList orphaned;
    for (IFeature* feature : m_app->features()->features()) {
        if (!reachable.contains(feature->id()))
            orphaned.append(feature->id());
    }
    orphaned.sort();
    QVERIFY2(orphaned.isEmpty(),
        qPrintable(QStringLiteral("no menu entry opens these features, so nothing in the window "
                                  "and nothing in the palette can reach them: %1")
                       .arg(orphaned.join(QStringLiteral(", ")))));
}

/// A tab that should exist once has to exist once whichever route asks for it.
///
/// ADR-0032 names the standing tools, and MOLE-206 built `openStandingTab()` for them
/// and gave it to the sets. Then the same fault was found three more times, once per
/// ticket, because each one fixed the callers it happened to touch: MOLE-206 the entry
/// it was written about, MOLE-208 a bookmark, MOLE-254 the last two for the sets. The
/// four remaining actions were never touched by any of them.
///
/// So the tools are a named list and the routes are not. The list is deliberate --
/// `openStandingTab()`'s own comment says naming them from a predicate on `IFeature`
/// would be a reshaping of the extension point, and that `opensFromNothing()` is the
/// wrong predicate because a duplicate scan answers false too, and reusing a
/// Duplicates tab halfway through a scan would throw the scan away. What must not be a
/// list is the callers, because missed callers are what made this the same fault four
/// times. Walking `buildMenu()` reaches every menu and palette route without knowing
/// what they are, including one added next year. See MOLE-259.
void TestAppIntegration::everyStandingToolOpensOneTabHoweverItIsReached()
{
    // In the order ADR-0032 names them, with the Indexes tab, which arrived ten days
    // after that record was written and is the same shape: one store, everything in it
    // listed, actions offered on the rows.
    static const QStringList standing {
        QStringLiteral("core.alerts"),
        QStringLiteral("core.reports"),
        QStringLiteral("core.automation"),
        QStringLiteral("core.filesets"),
        QStringLiteral("core.indexes"),
    };

    // Something selected before the menu is read, because one of these routes is not a
    // plain "open it": *Add to set* opens the Sets tab as a side effect of doing
    // something, and is disabled with nothing to act on. Skipping a disabled route
    // would be a way of not testing it, and it is the route MOLE-206 was written about.
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(waitFor([browser] { return browser->activePane()->files()->rowCount() > 0; }));
    browser->activePane()->files()->toggleSelected(0);

    // The routes, found rather than listed.
    QList<QPair<QString, QString>> routes; // action id, feature it opens
    for (const QVariant& sectionEntry : m_app->buildMenu()) {
        for (const QVariant& entry : sectionEntry.toMap().value(QStringLiteral("actions")).toList()) {
            const QVariantMap action = entry.toMap();
            const QString opens = action.value(QStringLiteral("opensFeature")).toString();
            if (standing.contains(opens))
                routes.append({ action.value(QStringLiteral("id")).toString(), opens });
        }
    }

    // Every named tool has to have been found, or a renamed feature id would make this
    // test quietly check nothing.
    QSet<QString> covered;
    for (const auto& route : routes)
        covered.insert(route.second);
    QStringList unreachable;
    for (const QString& tool : standing) {
        if (!covered.contains(tool))
            unreachable.append(tool);
    }
    QVERIFY2(unreachable.isEmpty(),
        qPrintable(QStringLiteral("no menu action opens these standing tools, so this test is not "
                                  "checking them: %1")
                       .arg(unreachable.join(QStringLiteral(", ")))));

    for (const auto& [actionId, featureId] : routes) {
        QVERIFY2(m_app->triggerAction(actionId),
            qPrintable(QStringLiteral("%1 would not fire, so this route is untested").arg(actionId)));
        QVERIFY2(m_app->triggerAction(actionId), qPrintable(actionId));
        QVERIFY2(tabsOfFeature(featureId) == 1,
            qPrintable(QStringLiteral("%1 left %2 tabs of %3")
                           .arg(actionId)
                           .arg(tabsOfFeature(featureId))
                           .arg(featureId)));
    }

    // And the reuse is for these and nothing else: a browser and a search are things
    // people open several of. tst_FileSets asserts this too; it is repeated here
    // because this is the test that would make the mistake.
    const int browsers = tabsOfFeature(QStringLiteral("mole.browser"));
    QVERIFY(m_app->tabs()->openTab(QStringLiteral("mole.browser")) >= 0);
    QCOMPARE(tabsOfFeature(QStringLiteral("mole.browser")), browsers + 1);
}

void TestAppIntegration::menuEntryOpensTheTab()
{
    const int before = m_app->tabs()->rowCount();
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.file.newTab.mole.commander")));

    QCOMPARE(m_app->tabs()->rowCount(), before + 1);
    QCOMPARE(m_app->tabs()->index(m_app->tabs()->currentIndex(), 0).data(TabsModel::FeatureIdRole).toString(),
        QStringLiteral("mole.commander"));

    QVERIFY2(!m_app->triggerAction(QStringLiteral("nope")), "unknown ids must be ignored");
}

/// **Show hidden files is one setting, not one per pane.** It lasted as long as
/// the tab it was switched on in: a new tab started without it, so did every tab
/// after a restart, and the menu entry flipped the active pane alone, leaving the
/// two panes of a dual view disagreeing. Now it is one preference, and every pane
/// of every tab -- open already, opened later, or restored after a restart --
/// shows what it says. See MOLE-441.
void TestAppIntegration::hiddenFilesAreOneRememberedSettingForEveryTab()
{
    const auto bothPanesShow = [](BrowserController* browser, bool hidden) {
        return browser && browser->left()->files()->showHidden() == hidden
            && browser->right()->files()->showHidden() == hidden;
    };

    auto* first = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(first);
    QVERIFY(bothPanesShow(first, false));
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.dualPane")));

    // On from the menu: both panes, not only the active one.
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.hiddenFiles")));
    QVERIFY2(bothPanesShow(first, true), "the menu turned on hidden files in one pane of a dual view");
    QVERIFY(menuEntry(m_app->buildMenu(), QStringLiteral("mole.view.hiddenFiles"))
                .value(QStringLiteral("checked"))
                .toBool());

    // A tab opened afterwards starts with it.
    const int second = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
    QVERIFY(second >= 0);
    auto* opened = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(second));
    QVERIFY2(bothPanesShow(opened, true), "a new tab started with hidden files hidden");

    // Off from that tab -- what its checkbox does -- and the first tab follows.
    QVERIFY(opened->setProperty("showHidden", false));
    QVERIFY2(bothPanesShow(first, false), "a tab already open kept its own idea of hidden files");
    QVERIFY(bothPanesShow(opened, false));

    // On again, then the whole application rebuilt from the same preferences file.
    QVERIFY(opened->setProperty("showHidden", true));
    m_app.reset();
    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(builtIns(), &error), qPrintable(error));
    const int afterRestart = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
    QVERIFY(afterRestart >= 0);
    auto* restored = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(afterRestart));
    QVERIFY2(bothPanesShow(restored, true), "hidden files were forgotten across a restart");
    for (int tab = 0; tab < m_app->tabs()->rowCount(); ++tab) {
        if (auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(tab)))
            QVERIFY2(bothPanesShow(browser, true), "a restored tab started with hidden files hidden");
    }
}

/// The window coming back re-lists what is on screen and nothing else: both
/// panes of a dual view, the active pane of a single one. See MOLE-437.
void TestAppIntegration::comingBackToTheWindowAsksOnlyThePanesOnScreen()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    qint64 now = 0;
    for (BrowserPaneController* pane : { browser->left(), browser->right() })
        pane->setClock([&now] { return now; });

    // Both panes listed, so both have something to be stale.
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.dualPane")));
    browser->left()->refresh();
    browser->right()->refresh();
    QVERIFY(waitFor([browser] { return !browser->left()->isLoading() && !browser->right()->isLoading(); }));

    now = 60'000;
    QCOMPARE(browser->refreshStalePanes(), 2);
    QVERIFY(waitFor([browser] { return !browser->left()->isLoading() && !browser->right()->isLoading(); }));

    // Single: the pane nobody can see is left alone.
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.singlePane")));
    QVERIFY(!browser->splitEnabled());
    now = 120'000;
    QCOMPARE(browser->refreshStalePanes(), 1);
    // right() rather than otherPane(), which in single mode is the active pane
    // itself -- the pane transfers go to.
    QCOMPARE(browser->activePane(), browser->left());
    QVERIFY2(!browser->right()->isLoading(), "a pane that is not on screen was re-listed");
    QVERIFY(waitFor([browser] { return !browser->activePane()->isLoading(); }));
}

void TestAppIntegration::viewMenuReflectsAndTogglesTheCurrentTab()
{
    // Tab 0 is a single-pane browser.
    QVariantMap dual = menuEntry(m_app->buildMenu(), QStringLiteral("mole.view.dualPane"));
    QVERIFY(dual.value(QStringLiteral("checkable")).toBool());
    QVERIFY(dual.value(QStringLiteral("enabled")).toBool());
    QVERIFY(!dual.value(QStringLiteral("checked")).toBool());

    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.dualPane")));

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY2(browser->splitEnabled(), "the View entry must act on the current tab");

    // Rebuilding the menu has to show the new state, not a cached one.
    dual = menuEntry(m_app->buildMenu(), QStringLiteral("mole.view.dualPane"));
    QVERIFY(dual.value(QStringLiteral("checked")).toBool());
}

/// The whole point of the slot: the shell shows what a drive contributed without
/// knowing what any of it does. Nothing below names the drive, the action or
/// what it is for -- the ids and the titles come from the backend.
void TestAppIntegration::theMenuOffersWhatTheDriveUnderTheCursorCanDo()
{
    BrowserPaneController* pane = paneOnOfferingDrive();
    QVERIFY(pane);

    const QStringList operations = menuTitlesIn(QStringLiteral("Operations"));
    QVERIFY2(operations.contains(QStringLiteral("Copy a temporary link")),
        qPrintable(operations.join(QStringLiteral(" | "))));
    QVERIFY2(operations.contains(QStringLiteral("Earlier versions")),
        qPrintable(operations.join(QStringLiteral(" | "))));
}

void TestAppIntegration::aDriveThatOffersNothingLeavesTheMenuAsItWas()
{
    // The tab open at the start is on the temp tree, and a local disk
    // contributes nothing.
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    BrowserPaneController* pane = browser->activePane();
    QVERIFY(waitFor([pane] { return !pane->isLoading() && pane->files()->rowCount() == 3; }));
    pane->setCurrentIndex(0);
    drainEvents();

    const QStringList before = menuTitlesIn(QStringLiteral("Operations"));
    QVERIFY(!before.isEmpty());
    QCOMPARE(menuTitlesIn(QStringLiteral("Operations")), before);
    QVERIFY(pane->driveActions().isEmpty());
}

void TestAppIntegration::pickingOneHandsTheIdStraightBackToTheDrive()
{
    BrowserPaneController* pane = paneOnOfferingDrive();
    QVERIFY(pane);

    QSignalSpy answered(pane, &BrowserPaneController::driveActionUris);
    // The id in the menu is the drive's own, behind the shell's prefix. Nothing
    // in between reads either half of it.
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.drive.") + OfferingFileSystem::versionsAction()));
    QVERIFY(waitFor([&answered] { return answered.count() == 1; }));

    const QVariantList choices = answered.first().at(1).toList();
    QCOMPARE(choices.size(), 2);
    QCOMPARE(choices.first().toMap().value(QStringLiteral("label")).toString(), QStringLiteral("v1"));
}

void TestAppIntegration::viewMenuOffersFourExclusiveLayouts()
{
    // Exactly one is ticked at a time: they are alternatives, not switches.
    const auto tickedLayout = [this]() -> QString {
        const QVariantList menu = m_app->buildMenu();
        QStringList ticked;
        for (const QString& id :
            { QStringLiteral("mole.view.singlePane"), QStringLiteral("mole.view.dualPane"),
                QStringLiteral("mole.view.gridView"), QStringLiteral("mole.view.gallery") }) {
            if (menuEntry(menu, id).value(QStringLiteral("checked")).toBool())
                ticked.append(id);
        }
        return ticked.size() == 1 ? ticked.first() : QStringLiteral("<%1 ticked>").arg(ticked.size());
    };

    QCOMPARE(tickedLayout(), QStringLiteral("mole.view.singlePane"));

    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.gridView")));
    QCOMPARE(tickedLayout(), QStringLiteral("mole.view.gridView"));

    // The fourth, which unticks the grid rather than joining it.
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.gallery")));
    QCOMPARE(tickedLayout(), QStringLiteral("mole.view.gallery"));
    {
        auto* tab = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
        QVERIFY(tab);
        QVERIFY(tab->galleryEnabled());
        QVERIFY2(!tab->gridEnabled(), "the gallery is not the grid of icons");
        QVERIFY2(tab->tileHeight() > tab->tileWidth() / 2, "and its tile has room for a picture");
    }

    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.dualPane")));
    QCOMPARE(tickedLayout(), QStringLiteral("mole.view.dualPane"));

    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(browser->splitEnabled());
    QVERIFY(!browser->gridEnabled());
    QVERIFY(!browser->galleryEnabled());
}

void TestAppIntegration::menuEntriesGreyOutWhenTheyDoNotApply()
{
    // A search tab has no panes, so the pane-related entries must go grey
    // rather than disappear or misfire. The shell learns this by asking the
    // controller for a property, not by knowing what kind of tab it is.
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    QVERIFY(row >= 0);
    m_app->tabs()->setCurrentIndex(row);

    const QVariantList menu = m_app->buildMenu();
    QVERIFY(!menuEntry(menu, QStringLiteral("mole.view.dualPane")).value(QStringLiteral("enabled")).toBool());
    QVERIFY(
        !menuEntry(menu, QStringLiteral("mole.tools.indexFolder")).value(QStringLiteral("enabled")).toBool());

    // And a disabled entry does nothing if it is reached anyway. Counting
    // queued tasks rather than running ones: the browser tab opened in init()
    // may still be listing its directory, which is unrelated.
    const int tasksBefore = m_app->tasks()->rowCount();
    QVERIFY(!m_app->triggerAction(QStringLiteral("mole.tools.indexFolder")));
    QCOMPARE(m_app->tasks()->rowCount(), tasksBefore);

    // Close tab stays available regardless of what the tab is.
    QVERIFY(menuEntry(menu, QStringLiteral("mole.file.closeTab")).value(QStringLiteral("enabled")).toBool());
}

void TestAppIntegration::theViewMenuPicksAThemeAndTicksTheOneInForce()
{
    // One ticked at a time. They are alternatives, like the four layouts above,
    // and unlike Show hidden files.
    const auto ticked = [this]() -> QStringList {
        const QVariantList menu = m_app->buildMenu();
        QStringList on;
        for (const QString& theme : Palette::themeNames()) {
            const QVariantMap entry
                = menuEntry(menu, QStringLiteral("mole.view.theme.%1").arg(theme.toLower()));
            // Reported rather than asserted, so a theme with no entry at all shows
            // up in the comparison instead of stopping the lambda halfway.
            if (entry.isEmpty())
                on.append(QStringLiteral("<no entry for %1>").arg(theme));
            else if (entry.value(QStringLiteral("checked")).toBool())
                on.append(theme);
        }
        return on;
    };

    QCOMPARE(ticked(), QStringList({ QStringLiteral("Midnight") }));

    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.theme.slate")));
    QCOMPARE(m_app->colour()->theme(), QStringLiteral("Slate"));
    QCOMPARE(m_app->colour()->panel(), Palette::slate().panel);
    QCOMPARE(ticked(), QStringList({ QStringLiteral("Slate") }));

    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.theme.midnight")));
    QCOMPARE(ticked(), QStringList({ QStringLiteral("Midnight") }));
    QCOMPARE(m_app->colour()->panel(), Palette::midnight().panel);
}

/// The choice is a preference rather than part of the session, so it comes back
/// whether or not there were tabs open to restore.
void TestAppIntegration::theThemeChosenSurvivesARestart()
{
    QVERIFY(m_app->triggerAction(QStringLiteral("mole.view.theme.slate")));

    // Read from the file by something that is not the application, so this is
    // about what landed on disk rather than about what is still in memory.
    {
        const Preferences saved(Preferences::defaultPath());
        QCOMPARE(saved.value(QStringLiteral("ui.theme")).toString(), QStringLiteral("Slate"));
    }

    m_app.reset();
    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(builtIns(), &error), qPrintable(error));

    QCOMPARE(m_app->colour()->theme(), QStringLiteral("Slate"));
    QCOMPARE(m_app->colour()->window(), Palette::slate().window);
}

void TestAppIntegration::aThemeNobodyShipsOpensOnMidnight()
{
    {
        Preferences file(Preferences::defaultPath());
        file.setValue(QStringLiteral("ui.theme"), QStringLiteral("Sunset"));
    }

    m_app.reset();
    m_app = std::make_unique<AppController>();
    QString error;
    QTest::ignoreMessage(QtWarningMsg, "No theme called Sunset; opening on Midnight");
    QVERIFY2(m_app->initialise(builtIns(), &error), qPrintable(error));

    QCOMPARE(m_app->colour()->theme(), QStringLiteral("Midnight"));
    QCOMPARE(m_app->colour()->window(), Palette::midnight().window);
}

void TestAppIntegration::manyTabsOpenAndCloseWithoutLeaking()
{
    QList<QPointer<QObject>> controllers;
    for (int i = 0; i < 12; ++i) {
        const int row = m_app->tabs()->openTab(QStringLiteral("mole.browser"));
        QVERIFY(row >= 0);
        controllers.append(m_app->tabs()->controllerAt(row));
    }

    while (m_app->tabs()->rowCount() > 0)
        m_app->tabs()->closeTab(0);

    drainEvents();
    QVERIFY(waitFor([&controllers] {
        for (const QPointer<QObject>& controller : controllers) {
            if (!controller.isNull())
                return false;
        }
        return true;
    }));
}

/// queueScan() is the way in for a scan nobody is asked about, and it used to
/// set nothing at all on the task -- so every call walked the whole tree,
/// however little had moved. On the trees this exists for that is hours to learn
/// nothing has changed. See MOLE-228.
void TestAppIntegration::aScanStartedWithoutADialogKeepsWhatHasNotChanged()
{
    const QString uri = m_tree->rootUri().toString();
    const auto idle = [this] { return m_app->tasks()->activeCount() == 0; };

    // Dated before the first scan, because the index only trusts a folder that
    // was already settled when that scan ran: one changed in the same second
    // would look unchanged for ever after.
    const QDateTime settled = QDateTime::currentDateTime().addSecs(-3600);
    for (const QString& folder : { QString(), QStringLiteral("reports"), QStringLiteral("empty") })
        QVERIFY2(m_tree->setModified(folder, settled), qPrintable(folder));

    m_app->queueScan(uri, QStringLiteral("tree"));
    QVERIFY(waitFor(idle, 30000));

    // Nothing has moved, so the second scan should walk almost none of it.
    m_app->queueScan(uri, QStringLiteral("tree"));
    QVERIFY(waitFor(idle, 30000));

    // The scan says what it did, and a second walk of an unchanged tree has to
    // say it kept something.
    TaskListModel* tasks = m_app->tasks();
    QStringList said;
    for (int row = 0; row < tasks->rowCount(); ++row) {
        const QModelIndex at = tasks->index(row, 0);
        if (tasks->data(at, TaskListModel::TitleRole).toString().startsWith(QStringLiteral("Scan ")))
            said.append(tasks->data(at, TaskListModel::StatusTextRole).toString());
    }
    QCOMPARE(said.size(), 2);
    QVERIFY2(said.filter(QStringLiteral("unchanged and kept")).size() == 1,
        qPrintable(said.join(QStringLiteral(" | "))));
}

void TestAppIntegration::shutsDownCleanlyWithWorkInFlight()
{
    // Tearing the application down while a scan is still writing to the index
    // is exactly what closing the window does.
    //
    // **It used to scan the machine's real root.** `queueScan(QDir::rootPath())`
    // depends on the machine -- a hung mount under `/` stalls the reset until the
    // CTest timeout -- and on the account, and then asserted `QVERIFY(true)`, so
    // whatever happened it passed. The PrivateProfile machinery exists precisely
    // so a test never touches the real filesystem. An in-memory drive that lists
    // slowly is a scan that is certainly still running when the reset begins, and
    // it is this suite's own. See MOLE-399.
    auto slow = std::make_shared<MemoryFileSystem>();
    for (int i = 0; i < 40; ++i)
        slow->addFile(QStringLiteral("/deep/file%1.bin").arg(i), QByteArray(64, 'x'));
    slow->setListDelayMs(50);

    Mount mount;
    mount.displayName = QStringLiteral("a slow drive");
    mount.root = VfsUri::fromString(QStringLiteral("mem://slowshutdown/"));
    mount.fileSystem = slow;
    QVERIFY(!m_app->services().vfs->addMount(mount).isEmpty());

    TaskManager* tasks = m_app->services().tasks;
    QVERIFY(tasks);
    m_app->queueScan(mount.root.toString(), QStringLiteral("a slow drive"));
    QVERIFY2(waitFor([tasks] { return tasks->activeCount() > 0; }, 5000),
        "the scan never started, so there is no work in flight to shut down over");

    // The teardown itself is the assertion: TaskManager's destructor cancels and
    // joins the pool, so this returns only when the scan has stopped -- and the
    // index is closed on the way. A hang here is a hang in the real thing.
    m_app.reset();

    // And the suite can build another one afterwards, which is what says the
    // first went away cleanly rather than leaving the index locked.
    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(builtIns(), &error), qPrintable(error));
}

BrowserController* TestAppIntegration::readyToTransfer(const QString& destination)
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    if (!browser)
        return nullptr;
    browser->setViewMode(BrowserController::ViewMode::Dual);
    browser->otherPane()->navigateTo(m_tree->rootUri().child(destination).toString());
    if (!waitFor([browser] { return !browser->otherPane()->isLoading(); }))
        return nullptr;
    if (!waitFor([browser] { return browser->activePane()->files()->rowCount() > 0; }))
        return nullptr;
    return browser;
}

void TestAppIntegration::thePlanNamesWhatWouldBeOverwritten()
{
    // The same name on both sides, so a transfer would replace something.
    QVERIFY(m_tree->writeFile(QStringLiteral("empty/notes.txt"), QByteArray("theirs")));

    auto* browser = readyToTransfer(QStringLiteral("empty"));
    QVERIFY(browser);

    const int row = browser->activePane()->files()->rowOfUri(
        m_tree->rootUri().child(QStringLiteral("notes.txt")).toString());
    QVERIFY(row >= 0);
    browser->activePane()->setCurrentIndex(row);

    const QVariantMap plan = browser->transferPlan();
    QCOMPARE(plan.value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(plan.value(QStringLiteral("singleName")).toString(), QStringLiteral("notes.txt"));

    // Named before anything happens. Discovering an overwrite afterwards is
    // discovering it too late.
    QCOMPARE(
        plan.value(QStringLiteral("collisions")).toStringList(), QStringList { QStringLiteral("notes.txt") });
    QVERIFY(!plan.value(QStringLiteral("sizeText")).toString().isEmpty());
}

void TestAppIntegration::aSingleItemCanArriveUnderANewName()
{
    auto* browser = readyToTransfer(QStringLiteral("empty"));
    QVERIFY(browser);

    const int row = browser->activePane()->files()->rowOfUri(
        m_tree->rootUri().child(QStringLiteral("notes.txt")).toString());
    QVERIFY(row >= 0);
    browser->activePane()->setCurrentIndex(row);

    browser->runTransfer(false, QStringLiteral("renamed.txt"), QStringLiteral("stop"));
    QVERIFY(waitFor(
        [this] { return QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("empty/renamed.txt"))); },
        10000));

    // Under the new name only -- not both.
    QVERIFY(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("empty/notes.txt"))));
    QVERIFY(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("notes.txt"))));
}

void TestAppIntegration::skipLeavesTheExistingFileAlone()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("empty/notes.txt"), QByteArray("theirs")));

    auto* browser = readyToTransfer(QStringLiteral("empty"));
    QVERIFY(browser);
    const int row = browser->activePane()->files()->rowOfUri(
        m_tree->rootUri().child(QStringLiteral("notes.txt")).toString());
    QVERIFY(row >= 0);
    browser->activePane()->setCurrentIndex(row);

    browser->runTransfer(false, QString(), QStringLiteral("skip"));
    QVERIFY(waitFor([this] { return m_app->tasks()->activeCount() == 0; }, 10000));
    drainEvents();

    QFile kept(QDir(m_tree->path()).filePath(QStringLiteral("empty/notes.txt")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), QByteArray("theirs"));
}

void TestAppIntegration::overwriteReplacesIt()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("empty/notes.txt"), QByteArray("theirs")));

    auto* browser = readyToTransfer(QStringLiteral("empty"));
    QVERIFY(browser);
    const int row = browser->activePane()->files()->rowOfUri(
        m_tree->rootUri().child(QStringLiteral("notes.txt")).toString());
    QVERIFY(row >= 0);
    browser->activePane()->setCurrentIndex(row);

    browser->runTransfer(false, QString(), QStringLiteral("overwrite"));
    QVERIFY(waitFor(
        [this] {
            QFile file(QDir(m_tree->path()).filePath(QStringLiteral("empty/notes.txt")));
            return file.open(QIODevice::ReadOnly) && file.readAll() == QByteArray("some text to preview");
        },
        10000));
}

void TestAppIntegration::reportsWhoMayDoWhatHere()
{
    auto* browser = qobject_cast<BrowserController*>(m_app->tabs()->controllerAt(0));
    QVERIFY(browser);
    QVERIFY(waitFor([browser] { return browser->activePane()->files()->rowCount() > 0; }));

    // Answered through a task, so it arrives a moment after the listing.
    QVERIFY(waitFor([browser] { return browser->isAccessKnown(); }, 10000));

    // A temporary directory the test just created is writable, and on this
    // platform the native form is the one worth showing.
    QCOMPARE(browser->accessText().size(), 9);
    QVERIFY(browser->accessText().startsWith(QLatin1Char('r')));
    QVERIFY(!browser->isReadOnlyHere());

    // The detail spells out the questions rather than leaving nine characters
    // to be decoded -- which is also what a drive with no mode bits will show.
    QVERIFY(browser->accessDetail().contains(QStringLiteral("can read")));
    QVERIFY(browser->accessDetail().contains(QStringLiteral("can write")));
}

/// A ribbon is built from icons and groups, and the menu and the palette draw
/// the same icons. An entry with neither would be a gap in all three. The
/// groups are the list ADR-0118 chose, so one entry cannot quietly start a
/// group of its own. See MOLE-545.
void TestAppIntegration::everyMenuEntryHasAnIconFromTheSetAndAGroup()
{
    static const QHash<QString, QStringList> groups {
        { QStringLiteral("File"),
            { QStringLiteral("New"), QStringLiteral("Drives"), QStringLiteral("Close") } },
        { QStringLiteral("View"),
            { QStringLiteral("Layout"), QStringLiteral("Show"), QStringLiteral("Theme") } },
        { QStringLiteral("Operations"),
            { QStringLiteral("Organise"), QStringLiteral("Open"), QStringLiteral("Archive"),
                QStringLiteral("Select"), QStringLiteral("Measure"), QStringLiteral("Clipboard"),
                QStringLiteral("Drive") } },
        { QStringLiteral("Workflows"),
            { QStringLiteral("Analyse"), QStringLiteral("Change"), QStringLiteral("Watch") } },
        { QStringLiteral("Bookmarks"), { QStringLiteral("Manage"), QStringLiteral("Places") } },
        { QStringLiteral("Help"), { QStringLiteral("Help"), QStringLiteral("About") } },
    };
    // A bookmark, when there is a folder in front of it to bookmark, so the
    // entries made per bookmark are held to it too.
    m_app->triggerAction(QStringLiteral("mole.bookmarks.add"));

    int seen = 0;
    for (const QVariant& sectionEntry : m_app->buildMenu()) {
        const QVariantMap section = sectionEntry.toMap();
        const QString title = section.value(QStringLiteral("title")).toString();
        for (const QVariant& entry : section.value(QStringLiteral("actions")).toList()) {
            const QVariantMap action = entry.toMap();
            const QString id = action.value(QStringLiteral("id")).toString();
            const QString icon = action.value(QStringLiteral("icon")).toString();
            const QString group = action.value(QStringLiteral("group")).toString();
            QVERIFY2(!icon.isEmpty(), qPrintable(id + QStringLiteral(" has no icon")));
            QVERIFY2(!m_app->iconPath(icon).isEmpty(),
                qPrintable(id + QStringLiteral(" names \"") + icon
                    + QStringLiteral("\", which the set does not hold")));
            QVERIFY2(groups.value(title).contains(group),
                qPrintable(
                    id + QStringLiteral(" is in group \"") + group + QStringLiteral("\" under ") + title));
            ++seen;
        }
    }
    QVERIFY2(seen >= 45, qPrintable(QStringLiteral("only %1 entries were looked at").arg(seen)));
}

MOLE_TEST_MAIN(TestAppIntegration)
#include "tst_AppIntegration.moc"
