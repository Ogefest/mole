#include "plugins/archive/ArchiveFileSystem.h"
#include "plugins/archive/CompressTask.h"
#include "support/FaultyFileSystem.h"
#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "core/tasks/TaskManager.h"
#include "core/vfs/DirectoryWalker.h"
#include "core/vfs/backends/LocalFileSystem.h"
#include "core/vfs/backends/MemoryFileSystem.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <archive.h>
#include <archive_entry.h>
#include <chrono>
#include <filesystem>

using namespace mole;
using namespace mole::test;

/// Writing an archive, checked by reading it back with the backend that browses
/// them -- so the writer and the reader hold each other to account rather than the
/// writer being checked against its own idea of what it wrote.
class TestCompressTask : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void packsFilesAndFoldersThatComeBackOut_data();
    void packsFilesAndFoldersThatComeBackOut();
    void refusesToOverwriteAnArchiveThatExists();
    void cancellingLeavesNoHalfWrittenArchive();
    void anUnreadableFileIsRecordedRatherThanFatal();
    void namesAndSuffixesMatchTheFormats();
    void changingTheFormatKeepsTheNameThatWasTyped();
    void aPasswordEncryptsTheContents();
    void aPasswordOnAFormatThatCannotCarryOneIsRefused();
    void aBareXzHoldsOneFileAndSaysSoOtherwise();
    void sevenZipCannotCarryAPasswordAndSaysSo();
    void theOriginalsGoOnlyWhenAskedAndOnlyAfterTheArchiveIsWritten();
    void theOriginalsAreKeptWhenAnythingCouldNotBeRead();
    void theOriginalsAreKeptWhenAFolderCouldNotBeListed();
    void aTargetThatCouldNotBeAskedAboutIsNotReplaced();
    void aLinkIsPackedAsALink();
    void aLinkWhoseTargetCannotBeReadKeepsTheOriginals();
    void aReadThatStopsShortRefusesTheArchiveRatherThanPaddingIt();
    void aSourceLongerThanTheListingSaidIsRefusedRatherThanTruncated();
    void aReadThatFailsMidEntryRefusesTheArchive();
    void theSourceHoldingTheArchiveIsNeverDeleted();
    void anArchiveWrittenIntoTheTreeItIsArchivingDoesNotIncludeItself();
    void eachEntryKeepsItsModificationTimeAndMode_data();
    void eachEntryKeepsItsModificationTimeAndMode();
    void aDriveThatGivesNoTimeIsPackedAsNowNotAsZero();
    void hiddenFilesInsideAPackedFolderGoIn_data();
    void hiddenFilesInsideAPackedFolderGoIn();
    void aFileTheDriveMarksHiddenGoesInToo();

private:
    struct Header
    {
        qint64 mtime = 0;
        bool mtimeSet = false;
        int mode = 0;
    };
    /// Every entry's header, read straight out of the archive with libarchive.
    QHash<QString, Header> headersOf(const QString& archiveName);

    /// Runs a compression to completion and returns the task.
    CompressTask* pack(const QStringList& relativeSources, const QString& archiveName,
        CompressTask::Format format = CompressTask::Format::Zip);
    /// Every path inside an archive, read back through the archive backend.
    QStringList contentsOf(const QString& archiveName);

    std::unique_ptr<TempTree> m_tree;
    std::unique_ptr<TaskManager> m_tasks;
    FileSystemPtr m_fs;
};

void TestCompressTask::init()
{
    m_tree = std::make_unique<TempTree>();
    QVERIFY(m_tree->isValid());
    QVERIFY(m_tree->writeFile(QStringLiteral("notes.txt"), QByteArray("plain notes")));
    QVERIFY(m_tree->makeDirs(QStringLiteral("reports/deeper")));
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/q1.txt"), QByteArray("first quarter")));
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/deeper/q2.txt"), QByteArray("second quarter")));

    m_tasks = std::make_unique<TaskManager>();
    m_fs = std::make_shared<LocalFileSystem>();
}

void TestCompressTask::cleanup()
{
    m_tasks.reset();
    m_tree.reset();
}

void TestCompressTask::anArchiveWrittenIntoTheTreeItIsArchivingDoesNotIncludeItself()
{
    // The archive is being written into the folder it is packing, so the folder
    // grows a file while it is being read. Including it would mean packing a
    // file that is still being written -- and, on a format that can be appended
    // to, packing what it has just packed.
    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    request.target = m_tree->rootUri().child(QStringLiteral("reports/self.zip"));

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);

    const QStringList inside = contentsOf(QStringLiteral("reports/self.zip"));
    for (const QString& entry : inside) {
        QVERIFY2(!entry.endsWith(QLatin1String("self.zip")),
            qPrintable(QStringLiteral("the archive packed itself: %1").arg(entry)));
    }
    QVERIFY2(!inside.isEmpty(), "and it packed everything else");
}

CompressTask* TestCompressTask::pack(
    const QStringList& relativeSources, const QString& archiveName, CompressTask::Format format)
{
    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.format = format;
    for (const QString& relative : relativeSources)
        request.sources.append(m_tree->rootUri().child(relative));
    request.target = m_tree->rootUri().child(archiveName);

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    if (!waitForTask(task, 30000))
        return nullptr;
    return task;
}

QStringList TestCompressTask::contentsOf(const QString& archiveName)
{
    const QString path = QDir(m_tree->path()).filePath(archiveName);
    auto archive = std::make_shared<ArchiveFileSystem>(path);

    QStringList paths;
    DirectoryWalker walker(archive);
    walker.walk(VfsUri::fromString(QStringLiteral("archive:///")), CancelToken {},
        [&paths](const FileEntry& entry, int) {
            paths.append(entry.uri.path());
            return DirectoryWalker::Action::Continue;
        });
    paths.sort();
    return paths;
}

QHash<QString, TestCompressTask::Header> TestCompressTask::headersOf(const QString& archiveName)
{
    QHash<QString, Header> headers;
    archive* reader = archive_read_new();
    archive_read_support_format_all(reader);
    archive_read_support_filter_all(reader);
    const QByteArray path = QFile::encodeName(QDir(m_tree->path()).filePath(archiveName));
    if (archive_read_open_filename(reader, path.constData(), 64 * 1024) != ARCHIVE_OK) {
        archive_read_free(reader);
        return headers;
    }
    archive_entry* entry = nullptr;
    while (archive_read_next_header(reader, &entry) == ARCHIVE_OK) {
        Header header;
        header.mtimeSet = archive_entry_mtime_is_set(entry) != 0;
        header.mtime = static_cast<qint64>(archive_entry_mtime(entry));
        header.mode = static_cast<int>(archive_entry_perm(entry));
        headers.insert(QString::fromUtf8(archive_entry_pathname(entry)), header);
        archive_read_data_skip(reader);
    }
    archive_read_free(reader);
    return headers;
}

void TestCompressTask::eachEntryKeepsItsModificationTimeAndMode_data()
{
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");
    // The slack each format's time field allows: zip's DOS date counts in two
    // seconds, tar's in one.
    QTest::addColumn<int>("slack");

    QTest::newRow("zip") << int(CompressTask::Format::Zip) << "dated.zip" << 2;
    QTest::newRow("tar.gz") << int(CompressTask::Format::TarGz) << "dated.tar.gz" << 0;
    QTest::newRow("tar.xz") << int(CompressTask::Format::TarXz) << "dated.tar.xz" << 0;
}

void TestCompressTask::eachEntryKeepsItsModificationTimeAndMode()
{
    QFETCH(int, format);
    QFETCH(QString, name);
    QFETCH(int, slack);

    // Years ago and on an odd second, so neither "now" nor a value rounded to
    // zip's two seconds could pass for it by accident.
    const QDateTime fileTime = QDateTime::fromSecsSinceEpoch(1'500'000'001);
    const QDateTime folderTime = QDateTime::fromSecsSinceEpoch(1'400'000'003);
    QVERIFY(m_tree->writeFile(QStringLiteral("reports/run.sh"), QByteArray("#!/bin/sh\necho hi\n")));
    const QString script = QDir(m_tree->path()).filePath(QStringLiteral("reports/run.sh"));
    QVERIFY(QFile::setPermissions(script,
        QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup | QFile::ExeGroup
            | QFile::ReadOther | QFile::ExeOther));

    // Through std::filesystem rather than QFile, which cannot open a folder to
    // set its time.
    const auto setTime = [&](const QString& relative, const QDateTime& when) {
        const std::filesystem::path path = QDir(m_tree->path()).filePath(relative).toStdString();
        const auto sys = std::chrono::system_clock::time_point(std::chrono::seconds(when.toSecsSinceEpoch()));
        std::error_code failed;
        std::filesystem::last_write_time(path, std::chrono::file_clock::from_sys(sys), failed);
        return !failed;
    };
    QVERIFY(setTime(QStringLiteral("notes.txt"), fileTime));
    QVERIFY(setTime(QStringLiteral("reports/run.sh"), fileTime));
    // Last, because writing a file into a folder moves the folder's time.
    QVERIFY(setTime(QStringLiteral("reports"), folderTime));

    CompressTask* task = pack({ QStringLiteral("notes.txt"), QStringLiteral("reports") }, name,
        static_cast<CompressTask::Format>(format));
    QVERIFY(task);
    QCOMPARE(task->state(), Task::State::Succeeded);

    const QHash<QString, Header> headers = headersOf(name);
    const auto timeOf = [&](const QString& path) -> qint64 {
        const auto found = headers.constFind(path);
        return found == headers.cend() ? -1 : found->mtime;
    };
    const QString inside = QStringList(headers.keys()).join(QLatin1Char(' '));
    QVERIFY2(headers.contains(QStringLiteral("notes.txt")), qPrintable(inside));
    QVERIFY2(headers.contains(QStringLiteral("reports/")), qPrintable(inside));
    QVERIFY2(headers.contains(QStringLiteral("reports/run.sh")), qPrintable(inside));

    QVERIFY2(qAbs(timeOf(QStringLiteral("notes.txt")) - fileTime.toSecsSinceEpoch()) <= slack,
        qPrintable(QStringLiteral("notes.txt is dated %1")
                       .arg(QDateTime::fromSecsSinceEpoch(timeOf(QStringLiteral("notes.txt")))
                                .toString(Qt::ISODate))));
    QVERIFY(qAbs(timeOf(QStringLiteral("reports/run.sh")) - fileTime.toSecsSinceEpoch()) <= slack);
    QVERIFY2(qAbs(timeOf(QStringLiteral("reports/")) - folderTime.toSecsSinceEpoch()) <= slack,
        "a folder comes back dated when it was, not when it was unpacked");

    // The executable bit survives, and an ordinary file is not made executable.
    QCOMPARE(headers.value(QStringLiteral("reports/run.sh")).mode, 0755);
    QCOMPARE(headers.value(QStringLiteral("notes.txt")).mode & 0111, 0);
}

void TestCompressTask::aDriveThatGivesNoTimeIsPackedAsNowNotAsZero()
{
    // A drive with no times and no modes: the header still needs both, and zero
    // is the one wrong answer that looks like data -- 1980 in a zip, 1970 in a tar.
    auto silent = std::make_shared<FaultyFileSystem>(m_fs);
    silent->listingGivesNoTimesOrModes();

    CompressTask::Request request;
    request.sourceFileSystem = silent;
    request.targetFileSystem = m_fs;
    request.format = CompressTask::Format::TarGz;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    request.target = m_tree->rootUri().child(QStringLiteral("undated.tar.gz"));

    const qint64 before = QDateTime::currentSecsSinceEpoch();
    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);
    const qint64 after = QDateTime::currentSecsSinceEpoch();

    const QHash<QString, Header> headers = headersOf(QStringLiteral("undated.tar.gz"));
    QVERIFY(!headers.isEmpty());
    for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
        QVERIFY2(it->mtime >= before && it->mtime <= after,
            qPrintable(QStringLiteral("%1 is dated %2")
                           .arg(it.key(), QDateTime::fromSecsSinceEpoch(it->mtime).toString(Qt::ISODate))));
        // No mode from the drive keeps the one there always was.
        QCOMPARE(it->mode, it.key().endsWith(QLatin1Char('/')) ? 0755 : 0644);
    }
}

void TestCompressTask::hiddenFilesInsideAPackedFolderGoIn_data()
{
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");
    QTest::newRow("zip") << int(CompressTask::Format::Zip) << "project.zip";
    QTest::newRow("tar.gz") << int(CompressTask::Format::TarGz) << "project.tar.gz";
    QTest::newRow("tar.xz") << int(CompressTask::Format::TarXz) << "project.tar.xz";
}

void TestCompressTask::hiddenFilesInsideAPackedFolderGoIn()
{
    // **Packing a folder packs all of it.** A pane that hides dotfiles is a view
    // of the folder, not a statement about what an archive of it means, and an
    // archive of a project that quietly left out .env and .git is found out the
    // day somebody unpacks it somewhere else and the thing does not work. It held
    // only because the walker's default happened to include hidden entries --
    // nothing had decided it for this caller, and nothing tested it. See MOLE-439.
    QFETCH(int, format);
    QFETCH(QString, name);

    QVERIFY(m_tree->writeFile(QStringLiteral("project/.env"), QByteArray("SECRET=1")));
    QVERIFY(m_tree->writeFile(QStringLiteral("project/.git/HEAD"), QByteArray("ref: refs/heads/main")));
    QVERIFY(m_tree->writeFile(QStringLiteral("project/main.c"), QByteArray("int main() {}")));

    CompressTask* task = pack({ QStringLiteral("project") }, name, static_cast<CompressTask::Format>(format));
    QVERIFY(task);
    QCOMPARE(task->state(), Task::State::Succeeded);

    const QStringList inside = contentsOf(name);
    for (const QString& expected : { QStringLiteral("/project/.env"), QStringLiteral("/project/.git"),
             QStringLiteral("/project/.git/HEAD"), QStringLiteral("/project/main.c") }) {
        QVERIFY2(inside.contains(expected),
            qPrintable(
                QStringLiteral("%1 is not in the archive: %2").arg(expected, inside.join(QLatin1Char(' ')))));
    }
}

void TestCompressTask::aFileTheDriveMarksHiddenGoesInToo()
{
    // The same, for a file hidden by the drive's flag rather than by its name --
    // which is what a Windows volume's hidden attribute is, and what makes this
    // case about the flag and not about the leading dot.
    auto drive = std::make_shared<MemoryFileSystem>();
    drive->addFile(QStringLiteral("/project/desktop.ini"), QByteArray("[.ShellClassInfo]"));
    drive->addFile(QStringLiteral("/project/notes.txt"), QByteArray("visible"));
    drive->markHidden(QStringLiteral("/project/desktop.ini"));
    const Result<FileEntryList> listed
        = drive->list(VfsUri::fromString(QStringLiteral("mem:///project")), CancelToken {});
    QVERIFY(listed.ok());
    QVERIFY2(std::any_of(listed.value().cbegin(), listed.value().cend(),
                 [](const FileEntry& entry) {
                     return entry.name == QLatin1String("desktop.ini") && entry.isHidden;
                 }),
        "the fixture has to mark the file hidden, or this asks nothing");

    CompressTask::Request request;
    request.sourceFileSystem = drive;
    request.targetFileSystem = m_fs;
    request.sources.append(VfsUri::fromString(QStringLiteral("mem:///project")));
    request.target = m_tree->rootUri().child(QStringLiteral("flagged.zip"));
    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);

    const QStringList inside = contentsOf(QStringLiteral("flagged.zip"));
    QVERIFY2(
        inside.contains(QStringLiteral("/project/desktop.ini")), qPrintable(inside.join(QLatin1Char(' '))));
    QVERIFY2(
        inside.contains(QStringLiteral("/project/notes.txt")), qPrintable(inside.join(QLatin1Char(' '))));
}

void TestCompressTask::packsFilesAndFoldersThatComeBackOut_data()
{
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");

    // Every format offered, because "it works" for zip says nothing about the others.
    QTest::newRow("zip") << int(CompressTask::Format::Zip) << "bundle.zip";
    QTest::newRow("tar.gz") << int(CompressTask::Format::TarGz) << "bundle.tar.gz";
    QTest::newRow("tar.xz") << int(CompressTask::Format::TarXz) << "bundle.tar.xz";
    QTest::newRow("7z") << int(CompressTask::Format::SevenZip) << "bundle.7z";
}

void TestCompressTask::packsFilesAndFoldersThatComeBackOut()
{
    QFETCH(int, format);
    QFETCH(QString, name);

    CompressTask* task = pack({ QStringLiteral("notes.txt"), QStringLiteral("reports") }, name,
        static_cast<CompressTask::Format>(format));
    QVERIFY(task);
    QCOMPARE(task->state(), Task::State::Succeeded);
    QVERIFY(task->failures().isEmpty());
    QVERIFY(QFile::exists(QDir(m_tree->path()).filePath(name)));

    // Read back through the browsing backend. A folder comes back as a folder with
    // what was inside it, and the paths are relative to the folder rather than to
    // the drive -- unpacking should give back "reports", not a chain of parents.
    const QStringList inside = contentsOf(name);
    QVERIFY2(inside.contains(QStringLiteral("/notes.txt")), qPrintable(inside.join(QLatin1Char(' '))));
    QVERIFY2(inside.contains(QStringLiteral("/reports/q1.txt")), qPrintable(inside.join(QLatin1Char(' '))));
    QVERIFY2(
        inside.contains(QStringLiteral("/reports/deeper/q2.txt")), qPrintable(inside.join(QLatin1Char(' '))));

    // And the bytes survived the round trip, not just the names.
    auto archive = std::make_shared<ArchiveFileSystem>(QDir(m_tree->path()).filePath(name));
    Result<std::unique_ptr<QIODevice>> opened
        = archive->openRead(VfsUri::fromString(QStringLiteral("archive:///reports/q1.txt")));
    QVERIFY(opened.ok());
    QCOMPARE(opened.value()->readAll(), QByteArray("first quarter"));
}

void TestCompressTask::refusesToOverwriteAnArchiveThatExists()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("taken.zip"), QByteArray("not really an archive")));

    CompressTask* task = pack({ QStringLiteral("notes.txt") }, QStringLiteral("taken.zip"));
    QVERIFY(task);
    // An archive somebody already has is not this operation's to replace.
    QCOMPARE(task->state(), Task::State::Failed);
    QCOMPARE(QFile(QDir(m_tree->path()).filePath(QStringLiteral("taken.zip"))).size(),
        qint64(QByteArray("not really an archive").size()));
}

void TestCompressTask::cancellingLeavesNoHalfWrittenArchive()
{
    // The source is a drive that is slow to open files, not a big local tree.
    // Waiting to observe Running and then cancelling is a race the task can win --
    // under a loaded machine it did, once, and the test failed for no reason of its
    // own. A drive that takes its time makes the cancel land mid-write every time.
    auto slow = std::make_shared<MemoryFileSystem>();
    for (int i = 0; i < 6; ++i)
        slow->addFile(QStringLiteral("/bulk/file%1.bin").arg(i), QByteArray(64 * 1024, 'x'));
    slow->setReadDelayMs(400);

    CompressTask::Request request;
    request.sourceFileSystem = slow;
    request.targetFileSystem = m_fs;
    request.sources.append(VfsUri::fromString(QStringLiteral("mem://slow/bulk")));
    request.target = m_tree->rootUri().child(QStringLiteral("cancelled.zip"));

    auto* task = new CompressTask(request);
    // Cancelled from the first sign of progress, which cannot happen before the
    // task has started writing.
    connect(task, &Task::statusTextChanged, task, [task] { task->requestCancel(); });

    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    // An archive that exists is one that finished. A partial file waiting to be
    // mistaken for a good one is the worst outcome available here.
    QVERIFY2(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("cancelled.zip"))),
        "a cancelled compression leaves nothing behind");
    QVERIFY(task->state() == Task::State::Cancelled || task->state() == Task::State::Failed);
}

void TestCompressTask::anUnreadableFileIsRecordedRatherThanFatal()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("mixed/readable.txt"), QByteArray("fine")));
    QVERIFY(m_tree->writeFile(QStringLiteral("mixed/locked.txt"), QByteArray("secret")));

    const QString locked = QDir(m_tree->path()).filePath(QStringLiteral("mixed/locked.txt"));
    if (!madeUnreadable(locked))
        QSKIP("this account can read a file with no permissions at all");

    // The unreadable one named first, deliberately. The walker gives no order, so
    // packing the folder made this a coin toss -- and the bug it found only showed
    // when the unreadable file came before a good one, which is why the test failed
    // about one run in three instead of every time.
    CompressTask* task = pack({ QStringLiteral("mixed/locked.txt"), QStringLiteral("mixed/readable.txt") },
        QStringLiteral("partial.zip"));
    QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QVERIFY(task);

    // The rest of the archive is still worth having, and what was missed is said
    // rather than swallowed.
    QCOMPARE(task->state(), Task::State::Succeeded);
    QCOMPARE(task->failures().size(), 1);
    QVERIFY(task->failures().first().contains(QStringLiteral("locked.txt")));
    // The good file is in the archive and the archive is readable: a header written
    // for a file that then could not be read would have left an unkept promise of N
    // bytes and corrupted everything after it.
    QVERIFY(contentsOf(QStringLiteral("partial.zip")).contains(QStringLiteral("/readable.txt")));
}

void TestCompressTask::namesAndSuffixesMatchTheFormats()
{
    QCOMPARE(CompressTask::formatNames().first(), QStringLiteral("zip"));
    QCOMPARE(CompressTask::suffixFor(CompressTask::Format::Zip), QStringLiteral(".zip"));
    QCOMPARE(CompressTask::suffixFor(CompressTask::Format::TarGz), QStringLiteral(".tar.gz"));
    QCOMPARE(CompressTask::suffixFor(CompressTask::Format::TarXz), QStringLiteral(".tar.xz"));

    // Round trip through the names the interface uses.
    for (const QString& name : CompressTask::formatNames())
        QCOMPARE(CompressTask::suffixFor(CompressTask::formatFromName(name)), QStringLiteral(".") + name);

    // Anything unrecognised is zip, because that is the one anyone can open.
    QCOMPARE(CompressTask::formatFromName(QStringLiteral("nonsense")), CompressTask::Format::Zip);
    QCOMPARE(CompressTask::formatFromName(QString()), CompressTask::Format::Zip);
}

void TestCompressTask::changingTheFormatKeepsTheNameThatWasTyped()
{
    // The bug this exists for: choosing a different kind rebuilt the name from the
    // selection, so a name somebody had typed was silently replaced and the archive
    // was written under the suggested one.
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("holiday.zip"), CompressTask::Format::TarGz),
        QStringLiteral("holiday.tar.gz"));
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("holiday.tar.gz"), CompressTask::Format::Zip),
        QStringLiteral("holiday.zip"));

    // The multi-part suffix has to go whole, or ".tar.gz" leaves "holiday.tar".
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("holiday.tar.xz"), CompressTask::Format::SevenZip),
        QStringLiteral("holiday.7z"));
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("holiday.7z"), CompressTask::Format::TarXz),
        QStringLiteral("holiday.tar.xz"));

    // Dots in the name are part of the name.
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("my.notes.v2.zip"), CompressTask::Format::Xz),
        QStringLiteral("my.notes.v2.xz"));
    // Nothing to strip means nothing is stripped.
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("holiday"), CompressTask::Format::Zip),
        QStringLiteral("holiday.zip"));
    // Case does not save a suffix from being replaced.
    QCOMPARE(CompressTask::nameWithSuffix(QStringLiteral("holiday.ZIP"), CompressTask::Format::TarGz),
        QStringLiteral("holiday.tar.gz"));
    // Nothing at all is nothing, rather than a file called ".zip".
    QVERIFY(CompressTask::nameWithSuffix(QString(), CompressTask::Format::Zip).isEmpty());
    QVERIFY(CompressTask::nameWithSuffix(QStringLiteral("  "), CompressTask::Format::Zip).isEmpty());
}

void TestCompressTask::aPasswordEncryptsTheContents()
{
    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.target = m_tree->rootUri().child(QStringLiteral("secret.zip"));
    request.passphrase = QStringLiteral("correct horse battery staple");

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);
    QVERIFY(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("secret.zip"))));

    // The point of the password, checked rather than assumed: the plain text is not
    // sitting in the file. An archive that accepted a password and wrote the
    // contents in the clear would pass every other assertion here.
    QFile written(QDir(m_tree->path()).filePath(QStringLiteral("secret.zip")));
    QVERIFY(written.open(QIODevice::ReadOnly));
    const QByteArray bytes = written.readAll();
    QVERIFY2(!bytes.contains(QByteArray("plain notes")), "the contents must not be readable in the file");

    // And the reader that browses archives cannot get at the contents without it --
    // the names are still listed, because zip encrypts what is in the entries rather
    // than the list of them.
    auto archive
        = std::make_shared<ArchiveFileSystem>(QDir(m_tree->path()).filePath(QStringLiteral("secret.zip")));
    Result<std::unique_ptr<QIODevice>> opened
        = archive->openRead(VfsUri::fromString(QStringLiteral("archive:///notes.txt")));
    if (opened.ok()) {
        const QByteArray got = opened.value()->readAll();
        QVERIFY2(got != QByteArray("plain notes"),
            "reading an encrypted entry without the password must not hand back the contents");
    }
}

void TestCompressTask::aPasswordOnAFormatThatCannotCarryOneIsRefused()
{
    QVERIFY(!CompressTask::formatSupportsPassword(CompressTask::Format::TarGz));
    QVERIFY(!CompressTask::formatSupportsPassword(CompressTask::Format::TarXz));
    QVERIFY(CompressTask::formatSupportsPassword(CompressTask::Format::Zip));

    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.target = m_tree->rootUri().child(QStringLiteral("impossible.tar.gz"));
    request.format = CompressTask::Format::TarGz;
    request.passphrase = QStringLiteral("hunter2");

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    // Refused, not silently written in the clear. Someone who typed a password and
    // got an archive anybody can open has been lied to.
    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY(task->error().message.contains(QStringLiteral("password")));
    QVERIFY2(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("impossible.tar.gz"))),
        "and nothing is left behind");
}

void TestCompressTask::aBareXzHoldsOneFileAndSaysSoOtherwise()
{
    // One file, no container: what a bare .xz is.
    // Big and repetitive, because eleven bytes are not compressible: LZMA2 stores
    // an input that small as an uncompressed chunk, and the plain text stays visible
    // inside a perfectly valid .xz. Asserting on that would have been asserting on
    // the size of the fixture.
    const QByteArray payload = QByteArray("the same line over and over\n").repeated(2000);
    QVERIFY(m_tree->writeFile(QStringLiteral("big-notes.txt"), payload));

    CompressTask::Request one;
    one.sourceFileSystem = m_fs;
    one.targetFileSystem = m_fs;
    one.format = CompressTask::Format::Xz;
    one.sources.append(m_tree->rootUri().child(QStringLiteral("big-notes.txt")));
    one.target = m_tree->rootUri().child(QStringLiteral("big-notes.xz"));

    auto* single = new CompressTask(one);
    m_tasks->submit(single);
    QVERIFY(waitForTask(single, 30000));
    QCOMPARE(single->state(), Task::State::Succeeded);

    // A bare .xz carries no names -- there is no container to keep them in -- so
    // there is no entry list to compare, which is a property of the format rather
    // than a shortcoming of the writer. What can be checked is that it is an xz
    // stream and that it really compressed rather than copied.
    QFile written(QDir(m_tree->path()).filePath(QStringLiteral("big-notes.xz")));
    QVERIFY(written.open(QIODevice::ReadOnly));
    const QByteArray bytes = written.readAll();
    QCOMPARE(bytes.left(6), QByteArray::fromHex("fd377a585a00"));
    // Smaller, but not by as much as the payload suggests: libarchive pads its
    // output to a ten-kilobyte block, so a highly compressible 56 kB file comes out
    // at 10 kB of which most is padding. Checked with `xz -t` and `xz -dc` while
    // writing this -- the stream is valid and gives back every original byte -- so
    // the bound stays loose on purpose rather than being tightened into a flake.
    QVERIFY2(bytes.size() < payload.size(),
        qPrintable(QStringLiteral("%1 bytes from %2: the filter has to actually compress")
                       .arg(bytes.size())
                       .arg(payload.size())));

    // Several items, or a folder, cannot fit in a format with no container -- said
    // before a byte is written rather than failing on the second entry with "Raw
    // format only supports one entry per archive", which is true and useless.
    QVERIFY(CompressTask::takesOneFileOnly(CompressTask::Format::Xz));
    QVERIFY(!CompressTask::takesOneFileOnly(CompressTask::Format::TarXz));

    CompressTask::Request several = one;
    several.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    several.target = m_tree->rootUri().child(QStringLiteral("several.xz"));

    auto* many = new CompressTask(several);
    m_tasks->submit(many);
    QVERIFY(waitForTask(many, 30000));
    QCOMPARE(many->state(), Task::State::Failed);
    QVERIFY(many->error().message.contains(QStringLiteral("one file")));
    QVERIFY(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("several.xz"))));
}

void TestCompressTask::sevenZipCannotCarryAPasswordAndSaysSo()
{
    // Measured, not assumed: this libarchive rejects "7zip:encryption" as an
    // undefined option. The trap is that it accepts a passphrase anyway and the
    // written file contains no plain text -- because LZMA2 compressed it, not
    // because anything encrypted it. So the answer is a fact about the format.
    QVERIFY(!CompressTask::formatSupportsPassword(CompressTask::Format::SevenZip));

    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.format = CompressTask::Format::SevenZip;
    request.passphrase = QStringLiteral("hunter2");
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.target = m_tree->rootUri().child(QStringLiteral("secret.7z"));

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    // Refused rather than written unencrypted with a password box ticked, which
    // would be the worst of both.
    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY(task->error().message.contains(QStringLiteral("password")));
    QVERIFY(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("secret.7z"))));
}

// "I want the archive, not the files." The deletion happens after the archive is
// written and closed -- never as part of writing it -- so there is no window where
// the originals are gone and the archive is not yet there.
void TestCompressTask::theOriginalsGoOnlyWhenAskedAndOnlyAfterTheArchiveIsWritten()
{
    // Unasked first, in the same tree: this is what stops the deletion becoming
    // something that quietly happens to everybody.
    CompressTask* kept = pack({ QStringLiteral("notes.txt") }, QStringLiteral("kept.zip"));
    QVERIFY(kept);
    QCOMPARE(kept->state(), Task::State::Succeeded);
    QVERIFY2(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("notes.txt"))),
        "nothing is deleted unless it was asked for");
    QVERIFY(kept->removedSources().isEmpty());

    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    request.target = m_tree->rootUri().child(QStringLiteral("packed.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);

    // The archive first, because that is the whole point: what was deleted has to be
    // recoverable from what was written.
    const QStringList inside = contentsOf(QStringLiteral("packed.zip"));
    QVERIFY(inside.contains(QStringLiteral("/notes.txt")));
    QVERIFY(inside.contains(QStringLiteral("/reports/q1.txt")));
    QVERIFY(inside.contains(QStringLiteral("/reports/deeper/q2.txt")));

    QVERIFY2(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("notes.txt"))),
        "the file that was packed is gone");
    QVERIFY2(!QDir(QDir(m_tree->path()).filePath(QStringLiteral("reports"))).exists(),
        "a folder goes with everything inside it");
    QCOMPARE(task->removedSources().size(), 2);
    QVERIFY2(task->statusText().contains(QStringLiteral("removed")), "and it says so");
}

// The archive is the only copy once the originals go, so anything missing from it
// means nothing may be deleted. One unreadable file is enough.
void TestCompressTask::theOriginalsAreKeptWhenAnythingCouldNotBeRead()
{
    const QString unreadable = QDir(m_tree->path()).filePath(QStringLiteral("reports/q1.txt"));
    if (!madeUnreadable(unreadable))
        QSKIP("this account can read a file with no permissions at all");
    QFile locked(unreadable);

    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    request.target = m_tree->rootUri().child(QStringLiteral("partial.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    // Restore first, so a failure here does not leave the temporary tree undeletable.
    locked.setPermissions(QFile::ReadOwner | QFile::WriteOwner);

    QCOMPARE(task->state(), Task::State::Succeeded);
    QVERIFY2(!task->failures().isEmpty(), "the unreadable file was recorded");
    QVERIFY2(QDir(QDir(m_tree->path()).filePath(QStringLiteral("reports"))).exists(),
        "nothing is deleted when the archive is not a complete copy");
    QVERIFY(task->removedSources().isEmpty());
    QVERIFY2(task->statusText().contains(QStringLiteral("kept")), "and it says why");
}

// Packing the folder you are standing in writes the archive inside it. Deleting that
// source would take the archive with it -- turning "keep the archive, drop the files"
// into keeping nothing at all.
/// The one case where an archive can be structurally perfect and wrong.
///
/// The header declares how many bytes the entry has, taken from the planning
/// stat. If the source then hands over fewer -- a remote read that stops, which
/// is ADR-0027's exact case -- libarchive pads the member out to the declared
/// size with zeros. The archive opens, lists, and extracts a file of the right
/// length whose tail is nulls, nothing is recorded as a failure, and with
/// "remove sources" ticked the original is then deleted on the strength of it.
void TestCompressTask::aReadThatStopsShortRefusesTheArchiveRatherThanPaddingIt()
{
    auto lying = std::make_shared<FaultyFileSystem>(m_fs);
    // The listing claims 500 bytes more than the file has, so the read ends at
    // the real end and the entry is 500 bytes short of its own header.
    lying->listingOverstatesSizeBy(500);

    CompressTask::Request request;
    request.sourceFileSystem = lying;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.target = m_tree->rootUri().child(QStringLiteral("short.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY2(!task->failures().isEmpty(), "the entry that could not be read whole has to be named");
    QVERIFY2(
        task->failures().first().contains(QStringLiteral("notes.txt")), qPrintable(task->failures().first()));

    QVERIFY2(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("short.zip"))),
        "an archive holding a padded member is not an archive worth keeping");
    QVERIFY2(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("notes.txt"))),
        "the original may not go for a member that is not a copy of it");
    QVERIFY(task->removedSources().isEmpty());
}

/// And the other direction, which is silent truncation.
///
/// A file that grew between the stat and the read -- a log being written to --
/// fills the declared size and the loop stops there, leaving the rest out. The
/// member is the right length for its header and the wrong length for the file.
void TestCompressTask::aSourceLongerThanTheListingSaidIsRefusedRatherThanTruncated()
{
    auto lying = std::make_shared<FaultyFileSystem>(m_fs);
    lying->listingOverstatesSizeBy(-4);

    CompressTask::Request request;
    request.sourceFileSystem = lying;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.target = m_tree->rootUri().child(QStringLiteral("grown.zip"));

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY2(
        task->failures().first().contains(QStringLiteral("notes.txt")), qPrintable(task->failures().first()));
    QVERIFY(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("grown.zip"))));
}

void TestCompressTask::aReadThatFailsMidEntryRefusesTheArchive()
{
    // A dropped connection five bytes in. QIODevice answers a failed read and
    // the end of a file with the same empty QByteArray, which is why the loop
    // reads into a buffer and asks how many bytes came back.
    m_tree->writeFile(QStringLiteral("big.bin"), QByteArray(40000, 'x'));
    auto failing = std::make_shared<FaultyFileSystem>(m_fs);
    failing->readFailsAt(5000);

    CompressTask::Request request;
    request.sourceFileSystem = failing;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("big.bin")));
    request.target = m_tree->rootUri().child(QStringLiteral("died.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QCOMPARE(task->state(), Task::State::Failed);
    QVERIFY2(
        task->failures().first().contains(QStringLiteral("big.bin")), qPrintable(task->failures().first()));
    QVERIFY(!QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("died.zip"))));
    QVERIFY(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("big.bin"))));
    QVERIFY(task->removedSources().isEmpty());
}

void TestCompressTask::theSourceHoldingTheArchiveIsNeverDeleted()
{
    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    request.target = m_tree->rootUri().child(QStringLiteral("reports/inside.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);

    QVERIFY2(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("reports/inside.zip"))),
        "the archive is still there");
    QVERIFY2(QDir(QDir(m_tree->path()).filePath(QStringLiteral("reports"))).exists(),
        "and so is the folder holding it");
    QVERIFY(task->removedSources().isEmpty());
    QVERIFY2(task->statusText().contains(QStringLiteral("could not be removed")),
        "said plainly rather than silently skipped");
}

/// A folder inside the tree whose listing failed.
///
/// The walker records a folder it could not list and carries on, and plan()
/// never read the record. The archive was written without that folder, no
/// failure was reported, and "delete the originals" then removed everything --
/// the files that never went in included. See MOLE-516.
void TestCompressTask::theOriginalsAreKeptWhenAFolderCouldNotBeListed()
{
    auto source = std::make_shared<FaultyFileSystem>(m_fs);
    source->listFails(m_tree->rootUri().child(QStringLiteral("reports/deeper")).path(),
        VfsError::NetworkError, QStringLiteral("the connection went away"));

    CompressTask::Request request;
    request.sourceFileSystem = source;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("reports")));
    request.target = m_tree->rootUri().child(QStringLiteral("partial.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QVERIFY2(!task->failures().isEmpty(), "the folder that could not be listed was not recorded");
    QVERIFY(task->removedSources().isEmpty());
    QVERIFY2(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("reports/deeper/q2.txt"))),
        "a file that never went into the archive was deleted");
    QVERIFY2(QFile::exists(QDir(m_tree->path()).filePath(QStringLiteral("partial.zip"))),
        "what could be read is still packed and kept");
}

/// An archive name the drive could not answer about.
///
/// Only a stat that succeeded was a refusal, so one that failed for any other
/// reason -- a dropped request -- went on to write, and every failure after that
/// removed the final name, which still held the archive somebody already had.
/// See MOLE-518.
void TestCompressTask::aTargetThatCouldNotBeAskedAboutIsNotReplaced()
{
    QVERIFY(m_tree->writeFile(QStringLiteral("kept.zip"), QByteArray("an archive somebody already has")));
    auto target = std::make_shared<FaultyFileSystem>(m_fs);
    target->statFails(m_tree->rootUri().child(QStringLiteral("kept.zip")).path());

    CompressTask::Request request;
    request.sourceFileSystem = m_fs;
    request.targetFileSystem = target;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("notes.txt")));
    request.target = m_tree->rootUri().child(QStringLiteral("kept.zip"));

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QCOMPARE(task->state(), Task::State::Failed);
    QFile kept(QDir(m_tree->path()).filePath(QStringLiteral("kept.zip")));
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), QByteArray("an archive somebody already has"));
}

/// A symbolic link inside a packed tree.
///
/// The header was only ever a folder or a file, so a link to a folder went in
/// as an empty folder and a link to a file was read through and stored as a
/// copy of it -- and with "delete the originals" the link was then gone, and
/// where it pointed with it. A link goes in as a link, carrying its text, which
/// the archive drive already reads back. See MOLE-523.
void TestCompressTask::aLinkIsPackedAsALink()
{
    auto memory = std::make_shared<MemoryFileSystem>();
    memory->addFile(QStringLiteral("/pack/folder/inside.txt"), QByteArray("inside"));
    memory->addFile(QStringLiteral("/pack/file.txt"), QByteArray("a file"));
    memory->addSymlink(QStringLiteral("/pack/to-folder"), QStringLiteral("folder"));
    memory->addSymlink(QStringLiteral("/pack/to-file"), QStringLiteral("file.txt"));

    CompressTask::Request request;
    request.sourceFileSystem = memory;
    request.targetFileSystem = m_fs;
    request.sources.append(VfsUri(QStringLiteral("mem"), QString(), QStringLiteral("/pack")));
    request.target = m_tree->rootUri().child(QStringLiteral("links.zip"));

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));
    QCOMPARE(task->state(), Task::State::Succeeded);
    QVERIFY2(task->failures().isEmpty(), qPrintable(task->failures().join(QStringLiteral("; "))));

    auto archive
        = std::make_shared<ArchiveFileSystem>(QDir(m_tree->path()).filePath(QStringLiteral("links.zip")));
    for (const auto& [name, target] :
        { std::pair { QStringLiteral("/pack/to-folder"), QStringLiteral("folder") },
            std::pair { QStringLiteral("/pack/to-file"), QStringLiteral("file.txt") } }) {
        const VfsUri member(QStringLiteral("archive"), QString(), name);
        const Result<FileEntry> stat = archive->stat(member);
        QVERIFY2(stat.ok(), qPrintable(name));
        QVERIFY2(stat.value().isSymlink, qPrintable(name + QStringLiteral(" went in as something else")));
        const Result<QString> pointsAt = archive->readLink(member);
        QVERIFY2(pointsAt.ok(), qPrintable(name));
        QCOMPARE(pointsAt.value(), target);
    }
}

/// A link the source drive cannot say anything about is named as a failure,
/// and the originals are kept. See MOLE-523 and ADR-0009.
void TestCompressTask::aLinkWhoseTargetCannotBeReadKeepsTheOriginals()
{
    // On the local disk, which reads through a link -- so before links were
    // packed as links, this one went in as a copy of the file, nothing was
    // recorded, and the originals were removed.
    QVERIFY(m_tree->writeFile(QStringLiteral("pack/file.txt"), QByteArray("a file")));
    QVERIFY(QFile::link(
        QStringLiteral("file.txt"), QDir(m_tree->path()).filePath(QStringLiteral("pack/to-file"))));
    auto source = std::make_shared<FaultyFileSystem>(m_fs);
    source->readLinkFails();

    CompressTask::Request request;
    request.sourceFileSystem = source;
    request.targetFileSystem = m_fs;
    request.sources.append(m_tree->rootUri().child(QStringLiteral("pack")));
    request.target = m_tree->rootUri().child(QStringLiteral("links.zip"));
    request.removeSourcesWhenDone = true;

    auto* task = new CompressTask(request);
    m_tasks->submit(task);
    QVERIFY(waitForTask(task, 30000));

    QVERIFY2(task->failures().join(QLatin1Char(' ')).contains(QStringLiteral("to-file")),
        qPrintable(task->failures().join(QStringLiteral("; "))));
    QVERIFY(task->removedSources().isEmpty());
    QVERIFY(QFileInfo(QDir(m_tree->path()).filePath(QStringLiteral("pack/to-file"))).isSymLink());
}

MOLE_TEST_MAIN(TestCompressTask)
#include "tst_CompressTask.moc"
