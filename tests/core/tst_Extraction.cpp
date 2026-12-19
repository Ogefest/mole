#include "support/MoleTestMain.h"

#include "core/tasks/Extraction.h"

#include <QSet>
#include <QTest>

using namespace mole;

/// What an archive unpacks into, decided before anything is written. The
/// copying itself is TransferTask's and is tested there and, through the real
/// archive drive, in tst_AppIntegration. See MOLE-507.
class TestExtraction : public QObject
{
    Q_OBJECT

private slots:
    void theFolderIsTheArchiveWithoutItsSuffixes_data();
    void theFolderIsTheArchiveWithoutItsSuffixes();
    void aFolderThatIsAlreadyThereMovesTheNameOn();
    void nothingToUnpackIsNoJob();
};

void TestExtraction::theFolderIsTheArchiveWithoutItsSuffixes_data()
{
    QTest::addColumn<QString>("archive");
    QTest::addColumn<QString>("folder");
    QTest::newRow("zip") << QStringLiteral("photos.zip") << QStringLiteral("photos");
    QTest::newRow("both halves of a tarball") << QStringLiteral("photos.tar.gz") << QStringLiteral("photos");
    QTest::newRow("in capitals") << QStringLiteral("PHOTOS.TAR.GZ") << QStringLiteral("PHOTOS");
    QTest::newRow("a dot that is part of the name")
        << QStringLiteral("backup.2026.zip") << QStringLiteral("backup.2026");
    QTest::newRow("one file compressed alone")
        << QStringLiteral("notes.txt.gz") << QStringLiteral("notes.txt");
    QTest::newRow("nothing but a suffix") << QStringLiteral(".zip") << QStringLiteral(".zip");
    QTest::newRow("no suffix at all") << QStringLiteral("archive") << QStringLiteral("archive");
}

void TestExtraction::theFolderIsTheArchiveWithoutItsSuffixes()
{
    QFETCH(QString, archive);
    QFETCH(QString, folder);
    const QStringList suffixes { QStringLiteral("zip"), QStringLiteral("tar"), QStringLiteral("gz"),
        QStringLiteral("tgz") };
    QCOMPARE(extraction::folderNameFor(archive, suffixes), folder);
}

void TestExtraction::aFolderThatIsAlreadyThereMovesTheNameOn()
{
    QSet<QString> there;
    const auto taken = [&there](const QString& name) { return there.contains(name); };
    QCOMPARE(extraction::freeName(QStringLiteral("photos"), taken), QStringLiteral("photos"));
    there.insert(QStringLiteral("photos"));
    QCOMPARE(extraction::freeName(QStringLiteral("photos"), taken), QStringLiteral("photos (2)"));
    there.insert(QStringLiteral("photos (2)"));
    QCOMPARE(extraction::freeName(QStringLiteral("photos"), taken), QStringLiteral("photos (3)"));
}

void TestExtraction::nothingToUnpackIsNoJob()
{
    QVERIFY(!extraction::makeTask({}));
}

MOLE_TEST_MAIN(TestExtraction)
#include "tst_Extraction.moc"
