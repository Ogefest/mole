#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "core/index/IndexDatabase.h"
#include "core/search/SearchQuery.h"
#include "core/search/TextQuery.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTest>

using namespace mole;
using namespace mole::test;

/// What `text:` means, as a rule and as answers from a real full-text table:
/// prefixes shortened for Polish endings, phrases kept whole, diacritics folded,
/// and nothing typed taken as FTS5 syntax. See MOLE-480.
class TestTextQuery : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void eachWordIsAPrefixAndLongOnesLoseTwoLetters();
    void aPhraseInQuotesIsKeptWhole();
    void whatSomebodyTypesIsNeverSyntax();
    void anInflectedPhraseIsFoundAndHalfOfItIsNot();
    void aWordTypedWithoutItsMarksFindsTheWordWithThem();
    void sixLettersAreShortenedAndFiveAreNot();
    void operatorsTypedAreMatchedLiterallyAndNeverFail();
    void theIndexSearchJoinsTranscriptsAndRanksThem();

private:
    /// Paths whose transcript matches `typed`, as text: would ask.
    QStringList found(const QString& typed) const;

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<IndexDatabase> m_index;
    qint64 m_volume = -1;
};

void TestTextQuery::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    m_index = std::make_unique<IndexDatabase>(QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite")));
    QVERIFY(m_index->open().ok());
    QVERIFY(m_index->fullTextAvailable());
    m_volume = m_index->upsertVolume(VfsUri::fromString(QStringLiteral("file:///shots")), QStringLiteral("shots")).value();

    const QList<QPair<QString, QString>> transcripts {
        { QStringLiteral("/shots/meeting.png"), QStringLiteral("Prezentacja wyników kwartalnych dla zarządu") },
        { QStringLiteral("/shots/inflected.png"), QStringLiteral("Wysłałam ci prezentację z wynikami") },
        { QStringLiteral("/shots/only-title.png"), QStringLiteral("Prezentacja") },
        { QStringLiteral("/shots/domain.png"), QStringLiteral("domena i dom") },
        { QStringLiteral("/shots/kodek.png"), QStringLiteral("kodeks pracy") },
        { QStringLiteral("/shots/syntax.png"), QStringLiteral("AND OR NOT NEAR wyrażenie") },
    };
    QList<IndexedFile> rows;
    QList<DerivedResult> results;
    for (const auto& [path, text] : transcripts) {
        IndexedFile row;
        row.name = path.section(QLatin1Char('/'), -1);
        row.path = path;
        row.parentPath = QStringLiteral("/shots");
        row.extension = QStringLiteral("png");
        row.size = 100;
        row.modifiedEpoch = 1700000000;
        rows.append(row);
        DerivedResult result;
        result.volumeId = m_volume;
        result.path = path;
        result.size = 100;
        result.modifiedEpoch = 1700000000;
        result.kind = DerivedKind::Text;
        result.revision = QStringLiteral("r1");
        result.text = text;
        results.append(result);
    }
    const Result<qint64> scan = m_index->beginScan(m_volume);
    QVERIFY(scan.ok());
    QVERIFY(m_index->insertBatch(m_volume, scan.value(), rows).ok());
    QVERIFY(m_index->commitScan(m_volume, scan.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());
    QVERIFY(m_index->writeDerived(results).ok());
}

void TestTextQuery::cleanup()
{
    m_index.reset();
    m_dir.reset();
}

QStringList TestTextQuery::found(const QString& typed) const
{
    const Result<QList<DerivedTextHit>> hits = m_index->matchText(fullTextExpression(typed), {}, {}, 50);
    if (!hits.ok())
        return { QStringLiteral("ERROR: ") + hits.error().message };
    QStringList out;
    for (const DerivedTextHit& hit : hits.value())
        out.append(hit.file.name);
    out.sort();
    return out;
}

void TestTextQuery::eachWordIsAPrefixAndLongOnesLoseTwoLetters()
{
    QCOMPARE(fullTextExpression(QStringLiteral("prezentacja wyniki")),
        QStringLiteral("\"prezentac\"* AND \"wyni\"*"));
    QCOMPARE(fullTextExpression(QStringLiteral("dom")), QStringLiteral("\"dom\"*"));
    QCOMPARE(fullTextExpression(QStringLiteral("kodek")), QStringLiteral("\"kodek\"*"));
    QCOMPARE(fullTextExpression(QStringLiteral("kodeks")), QStringLiteral("\"kode\"*"));
    // Counted in letters a reader sees, not in bytes of UTF-8.
    QCOMPARE(fullTextExpression(QStringLiteral("wyników")), QStringLiteral("\"wynik\"*"));
    QCOMPARE(fullTextExpression(QStringLiteral("   ")), QString());
}

void TestTextQuery::aPhraseInQuotesIsKeptWhole()
{
    QCOMPARE(fullTextExpression(QStringLiteral("\"wyniki kwartalne\" zarząd")),
        QStringLiteral("\"wyniki kwartalne\" AND \"zarz\"*"));
}

void TestTextQuery::whatSomebodyTypesIsNeverSyntax()
{
    QCOMPARE(fullTextExpression(QStringLiteral("NEAR(a b) ^start x*y")),
        QStringLiteral("\"NEAR\"* AND \"a\"* AND \"b\"* AND \"start\"* AND \"x\"* AND \"y\"*"));
    // A quote typed inside a phrase is doubled rather than closing it.
    QCOMPARE(fullTextExpression(QStringLiteral("co-op")), QStringLiteral("\"co\"* AND \"op\"*"));
}

void TestTextQuery::anInflectedPhraseIsFoundAndHalfOfItIsNot()
{
    // What the epic was asked for: the author's own query, against the forms a
    // transcript actually has.
    QCOMPARE(found(QStringLiteral("prezentacja wyniki")),
        (QStringList { QStringLiteral("inflected.png"), QStringLiteral("meeting.png") }));
    QVERIFY(!found(QStringLiteral("prezentacja wyniki")).contains(QStringLiteral("only-title.png")));
}

void TestTextQuery::aWordTypedWithoutItsMarksFindsTheWordWithThem()
{
    // wynik*, which finds "wyników" in one transcript and "wynikami" in the
    // other: the rule working, not a false match.
    QCOMPARE(found(QStringLiteral("wynikow")), (QStringList { QStringLiteral("inflected.png"), QStringLiteral("meeting.png") }));
    QCOMPARE(found(QStringLiteral("zarzadu")), (QStringList { QStringLiteral("meeting.png") }));
}

void TestTextQuery::sixLettersAreShortenedAndFiveAreNot()
{
    // "kodeks" (six) becomes kode* and so also finds what "kodek" would; "kodek"
    // (five) stays kodek* and finds kodeks by its prefix -- but "domena" (six)
    // as dome* does not find "dom", where "dom" (three) finds both.
    QCOMPARE(found(QStringLiteral("kodeks")), (QStringList { QStringLiteral("kodek.png") }));
    QCOMPARE(found(QStringLiteral("domena")), (QStringList { QStringLiteral("domain.png") }));
    QCOMPARE(fullTextExpression(QStringLiteral("domena")), QStringLiteral("\"dome\"*"));
    QCOMPARE(found(QStringLiteral("dom")), (QStringList { QStringLiteral("domain.png") }));
}

void TestTextQuery::operatorsTypedAreMatchedLiterallyAndNeverFail()
{
    QCOMPARE(found(QStringLiteral("AND")), (QStringList { QStringLiteral("syntax.png") }));
    QCOMPARE(found(QStringLiteral("NEAR(")), (QStringList { QStringLiteral("syntax.png") }));
    QCOMPARE(found(QStringLiteral("\"OR NOT\"")), (QStringList { QStringLiteral("syntax.png") }));
    QVERIFY(!found(QStringLiteral("^ * ( ) : \" \"")).join(QString()).startsWith(QStringLiteral("ERROR")));
}

void TestTextQuery::theIndexSearchJoinsTranscriptsAndRanksThem()
{
    // The same rule through IndexDatabase::search(), which is what the search tab
    // asks: a snippet on each hit, ranked, and punctuation alone finding nothing
    // rather than being an FTS5 syntax error.
    SearchQuery query;
    query.addIfSet(SearchPredicate::imageText(QStringLiteral("prezentacja")));
    const Result<QList<IndexSearchHit>> hits = m_index->search(query);
    QVERIFY2(hits.ok(), qPrintable(hits.ok() ? QString() : hits.error().message));
    QCOMPARE(hits.value().size(), 3);
    for (const IndexSearchHit& hit : hits.value()) {
        QVERIFY2(hit.snippet.contains(IndexDatabase::kMatchOpen), qPrintable(hit.snippet)); // see MOLE-492
        QVERIFY(hit.rank < 0); // bm25: lower is better, and every match is below nought
    }
    for (qsizetype i = 1; i < hits.value().size(); ++i)
        QVERIFY(hits.value().at(i - 1).rank <= hits.value().at(i).rank);

    SearchQuery punctuation;
    punctuation.addIfSet(SearchPredicate::imageText(QStringLiteral("^ * ( )")));
    const Result<QList<IndexSearchHit>> none = m_index->search(punctuation);
    QVERIFY(none.ok());
    QVERIFY(none.value().isEmpty());
}

MOLE_TEST_MAIN(TestTextQuery)
#include "tst_TextQuery.moc"
