#include "support/FaultyFileSystem.h"
#include "support/MoleTestMain.h"
#include "support/TestSupport.h"
#include "ui/PastePlan.h"
#include "ui/models/BrowserPaneController.h"

#include "core/events/EventBus.h"
#include "core/index/IndexDatabase.h"
#include "core/tasks/TaskManager.h"
#include "core/vfs/VfsManager.h"
#include "core/vfs/backends/LocalFileSystem.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

using namespace mole;
using namespace mole::test;

namespace {

/// A picture with something in it, so a decode that came back empty shows.
QImage picture()
{
    QImage image(12, 8, QImage::Format_ARGB32);
    image.fill(QColor(200, 40, 40));
    image.setPixelColor(3, 2, QColor(10, 220, 30));
    return image;
}

QByteArray encoded(const char* format)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    picture().save(&buffer, format);
    return bytes;
}

QByteArray contentsOf(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

/// What Ctrl+V does with what is on the clipboard, and what a pane then does
/// with the answer.
///
/// The first half is a plain function of a QMimeData, built here by hand, so none
/// of it needs a clipboard -- the same seam ADR-0040 put under a drag. The second
/// is a pane on a real folder. See MOLE-553.
class TestPaste : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    // --- the plan ---
    void aListOfLocalFilesIsThoseFiles();
    void anAddressThatIsNotAFileIsLeftOutAndCounted();
    void aCutInAnotherApplicationIsPlannedAsTheSameCopy();
    void textNamingThingsThatExistIsThoseThings();
    void oneLineThatIsNotAPathMakesItText();
    void theRootOfTheDiskIsNeverWhatWasMeant();
    void encodedPicturesAreKeptByteForByte_data();
    void encodedPicturesAreKeptByteForByte();
    void aPictureWithNoBytesOfItsOwnBecomesPng();
    void aListOfNothingLocalFallsToWhatElseIsOffered();
    void aNameAlreadyTakenIsCountedUp();
    void anEmptyClipboardPlansNothing();
    void whatIsOfferedIsAnsweredFromTheFormatsAlone();

    // --- the pane ---
    void aPastedPictureArrivesWholeAndLeavesNoStaging();
    void aStagedPictureOutlivesThePaneThatPastedIt();
    void aRefusedPasteLeavesNoStagingEither();
    void twoPicturesInOneSecondAreTwoFiles();
    void pastedFilesArriveAndTheOriginalsStay();
    void theCursorGoesToWhatWasPasted();
    void aNameThatIsTakenAsksRatherThanWrites();
    void theAnswerToThatQuestionIsStillAPaste();
    void aFileAlreadyHereIsSaidRatherThanIgnored();
    void aClipboardOfAddressesIsRefusedOutLoud();
    void aReadOnlyFolderTakesNothing();

private:
    PastePlan plan(const QMimeData& mime, const QStringList& taken = {}) const;
    /// A pane on `m_here`, listed, and refreshed by the bus as its tab would.
    BrowserPaneController* pane(bool writable = true);
    /// What is in the folder being pasted into.
    QStringList here() const
    {
        return QDir(m_here->path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    }
    QStringList staged() const
    {
        return QDir(m_staging->path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    }
    static QMimeData* filesOf(const QStringList& paths);

    /// 14:03:22 on the day the ticket was written.
    const QDateTime m_now { QDate(2026, 12, 21), QTime(14, 3, 22) };

    std::unique_ptr<QObject> m_panes;
    std::unique_ptr<TempTree> m_here;
    std::unique_ptr<TempTree> m_elsewhere;
    std::unique_ptr<QTemporaryDir> m_staging;
    /// Holds the index, which a pane is not given its services without.
    std::unique_ptr<QTemporaryDir> m_own;
    std::unique_ptr<IndexDatabase> m_index;
    VfsManager* m_vfs = nullptr;
    TaskManager* m_tasks = nullptr;
    EventBus* m_events = nullptr;
    PluginServices m_services;
    std::unique_ptr<QSignalSpy> m_said;
};

void TestPaste::init()
{
    m_here = std::make_unique<TempTree>();
    m_elsewhere = std::make_unique<TempTree>();
    // A staging directory of this test's own, so "nothing left behind" is a
    // question about this paste and not about every suite running beside it.
    m_staging = std::make_unique<QTemporaryDir>();
    qputenv("MOLE_STAGING_DIR", m_staging->path().toLocal8Bit());

    m_own = std::make_unique<QTemporaryDir>();
    m_vfs = new VfsManager(this);
    m_tasks = new TaskManager(this);
    m_events = new EventBus(this);
    m_services = {};
    m_services.vfs = m_vfs;
    m_services.tasks = m_tasks;
    m_services.events = m_events;
    m_index = std::make_unique<IndexDatabase>(m_own->filePath(QStringLiteral("i.sqlite")));
    QVERIFY(m_index->open().ok());
    m_services.index = m_index.get();
    m_panes = std::make_unique<QObject>();
    m_said = std::make_unique<QSignalSpy>(m_events, &EventBus::notificationPosted);
}

void TestPaste::cleanup()
{
    m_said.reset();
    m_panes.reset();
    delete m_tasks;
    delete m_vfs;
    delete m_events;
    m_tasks = nullptr;
    m_vfs = nullptr;
    m_events = nullptr;
    m_index.reset();
    m_own.reset();
    qunsetenv("MOLE_STAGING_DIR");
    m_staging.reset();
    m_elsewhere.reset();
    m_here.reset();
}

PastePlan TestPaste::plan(const QMimeData& mime, const QStringList& taken) const
{
    return pastePlan(mime, m_now, [&taken](const QString& name) { return taken.contains(name); });
}

BrowserPaneController* TestPaste::pane(bool writable)
{
    Mount mount;
    mount.id = QStringLiteral("disk");
    mount.displayName = QStringLiteral("disk");
    mount.root = VfsUri::fromLocalPath(m_here->path());
    FileSystemPtr fs = std::make_shared<LocalFileSystem>();
    if (!writable) {
        auto declared = std::make_shared<FaultyFileSystem>(fs);
        declared->readOnly();
        fs = declared;
    }
    mount.fileSystem = std::move(fs);
    m_vfs->addMount(mount);

    auto* made = new BrowserPaneController(m_services, m_panes.get());
    // What the tab holding a pane does when a folder changes.
    connect(m_events, &EventBus::directoryChanged, made, [made](const VfsUri& folder) {
        if (made->currentUri() == folder.toString())
            made->refresh();
    });
    made->navigateTo(mount.root.toString());
    return waitFor([made] { return !made->isLoading(); }) ? made : nullptr;
}

QMimeData* TestPaste::filesOf(const QStringList& paths)
{
    auto* mime = new QMimeData;
    QList<QUrl> urls;
    for (const QString& path : paths)
        urls.append(QUrl::fromLocalFile(path));
    mime->setUrls(urls);
    return mime;
}

// ---- the plan ---------------------------------------------------------------

void TestPaste::aListOfLocalFilesIsThoseFiles()
{
    QMimeData mime;
    mime.setUrls(
        { QUrl(QStringLiteral("file:///data/a%20b.txt")), QUrl(QStringLiteral("file:///data/c#d")) });
    const PastePlan planned = plan(mime);
    QCOMPARE(planned.kind, PastePlan::Kind::Files);
    QCOMPARE(planned.leftOut, 0);
    QCOMPARE(planned.urls.size(), 2);
    QCOMPARE(QUrl(planned.urls.first()).toLocalFile(), QStringLiteral("/data/a b.txt"));
}

void TestPaste::anAddressThatIsNotAFileIsLeftOutAndCounted()
{
    QMimeData mime;
    mime.setUrls(
        { QUrl(QStringLiteral("file:///data/a.txt")), QUrl(QStringLiteral("https://example.invalid/cat.png")),
            QUrl(QStringLiteral("file:///data/b.txt")) });
    const PastePlan planned = plan(mime);
    QCOMPARE(planned.kind, PastePlan::Kind::Files);
    QCOMPARE(planned.urls,
        QStringList({ QStringLiteral("file:///data/a.txt"), QStringLiteral("file:///data/b.txt") }));
    QCOMPARE(planned.leftOut, 1);
}

void TestPaste::aCutInAnotherApplicationIsPlannedAsTheSameCopy()
{
    // Both desktops say "cut" beside the list, in a format of their own. Mole does
    // not delete another application's file because of how it got onto the
    // clipboard, so neither is read. See ADR-0040.
    QMimeData gnome;
    gnome.setUrls({ QUrl(QStringLiteral("file:///data/a.txt")) });
    gnome.setData(QStringLiteral("x-special/gnome-copied-files"), "cut\nfile:///data/a.txt");
    QMimeData kde;
    kde.setUrls({ QUrl(QStringLiteral("file:///data/a.txt")) });
    kde.setData(QStringLiteral("application/x-kde-cutselection"), "1");
    QMimeData copied;
    copied.setUrls({ QUrl(QStringLiteral("file:///data/a.txt")) });

    for (const QMimeData* mime : { &gnome, &kde }) {
        QCOMPARE(plan(*mime).kind, PastePlan::Kind::Files);
        QCOMPARE(plan(*mime).urls, plan(copied).urls);
    }
}

void TestPaste::textNamingThingsThatExistIsThoseThings()
{
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("one two.txt"), "1"));
    QVERIFY(m_elsewhere->makeDirs(QStringLiteral("folder")));
    const QString file = m_elsewhere->absolute(QStringLiteral("one two.txt"));
    const QString folder = m_elsewhere->absolute(QStringLiteral("folder"));

    QMimeData mime;
    // A path, a blank line, an address, and the ending a Windows editor writes.
    mime.setText(
        file + QStringLiteral("\r\n\n") + QUrl::fromLocalFile(folder).toString() + QLatin1Char('\n'));
    const PastePlan planned = plan(mime);
    QCOMPARE(planned.kind, PastePlan::Kind::Files);
    QCOMPARE(planned.urls.size(), 2);
    QCOMPARE(QUrl(planned.urls.at(0)).toLocalFile(), file);
    QCOMPARE(QUrl(planned.urls.at(1)).toLocalFile(), folder);
}

void TestPaste::oneLineThatIsNotAPathMakesItText()
{
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("one.txt"), "1"));
    const QString file = m_elsewhere->absolute(QStringLiteral("one.txt"));

    for (const QString& other : { QStringLiteral("and a sentence"), file + QStringLiteral(".gone"),
             QStringLiteral("relative/path.txt") }) {
        QMimeData mime;
        const QString text = file + QLatin1Char('\n') + other + QStringLiteral(" zażółć");
        mime.setText(text);
        const PastePlan planned = plan(mime);
        QCOMPARE(planned.kind, PastePlan::Kind::Text);
        QVERIFY(planned.urls.isEmpty());
        QCOMPARE(planned.name, QStringLiteral("Pasted text 2026-12-21 14-03-22.txt"));
        QCOMPARE(planned.bytes, text.toUtf8());
    }
}

void TestPaste::theRootOfTheDiskIsNeverWhatWasMeant()
{
    // "/" is an absolute path of something that exists, and a slash on the
    // clipboard must not copy the whole machine into a folder.
    QMimeData mime;
    mime.setText(QStringLiteral("/\n"));
    QCOMPARE(plan(mime).kind, PastePlan::Kind::Text);
}

void TestPaste::encodedPicturesAreKeptByteForByte_data()
{
    QTest::addColumn<QStringList>("formats");
    QTest::addColumn<QByteArray>("kept");
    QTest::addColumn<QString>("extension");
    QTest::newRow("png") << QStringList { QStringLiteral("image/png") } << QByteArray("png bytes")
                         << QStringLiteral("png");
    QTest::newRow("jpeg") << QStringList { QStringLiteral("image/jpeg") } << QByteArray("jpeg bytes")
                          << QStringLiteral("jpg");
    QTest::newRow("webp") << QStringList { QStringLiteral("image/webp") } << QByteArray("webp bytes")
                          << QStringLiteral("webp");
    // An application that offers several has converted all but one, and a png of a
    // jpeg has lost nothing the jpeg had.
    QTest::newRow("several") << QStringList { QStringLiteral("image/jpeg"), QStringLiteral("image/png") }
                             << QByteArray("png bytes") << QStringLiteral("png");
}

void TestPaste::encodedPicturesAreKeptByteForByte()
{
    QFETCH(QStringList, formats);
    QFETCH(QByteArray, kept);
    QFETCH(QString, extension);

    // Bytes that are no picture at all, which is what makes this about not
    // touching them: anything that decoded and encoded again would fail here.
    QMimeData mime;
    for (const QString& format : formats)
        mime.setData(format, format.section(QLatin1Char('/'), 1).toUtf8() + " bytes");
    // The text a browser puts beside a picture it copied is not what was copied.
    mime.setText(QStringLiteral("https://example.invalid/cat"));

    const PastePlan planned = plan(mime);
    QCOMPARE(planned.kind, PastePlan::Kind::Image);
    QCOMPARE(planned.bytes, kept);
    QCOMPARE(planned.name, QStringLiteral("Pasted image 2026-12-21 14-03-22.") + extension);
}

void TestPaste::aPictureWithNoBytesOfItsOwnBecomesPng()
{
    QMimeData decoded;
    decoded.setImageData(picture());
    QMimeData bitmap;
    bitmap.setData(QStringLiteral("image/bmp"), encoded("BMP"));

    for (const QMimeData* mime : { &decoded, &bitmap }) {
        const PastePlan planned = plan(*mime);
        QCOMPARE(planned.kind, PastePlan::Kind::Image);
        QCOMPARE(planned.name, QStringLiteral("Pasted image 2026-12-21 14-03-22.png"));
        QImage back;
        QVERIFY(back.loadFromData(planned.bytes, "PNG"));
        QCOMPARE(back.convertToFormat(QImage::Format_ARGB32).pixelColor(3, 2), QColor(10, 220, 30));
    }
}

void TestPaste::aListOfNothingLocalFallsToWhatElseIsOffered()
{
    // What some applications put there for a picture copied out of a page: its
    // address, and the picture.
    QMimeData mime;
    mime.setUrls({ QUrl(QStringLiteral("https://example.invalid/cat.png")) });
    mime.setData(QStringLiteral("image/png"), encoded("PNG"));
    QCOMPARE(plan(mime).kind, PastePlan::Kind::Image);

    // And with nothing beside it there is nothing to paste, and one to count.
    QMimeData alone;
    alone.setUrls({ QUrl(QStringLiteral("https://example.invalid/cat.png")) });
    QCOMPARE(plan(alone).kind, PastePlan::Kind::Nothing);
    QCOMPARE(plan(alone).leftOut, 1);
}

void TestPaste::aNameAlreadyTakenIsCountedUp()
{
    QMimeData mime;
    mime.setData(QStringLiteral("image/png"), encoded("PNG"));
    const QString first = QStringLiteral("Pasted image 2026-12-21 14-03-22.png");
    const QString second = QStringLiteral("Pasted image 2026-12-21 14-03-22 (2).png");
    QCOMPARE(plan(mime, { first }).name, second);
    QCOMPARE(plan(mime, { first, second }).name, QStringLiteral("Pasted image 2026-12-21 14-03-22 (3).png"));
}

void TestPaste::anEmptyClipboardPlansNothing()
{
    QMimeData mime;
    QCOMPARE(plan(mime).kind, PastePlan::Kind::Nothing);
    QMimeData blank;
    blank.setText(QString());
    QCOMPARE(plan(blank).kind, PastePlan::Kind::Nothing);
    // A format nothing here reads, and no other.
    QMimeData odd;
    odd.setData(QStringLiteral("application/x-something"), "1");
    QCOMPARE(plan(odd).kind, PastePlan::Kind::Nothing);
}

void TestPaste::whatIsOfferedIsAnsweredFromTheFormatsAlone()
{
    QMimeData mime;
    QVERIFY(!clipboardOffersAPaste(mime));
    mime.setData(QStringLiteral("application/x-something"), "1");
    QVERIFY(!clipboardOffersAPaste(mime));

    QMimeData files;
    files.setUrls({ QUrl(QStringLiteral("file:///data/a.txt")) });
    QVERIFY(clipboardOffersAPaste(files));
    QMimeData text;
    text.setText(QStringLiteral("hello"));
    QVERIFY(clipboardOffersAPaste(text));
    QMimeData png;
    png.setData(QStringLiteral("image/png"), "1");
    QVERIFY(clipboardOffersAPaste(png));
    QMimeData decoded;
    decoded.setImageData(picture());
    QVERIFY(clipboardOffersAPaste(decoded));
}

// ---- the pane ---------------------------------------------------------------

void TestPaste::aPastedPictureArrivesWholeAndLeavesNoStaging()
{
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QMimeData mime;
    const QByteArray bytes = encoded("PNG");
    mime.setData(QStringLiteral("image/png"), bytes);

    into->pasteHere(mime);
    QVERIFY(waitFor([this] { return m_said->count() == 1; }));

    QCOMPARE(here().size(), 1);
    const QString name = here().constFirst();
    QVERIFY2(name.startsWith(QLatin1String("Pasted image ")) && name.endsWith(QLatin1String(".png")),
        qPrintable(name));
    QCOMPARE(contentsOf(m_here->absolute(name)), bytes);
    QCOMPARE(staged(), QStringList());
    QCOMPARE(m_said->first().at(1).toString(), QStringLiteral("Pasted image as %1").arg(name));
    QVERIFY(waitFor([into, &name] { return into->currentName() == name; }));
}

void TestPaste::aStagedPictureOutlivesThePaneThatPastedIt()
{
    // Pasted, and the tab closed before the copy ran. The scratch copy belongs to
    // the copy: with the pane holding it, closing the tab took the picture away
    // from under a transfer that had not read it yet.
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QMimeData mime;
    const QByteArray bytes = encoded("PNG");
    mime.setData(QStringLiteral("image/png"), bytes);

    into->pasteHere(mime);
    delete into;

    QVERIFY(waitFor([this] { return here().size() == 1 && staged().isEmpty(); }));
    QCOMPARE(contentsOf(m_here->absolute(here().constFirst())), bytes);
}

void TestPaste::aRefusedPasteLeavesNoStagingEither()
{
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QSignalSpy failed(into, &BrowserPaneController::operationFailed);
    // Gone between the listing and the paste, so the copy itself is what fails.
    QVERIFY(QDir(m_here->path()).removeRecursively());

    QMimeData mime;
    mime.setText(QStringLiteral("some words"));
    into->pasteHere(mime);

    QVERIFY(waitFor([&failed] { return failed.count() > 0; }));
    QVERIFY(waitFor([this] { return staged().isEmpty(); }));
    QCOMPARE(m_said->count(), 0);
}

void TestPaste::twoPicturesInOneSecondAreTwoFiles()
{
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QMimeData mime;
    mime.setData(QStringLiteral("image/png"), encoded("PNG"));

    // Both before the first has landed, so the folder on the screen still says
    // neither name is taken -- and a made-up name never asks about a collision.
    into->pasteHere(mime);
    into->pasteHere(mime);
    QVERIFY(waitFor([this] { return m_said->count() == 2; }));
    QCOMPARE(here().size(), 2);
}

void TestPaste::pastedFilesArriveAndTheOriginalsStay()
{
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("one.txt"), "1"));
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("two.txt"), "22"));
    BrowserPaneController* into = pane();
    QVERIFY(into);

    std::unique_ptr<QMimeData> mime(filesOf({ m_elsewhere->absolute(QStringLiteral("one.txt")),
        m_elsewhere->absolute(QStringLiteral("two.txt")) }));
    mime->setUrls(mime->urls() << QUrl(QStringLiteral("https://example.invalid/")));
    mime->setData(QStringLiteral("x-special/gnome-copied-files"), "cut\nfile:///whatever");
    into->pasteHere(*mime);

    QVERIFY(waitFor([this] { return m_said->count() == 1; }));
    QCOMPARE(here(), QStringList({ QStringLiteral("one.txt"), QStringLiteral("two.txt") }));
    QCOMPARE(m_said->first().at(1).toString(), QStringLiteral("Pasted 2 files; 1 was not a local file"));
    QVERIFY(QFile::exists(m_elsewhere->absolute(QStringLiteral("one.txt"))));
    QVERIFY(QFile::exists(m_elsewhere->absolute(QStringLiteral("two.txt"))));
}

void TestPaste::theCursorGoesToWhatWasPasted()
{
    QVERIFY(m_here->writeFile(QStringLiteral("a.txt"), "a"));
    QVERIFY(m_here->writeFile(QStringLiteral("z.txt"), "z"));
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("m.txt"), "m"));
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("k.txt"), "k"));
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QCOMPARE(into->currentName(), QStringLiteral("a.txt"));

    std::unique_ptr<QMimeData> mime(filesOf(
        { m_elsewhere->absolute(QStringLiteral("m.txt")), m_elsewhere->absolute(QStringLiteral("k.txt")) }));
    into->pasteHere(*mime);
    // The first of what was on the clipboard, wherever it sorts.
    QVERIFY(waitFor([into] { return into->currentName() == QLatin1String("m.txt"); }));
}

void TestPaste::aNameThatIsTakenAsksRatherThanWrites()
{
    QVERIFY(m_here->writeFile(QStringLiteral("report.txt"), "mine"));
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("report.txt"), "theirs"));
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QSignalSpy asked(into, &BrowserPaneController::pasteNeedsAnswer);
    const int queued = m_tasks->tasks().size();

    std::unique_ptr<QMimeData> mime(filesOf({ m_elsewhere->absolute(QStringLiteral("report.txt")) }));
    into->pasteHere(*mime);

    QCOMPARE(asked.count(), 1);
    QCOMPARE(asked.first().at(1).toMap().value(QStringLiteral("collisions")).toStringList(),
        QStringList { QStringLiteral("report.txt") });
    QCOMPARE(m_tasks->tasks().size(), queued);
    QCOMPARE(contentsOf(m_here->absolute(QStringLiteral("report.txt"))), QByteArray("mine"));
}

void TestPaste::theAnswerToThatQuestionIsStillAPaste()
{
    QVERIFY(m_here->writeFile(QStringLiteral("report.txt"), "mine"));
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("report.txt"), "theirs"));
    QVERIFY(m_elsewhere->writeFile(QStringLiteral("notes.txt"), "new"));
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QSignalSpy asked(into, &BrowserPaneController::pasteNeedsAnswer);

    std::unique_ptr<QMimeData> mime(filesOf({ m_elsewhere->absolute(QStringLiteral("report.txt")),
        m_elsewhere->absolute(QStringLiteral("notes.txt")) }));
    into->pasteHere(*mime);
    QCOMPARE(asked.count(), 1);
    // What the dialog does with the addresses it was handed.
    into->dropHere(asked.first().at(0).toStringList(), QStringLiteral("skip"));

    QVERIFY(waitFor([this] { return m_said->count() == 1; }));
    QCOMPARE(m_said->first().at(1).toString(), QStringLiteral("Pasted 1 file; 1 was skipped"));
    QCOMPARE(contentsOf(m_here->absolute(QStringLiteral("report.txt"))), QByteArray("mine"));
}

void TestPaste::aFileAlreadyHereIsSaidRatherThanIgnored()
{
    // A drop on the folder a file came from says nothing, because nothing was
    // asked for. A key was pressed here, and a key that does nothing reads as
    // broken.
    QVERIFY(m_here->writeFile(QStringLiteral("a.txt"), "a"));
    BrowserPaneController* into = pane();
    QVERIFY(into);
    std::unique_ptr<QMimeData> mime(filesOf({ m_here->absolute(QStringLiteral("a.txt")) }));
    into->pasteHere(*mime);
    QCOMPARE(m_said->count(), 1);
    QCOMPARE(m_said->first().at(1).toString(), QStringLiteral("Nothing pasted; 1 was already here"));
    QCOMPARE(here(), QStringList { QStringLiteral("a.txt") });
}

void TestPaste::aClipboardOfAddressesIsRefusedOutLoud()
{
    BrowserPaneController* into = pane();
    QVERIFY(into);
    QSignalSpy failed(into, &BrowserPaneController::operationFailed);
    QMimeData mime;
    mime.setUrls({ QUrl(QStringLiteral("https://example.invalid/cat.png")) });
    into->pasteHere(mime);
    QCOMPARE(failed.count(), 1);
    QCOMPARE(here(), QStringList());
}

void TestPaste::aReadOnlyFolderTakesNothing()
{
    BrowserPaneController* into = pane(false);
    QVERIFY(into);
    QSignalSpy failed(into, &BrowserPaneController::operationFailed);
    const int queued = m_tasks->tasks().size();
    QMimeData mime;
    mime.setText(QStringLiteral("some words"));
    into->pasteHere(mime);
    QCOMPARE(failed.count(), 1);
    QVERIFY(failed.first().first().toString().contains(QStringLiteral("read-only")));
    QCOMPARE(m_tasks->tasks().size(), queued);
    QCOMPARE(staged(), QStringList());
}

MOLE_TEST_MAIN_GUI(TestPaste)
#include "tst_Paste.moc"
