#include "plugins/builtin/BuiltinPlugin.h"
#include "plugins/builtin/SearchFeatures.h"
#include "support/MoleTestMain.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"
#include "ui/models/TaskListModel.h"

#include "core/index/IndexDatabase.h"
#include "core/index/ScanOptions.h"
#include "core/vfs/VfsManager.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QFile>
#include <QTemporaryDir>

#include <cmath>

using namespace mole;
using namespace mole::test;

/// `text:` in the search tab: answered from the index's transcripts alone,
/// ranked best first, each row carrying the words that matched -- and a scope
/// that has no transcripts says so rather than answering "nothing". See
/// MOLE-480.
///
/// The transcripts are written straight into the index rather than read by a
/// model, so this runs on every build: what it holds is the search, and the
/// reading is tst_ImageScan's.
class TestTextSearch : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void theWordsOnAnImageFindItAndTheRowShowsThem();
    void theBestMatchLeadsUntilAColumnIsChosen();
    void itCombinesWithTheOtherCriteria();
    void aFolderNobodyIndexedSaysTextIsOnlyInTheIndex();
    void aVolumeIndexedWithoutReadingImagesIsNamed();
    void aMixedScopeSaysHowManyFoldersWereNotRead();
    void theLineAndASavedSearchKeepIt();

    void showsRanksByLikenessAndPrintsNoNumber();
    void nothingLikeTheDescriptionIsSaid();
    void anotherModelsImagesAreCountedOnTheStatusLine();
    void withoutTheModelTheSearchSaysWhatItNeeds();
    void aFolderNobodyDescribedSaysSo();

    void plainWordsAskNamesAndTranscriptsAndSayWhere();
    void theNameKeyAsksTheNameAlone();
    void aWalkKeepsWhatTheIndexReadOffAnImage();
    void theWordsCanAlsoBeLookedForInsideTheFiles();
    void plainWordsAddImagesThatLookLikeThemLast();

private:
    int sourcesOf(const FileListModel* results, const QString& name) const;
    /// A volume at `root`, written directly, with a transcript for each file
    /// when `read` is true and the scan recorded as having read images.
    void addVolume(const QString& root, const QList<QPair<QString, QString>>& files, bool read);
    /// A volume at `root` whose images were described: each file with its
    /// vector and the model revision that made it.
    void addDescribed(const QString& root, const QList<std::tuple<QString, QList<float>, QString>>& files);
    /// The search tab with a stand-in model: every description is the first
    /// axis, the revision is "m1" and the threshold 0.3.
    void standInModel(LiveSearchController* search);
    static QList<float> at(double angle);
    LiveSearchController* searchOver(const QString& root);
    bool runToEnd(LiveSearchController* search);
    QStringList namesInOrder(const FileListModel* results) const;
    QString matchLineOf(const FileListModel* results, const QString& name) const;

    PrivateProfile m_profile;
    std::unique_ptr<TempTree> m_tree;
    std::unique_ptr<AppController> m_app;
    std::shared_ptr<MemoryFileSystem> m_mem;
};

void TestTextSearch::initTestCase()
{
    QVERIFY(m_profile.isValid());
    qputenv("MOLE_PLUGIN_PATH", QByteArray(MOLE_TEST_PLUGIN_DIR));
}

void TestTextSearch::init()
{
    m_profile.clearVolatileState();
    QFile::remove(QString::fromLocal8Bit(qgetenv("MOLE_INDEX_PATH")));

    m_tree = std::make_unique<TempTree>();
    QVERIFY(m_tree->isValid());
    std::vector<std::unique_ptr<IPlugin>> plugins;
    plugins.push_back(std::make_unique<BuiltinPlugin>(m_tree->rootUri().toString()));
    m_app = std::make_unique<AppController>();
    QString error;
    QVERIFY2(m_app->initialise(std::move(plugins), &error), qPrintable(error));
    QVERIFY(m_app->services().index->fullTextAvailable());

    m_mem = std::make_shared<MemoryFileSystem>();
    Mount scratch;
    scratch.id = QStringLiteral("scratch");
    scratch.displayName = QStringLiteral("Scratch");
    scratch.root = VfsUri::fromString(QStringLiteral("mem:///"));
    scratch.fileSystem = m_mem;
    QVERIFY(!m_app->services().vfs->addMount(scratch).isEmpty());
    m_mem->addFile(QStringLiteral("/shots/placeholder.txt"), QByteArray("x"));
    m_mem->addFile(QStringLiteral("/plain/placeholder.txt"), QByteArray("x"));
}

void TestTextSearch::cleanup()
{
    m_app.reset();
    m_mem.reset();
    m_tree.reset();
}

void TestTextSearch::addVolume(const QString& root, const QList<QPair<QString, QString>>& files, bool read)
{
    IndexDatabase* index = m_app->services().index;
    UsingTheIndexOnPurpose direct(index);
    const QString rootPath = VfsUri::fromString(root).path();
    const Result<qint64> volume = index->upsertVolume(VfsUri::fromString(root), rootPath.section('/', -1));
    QVERIFY(volume.ok());
    const Result<qint64> scan = index->beginScan(volume.value());
    QVERIFY(scan.ok());

    QList<IndexedFile> rows;
    QList<DerivedResult> transcripts;
    qint64 size = 100;
    for (const auto& [name, text] : files) {
        IndexedFile row;
        row.name = name;
        row.parentPath = rootPath;
        row.path = rootPath + QLatin1Char('/') + name;
        row.extension = name.section('.', -1);
        row.size = ++size; // different sizes, so a size criterion can tell them apart
        row.modifiedEpoch = 1700000000;
        rows.append(row);
        DerivedResult result;
        result.volumeId = volume.value();
        result.path = row.path;
        result.size = row.size;
        result.modifiedEpoch = row.modifiedEpoch;
        result.kind = DerivedKind::Text;
        result.revision = QStringLiteral("r1");
        result.text = text;
        transcripts.append(result);
    }
    QVERIFY(index->insertBatch(volume.value(), scan.value(), rows).ok());
    ScanOptions options;
    options.imageText = read;
    QVERIFY(index->commitScan(volume.value(), scan.value(), QDateTime::currentDateTime(), options).ok());
    if (read)
        QVERIFY(index->writeDerived(transcripts).ok());
    QVERIFY(refreshIndexSummary(m_app->services().indexSummary));
}

QList<float> TestTextSearch::at(double angle)
{
    QList<float> v(8, 0.0f);
    v[0] = static_cast<float>(std::cos(angle));
    v[1] = static_cast<float>(std::sin(angle));
    return v;
}

void TestTextSearch::addDescribed(const QString& root, const QList<std::tuple<QString, QList<float>, QString>>& files)
{
    IndexDatabase* index = m_app->services().index;
    UsingTheIndexOnPurpose direct(index);
    const QString rootPath = VfsUri::fromString(root).path();
    const Result<qint64> volume = index->upsertVolume(VfsUri::fromString(root), rootPath.section('/', -1));
    QVERIFY(volume.ok());
    const Result<qint64> scan = index->beginScan(volume.value());
    QVERIFY(scan.ok());
    QList<IndexedFile> rows;
    QList<DerivedResult> vectors;
    for (const auto& [name, vector, revision] : files) {
        IndexedFile row;
        row.name = name;
        row.parentPath = rootPath;
        row.path = rootPath + QLatin1Char('/') + name;
        row.extension = name.section('.', -1);
        row.size = 100;
        row.modifiedEpoch = 1700000000;
        rows.append(row);
        DerivedResult result;
        result.volumeId = volume.value();
        result.path = row.path;
        result.size = row.size;
        result.modifiedEpoch = row.modifiedEpoch;
        result.kind = DerivedKind::Vector;
        result.revision = revision;
        result.vector = vector;
        vectors.append(result);
    }
    QVERIFY(index->insertBatch(volume.value(), scan.value(), rows).ok());
    ScanOptions options;
    options.imageSearch = true;
    QVERIFY(index->commitScan(volume.value(), scan.value(), QDateTime::currentDateTime(), options).ok());
    QVERIFY(index->writeDerived(vectors).ok());
    QVERIFY(refreshIndexSummary(m_app->services().indexSummary));
}

void TestTextSearch::standInModel(LiveSearchController* search)
{
    search->setTextEmbedder(
        [](const QString&, QList<float>* vector, QString*) {
            *vector = at(0);
            return true;
        },
        QStringLiteral("m1"), 0.3f);
}

LiveSearchController* TestTextSearch::searchOver(const QString& root)
{
    const int row = m_app->tabs()->openTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return nullptr;
    auto* search = qobject_cast<LiveSearchController*>(m_app->tabs()->controllerAt(row));
    if (search)
        search->setRootUri(root);
    return search;
}

bool TestTextSearch::runToEnd(LiveSearchController* search)
{
    search->start();
    return waitFor([search] { return !search->isRunning(); }, 20000);
}

QStringList TestTextSearch::namesInOrder(const FileListModel* results) const
{
    QStringList names;
    for (int row = 0; row < results->rowCount(); ++row)
        names.append(results->index(row, 0).data(FileListModel::NameRole).toString());
    return names;
}

QString TestTextSearch::matchLineOf(const FileListModel* results, const QString& name) const
{
    for (int row = 0; row < results->rowCount(); ++row) {
        const QModelIndex at = results->index(row, 0);
        if (at.data(FileListModel::NameRole).toString() == name)
            return at.data(FileListModel::MatchLineRole).toString();
    }
    return QStringLiteral("<no such row>");
}

void TestTextSearch::theWordsOnAnImageFindItAndTheRowShowsThem()
{
    addVolume(QStringLiteral("mem:///shots"),
        // Line breaks, as OCR writes them: a snippet that kept them drew three
        // lines in a row 34 px tall, over its neighbours. See MOLE-492.
        { { QStringLiteral("meeting.png"), QStringLiteral("Prezentacja\nwyników   kwartalnych\n\ndla zarządu") },
            { QStringLiteral("title.png"), QStringLiteral("Prezentacja") },
            { QStringLiteral("cat.png"), QStringLiteral("") } },
        true);
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:\"prezentacja wyniki\""));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    QVERIFY(runToEnd(search));

    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("meeting.png") });
    const QString shown = matchLineOf(search->results(), QStringLiteral("meeting.png"));
    // Marked with characters no transcript holds, rather than brackets an image
    // can hold, and on one line.
    const QString open(IndexDatabase::kMatchOpen);
    const QString close(IndexDatabase::kMatchClose);
    QVERIFY2(shown.contains(open + QStringLiteral("Prezentacja") + close)
            && shown.contains(open + QStringLiteral("wyników") + close),
        qPrintable(shown));
    QVERIFY2(!shown.contains(QLatin1Char('\n')) && !shown.contains(QStringLiteral("  ")), qPrintable(shown));
    QVERIFY(!shown.contains(QLatin1Char('[')));
    QCOMPARE(search->results()->index(0, 0).data(FileListModel::MatchLineNumberRole).toInt(), 0);
    QVERIFY2(search->statusText().contains(QStringLiteral("from the index")), qPrintable(search->statusText()));
}

void TestTextSearch::theBestMatchLeadsUntilAColumnIsChosen()
{
    // bm25 prefers the short transcript where the word is most of the text; by
    // name, "aaa-long" would lead.
    addVolume(QStringLiteral("mem:///shots"),
        { { QStringLiteral("aaa-long.png"),
              QStringLiteral("faktura numer siedem wystawiona dnia dziesiątego grudnia przez dział księgowości "
                             "firmy na kwotę netto do zapłaty w terminie czternastu dni od daty") },
            { QStringLiteral("zzz-short.png"), QStringLiteral("faktura faktura") } },
        true);
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:faktura"));
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()),
        (QStringList { QStringLiteral("zzz-short.png"), QStringLiteral("aaa-long.png") }));
    QVERIFY(search->results()->isRanked());

    // Sorting by a column is asking for that order instead -- even the one that
    // was already set.
    search->results()->setSortKey(FileListModel::SortKey::Name);
    QCOMPARE(namesInOrder(search->results()),
        (QStringList { QStringLiteral("aaa-long.png"), QStringLiteral("zzz-short.png") }));
    QVERIFY(!search->results()->isRanked());
    // Set aside rather than lost: Relevance brings it back. See MOLE-485.
    QVERIFY(search->results()->hasRanking());
    search->results()->sortByColumn(QStringLiteral("relevance"));
    QCOMPARE(namesInOrder(search->results()),
        (QStringList { QStringLiteral("zzz-short.png"), QStringLiteral("aaa-long.png") }));
}

void TestTextSearch::itCombinesWithTheOtherCriteria()
{
    addVolume(QStringLiteral("mem:///shots"),
        { { QStringLiteral("receipt.png"), QStringLiteral("paragon fiskalny") },
            { QStringLiteral("receipt.jpg"), QStringLiteral("paragon fiskalny") } },
        true);
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:paragon ext:jpg"));
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("receipt.jpg") });
}

void TestTextSearch::aFolderNobodyIndexedSaysTextIsOnlyInTheIndex()
{
    LiveSearchController* search = searchOver(QStringLiteral("mem:///plain"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:paragon"));
    search->start();
    QVERIFY(!search->isRunning());
    QCOMPARE(search->statusText(), QStringLiteral("Text in images is searched only in indexed folders"));
    QCOMPARE(search->results()->rowCount(), 0);
}

void TestTextSearch::aVolumeIndexedWithoutReadingImagesIsNamed()
{
    addVolume(QStringLiteral("mem:///shots"), { { QStringLiteral("receipt.png"), QString() } }, false);
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:paragon"));
    search->start();
    QVERIFY(!search->isRunning());
    QVERIFY2(search->statusText().startsWith(QStringLiteral("Text in images is searched only in")),
        qPrintable(search->statusText()));
    QVERIFY2(search->statusText().contains(QStringLiteral("shots")), qPrintable(search->statusText()));
}

void TestTextSearch::aMixedScopeSaysHowManyFoldersWereNotRead()
{
    addVolume(QStringLiteral("mem:///all/read"), { { QStringLiteral("a.png"), QStringLiteral("paragon") } }, true);
    addVolume(QStringLiteral("mem:///all/unread"), { { QStringLiteral("b.png"), QString() } }, false);
    m_mem->addFile(QStringLiteral("/all/read/a.png"), QByteArray("x"));
    LiveSearchController* search = searchOver(QStringLiteral("mem:///all"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:paragon"));
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("a.png") });
    QVERIFY2(search->statusText().contains(QStringLiteral("1 of the 2 indexed folders here did not read text")),
        qPrintable(search->statusText()));
}

void TestTextSearch::theLineAndASavedSearchKeepIt()
{
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("text:'\"wyniki kwartalne\" zarząd'"));
    QVERIFY(search->queryLineError().isEmpty());
    QCOMPARE(search->imageText(), QStringLiteral("\"wyniki kwartalne\" zarząd"));

    // The tab's own memory, as a session restores it.
    const QVariantMap state = search->saveState();
    LiveSearchController* again = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(again);
    again->restoreState(state);
    QCOMPARE(again->imageText(), search->imageText());

    // A field set by hand reaches the line.
    again->setImageText(QStringLiteral("faktura"));
    QVERIFY2(again->queryLine().contains(QStringLiteral("text:faktura")), qPrintable(again->queryLine()));
}

void TestTextSearch::showsRanksByLikenessAndPrintsNoNumber()
{
    addDescribed(QStringLiteral("mem:///shots"),
        { { QStringLiteral("aaa-far.jpg"), at(1.0), QStringLiteral("m1") }, // cos 0.54
            { QStringLiteral("zzz-close.jpg"), at(0.2), QStringLiteral("m1") }, // cos 0.98
            { QStringLiteral("mmm-unlike.jpg"), at(1.5), QStringLiteral("m1") } }); // cos 0.07
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    standInModel(search);
    search->setQueryLine(QStringLiteral("shows:\"pies na plaży\""));
    QVERIFY2(search->queryLineError().isEmpty(), qPrintable(search->queryLineError()));
    QCOMPARE(search->imageLike(), QStringLiteral("pies na plaży"));
    QVERIFY(runToEnd(search));

    QCOMPARE(namesInOrder(search->results()),
        (QStringList { QStringLiteral("zzz-close.jpg"), QStringLiteral("aaa-far.jpg") }));
    // The order is the answer. The rows used to print the cosine as "N% alike",
    // and under SigLIP 2 a real match measures 0.09 to 0.19, so the best hit in
    // a library read "14% alike" and looked like a miss. See MOLE-487.
    QCOMPARE(matchLineOf(search->results(), QStringLiteral("zzz-close.jpg")), QString());
    QCOMPARE(matchLineOf(search->results(), QStringLiteral("aaa-far.jpg")), QString());
    QVERIFY(search->results()->isRanked());
    QVERIFY2(search->statusText().contains(QStringLiteral("from the index")), qPrintable(search->statusText()));
}

void TestTextSearch::nothingLikeTheDescriptionIsSaid()
{
    addDescribed(QStringLiteral("mem:///shots"), { { QStringLiteral("unlike.jpg"), at(1.5), QStringLiteral("m1") } });
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    standInModel(search);
    search->setQueryLine(QStringLiteral("shows:dog"));
    QVERIFY(runToEnd(search));
    QCOMPARE(search->results()->rowCount(), 0);
    QCOMPARE(search->statusText(), QStringLiteral("Nothing looked enough like that"));
}

void TestTextSearch::anotherModelsImagesAreCountedOnTheStatusLine()
{
    addDescribed(QStringLiteral("mem:///shots"),
        { { QStringLiteral("mine.jpg"), at(0.1), QStringLiteral("m1") },
            { QStringLiteral("old-a.jpg"), at(0.1), QStringLiteral("m0") },
            { QStringLiteral("old-b.jpg"), at(0.1), QStringLiteral("m0") } });
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    standInModel(search);
    search->setQueryLine(QStringLiteral("shows:dog"));
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("mine.jpg") });
    QVERIFY2(search->statusText().contains(
                 QStringLiteral("2 images described by another model were skipped; a rescan describes them again")),
        qPrintable(search->statusText()));
}

void TestTextSearch::withoutTheModelTheSearchSaysWhatItNeeds()
{
    addDescribed(QStringLiteral("mem:///shots"), { { QStringLiteral("mine.jpg"), at(0.1), QStringLiteral("m1") } });
    // Nothing installed: the models directory is an empty one of the test's own.
    QTemporaryDir models;
    qputenv("MOLE_MODELS_PATH", models.path().toLocal8Bit());
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("shows:dog"));
    search->start();
    qunsetenv("MOLE_MODELS_PATH");
    QVERIFY(!search->isRunning());
    QVERIFY2(search->statusText().contains(QStringLiteral("needs the image-search model")),
        qPrintable(search->statusText()));
}

void TestTextSearch::aFolderNobodyDescribedSaysSo()
{
    LiveSearchController* search = searchOver(QStringLiteral("mem:///plain"));
    QVERIFY(search);
    standInModel(search);
    search->setQueryLine(QStringLiteral("shows:dog"));
    search->start();
    QCOMPARE(search->statusText(), QStringLiteral("Images are searched by what they show only in indexed folders"));

    // A volume that read text but did not describe images is named.
    addVolume(QStringLiteral("mem:///shots"), { { QStringLiteral("a.png"), QStringLiteral("x") } }, true);
    LiveSearchController* shots = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(shots);
    standInModel(shots);
    shots->setQueryLine(QStringLiteral("shows:dog"));
    shots->start();
    QVERIFY2(shots->statusText().contains(QStringLiteral("was indexed without describing images")),
        qPrintable(shots->statusText()));
}

MOLE_TEST_MAIN(TestTextSearch)
int TestTextSearch::sourcesOf(const FileListModel* results, const QString& name) const
{
    for (int row = 0; row < results->rowCount(); ++row) {
        const QModelIndex at = results->index(row, 0);
        if (at.data(FileListModel::NameRole).toString() == name)
            return at.data(FileListModel::MatchSourcesRole).toInt();
    }
    return -1;
}

// Plain words used to be a file name and nothing more, so a name over a folder
// of screenshots that show it found nothing. They now ask everything the
// index answers quickly, and each row says how it matched. See MOLE-493.
void TestTextSearch::plainWordsAskNamesAndTranscriptsAndSayWhere()
{
    addVolume(QStringLiteral("mem:///shots"),
        { { QStringLiteral("faktura-2026.png"), QString() }, { QStringLiteral("scan.png"), QStringLiteral("Faktura nr 7") },
            { QStringLiteral("kot.png"), QStringLiteral("kot na kanapie") } },
        true);
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("faktura"));
    QVERIFY(runToEnd(search));

    QCOMPARE(namesInOrder(search->results()),
        (QStringList { QStringLiteral("faktura-2026.png"), QStringLiteral("scan.png") }));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("faktura-2026.png")), int(MatchedName));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("scan.png")), int(MatchedImageText));
    QVERIFY(matchLineOf(search->results(), QStringLiteral("scan.png")).contains(IndexDatabase::kMatchOpen));
    QCOMPARE(search->queryLine(), QStringLiteral("faktura"));

    // The chips count each way, and switching one off hides what matched only so.
    QCOMPARE(search->results()->sourceCount(MatchedImageText), 1);
    search->results()->setHiddenSources(MatchedImageText);
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("faktura-2026.png") });
    QCOMPARE(search->results()->sourceCount(MatchedImageText), 1);
    search->results()->setHiddenSources(0);
    QCOMPARE(search->results()->rowCount(), 2);
    QVERIFY(search->results()->isRanked());

    // Words found only in names have no order of their own, so the list keeps
    // its column order rather than a ranking that would push whatever a walk
    // adds to the end. See MOLE-494.
    search->setQueryLine(QStringLiteral("2026"));
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("faktura-2026.png") });
    QVERIFY(!search->results()->isRanked());
    QCOMPARE(search->results()->sortColumn(), QStringLiteral("name"));
}

void TestTextSearch::theNameKeyAsksTheNameAlone()
{
    addVolume(QStringLiteral("mem:///shots"),
        { { QStringLiteral("faktura-2026.png"), QString() }, { QStringLiteral("scan.png"), QStringLiteral("Faktura nr 7") } },
        true);
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("name:faktura"));
    QVERIFY(search->namesOnly());
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("faktura-2026.png") });

    // The line says it the way it was asked, and the form's switch says it too.
    search->setExtension(QStringLiteral("png"));
    QVERIFY2(search->queryLine().startsWith(QStringLiteral("name:faktura")), qPrintable(search->queryLine()));
    search->setNamesOnly(false);
    QVERIFY2(search->queryLine().startsWith(QStringLiteral("faktura")), qPrintable(search->queryLine()));
    QVERIFY(runToEnd(search));
    QCOMPARE(search->results()->rowCount(), 2);
}

void TestTextSearch::aWalkKeepsWhatTheIndexReadOffAnImage()
{
    // A folder holding an indexed one: the index answers for its part at once and
    // a walk over everything corrects it. The walk reads names, so a row the index
    // found by its transcript is not one it can confirm -- and it used to withdraw
    // every row it did not find itself.
    addVolume(QStringLiteral("mem:///all/shots"),
        { { QStringLiteral("faktura-2026.png"), QString() }, { QStringLiteral("scan.png"), QStringLiteral("Faktura nr 7") } },
        true);
    m_mem->addFile(QStringLiteral("/all/shots/faktura-2026.png"), QByteArray("png"));
    m_mem->addFile(QStringLiteral("/all/shots/scan.png"), QByteArray("png"));
    m_mem->addFile(QStringLiteral("/all/plain/faktura-old.png"), QByteArray("png"));
    LiveSearchController* search = searchOver(QStringLiteral("mem:///all"));
    QVERIFY(search);
    search->setQueryLine(QStringLiteral("faktura"));
    QVERIFY(runToEnd(search));

    QStringList names = namesInOrder(search->results());
    names.sort();
    QCOMPARE(names,
        (QStringList { QStringLiteral("faktura-2026.png"), QStringLiteral("faktura-old.png"), QStringLiteral("scan.png") }));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("scan.png")), int(MatchedImageText));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("faktura-old.png")), int(MatchedName));
}

void TestTextSearch::theWordsCanAlsoBeLookedForInsideTheFiles()
{
    // One box for the words and a switch to look inside the files too, rather
    // than a second box. Over a folder the index covers, the index still answers
    // what it holds -- a name, the words on an image -- and a walk reads the
    // files for the rest. See MOLE-497.
    addVolume(QStringLiteral("mem:///shots"),
        { { QStringLiteral("faktura-2026.png"), QString() },
            { QStringLiteral("scan.png"), QStringLiteral("Faktura nr 7") } },
        true);
    m_mem->addFile(QStringLiteral("/shots/faktura-2026.png"), QByteArray("png"));
    m_mem->addFile(QStringLiteral("/shots/scan.png"), QByteArray("png"));
    m_mem->addFile(
        QStringLiteral("/shots/letter.txt"), QByteArray("Dear Mr Kowalski,\nhere is the faktura for May.\n"));
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);

    // Off: what the index holds, and nothing is opened.
    search->setQueryLine(QStringLiteral("faktura"));
    QVERIFY(!search->readsFileContents());
    QVERIFY(runToEnd(search));
    QStringList names = namesInOrder(search->results());
    names.sort();
    QCOMPARE(names, (QStringList { QStringLiteral("faktura-2026.png"), QStringLiteral("scan.png") }));

    // On: the letter as well, said to be found inside, with the line it is on.
    search->setSearchInside(true);
    QVERIFY(search->readsFileContents());
    QVERIFY2(search->queryLine().contains(QStringLiteral("inside:yes")), qPrintable(search->queryLine()));
    QVERIFY(runToEnd(search));
    names = namesInOrder(search->results());
    names.sort();
    QCOMPARE(names,
        (QStringList {
            QStringLiteral("faktura-2026.png"), QStringLiteral("letter.txt"), QStringLiteral("scan.png") }));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("faktura-2026.png")), int(MatchedName));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("scan.png")), int(MatchedImageText));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("letter.txt")), int(MatchedInside));
    QVERIFY2(matchLineOf(search->results(), QStringLiteral("letter.txt")).contains(QStringLiteral("faktura")),
        qPrintable(matchLineOf(search->results(), QStringLiteral("letter.txt"))));
    QCOMPARE(search->results()->sourceCount(MatchedInside), 1);

    // The line says it and reads it back.
    search->setQueryLine(QStringLiteral("faktura"));
    QVERIFY(!search->searchInside());
    search->setQueryLine(QStringLiteral("faktura inside:yes"));
    QVERIFY(search->searchInside());

    // A name pattern is about the name, and everywhere indexed is never walked:
    // neither reads a file, switch or not.
    search->setNamesOnly(true);
    QVERIFY(!search->readsFileContents());
    search->setNamesOnly(false);
    search->setEverywhere(true);
    QVERIFY(!search->readsFileContents());
}

void TestTextSearch::plainWordsAddImagesThatLookLikeThemLast()
{
    addDescribed(QStringLiteral("mem:///shots"),
        { { QStringLiteral("pies.jpg"), at(1.5), QStringLiteral("m1") }, // named, and nothing like it
            { QStringLiteral("beach.jpg"), at(0.2), QStringLiteral("m1") }, // cos 0.98
            { QStringLiteral("far.jpg"), at(1.5), QStringLiteral("m1") } }); // cos 0.07
    LiveSearchController* search = searchOver(QStringLiteral("mem:///shots"));
    QVERIFY(search);
    standInModel(search);
    search->setQueryLine(QStringLiteral("pies"));
    QVERIFY(runToEnd(search));

    QCOMPARE(namesInOrder(search->results()), (QStringList { QStringLiteral("pies.jpg"), QStringLiteral("beach.jpg") }));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("pies.jpg")), int(MatchedName));
    QCOMPARE(sourcesOf(search->results(), QStringLiteral("beach.jpg")), int(MatchedLooksLike));
    // No "nothing looked like that" for plain words: they asked for names too.
    QVERIFY2(!search->statusText().contains(QStringLiteral("Nothing looked")), qPrintable(search->statusText()));

    search->results()->setHiddenSources(MatchedLooksLike);
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("pies.jpg") });

    // A name asked for alone compares nothing with pictures.
    search->setQueryLine(QStringLiteral("name:pies"));
    QVERIFY(runToEnd(search));
    QCOMPARE(namesInOrder(search->results()), QStringList { QStringLiteral("pies.jpg") });
}

#include "tst_TextSearch.moc"
