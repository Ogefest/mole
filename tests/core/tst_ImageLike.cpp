#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "core/index/IndexDatabase.h"
#include "core/index/IndexSearchTask.h"
#include "core/search/SearchQuery.h"
#include "core/tasks/TaskManager.h"

#include <QDir>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>

using namespace mole;
using namespace mole::test;

/// `shows:` as the index answers it: every candidate's stored vector scored
/// against the description's, after the other criteria have narrowed them, the
/// best kept above the model's threshold, and another model's vectors counted
/// rather than compared. The vectors are written straight in, and the
/// description's vector comes through IndexSearchTask's seam. See MOLE-481.
class TestImageLike : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void theClosestLeadsAndTheUnlikeAreLeftOut();
    void nothingAboveTheThresholdIsAnEmptyAnswer();
    void theOtherCriteriaNarrowBeforeAnyVectorIsRead();
    void anotherModelsVectorsAreSkippedAndCounted();
    void aSearchCanBeCancelledWhileItScores();
    void theTaskEmbedsTheDescriptionAndHandsOverTheRanking();
    void aHundredThousandVectorsAreScoredInTime();

private:
    static constexpr int kDimension = 8;
    /// A unit vector at `angle` radians from the first axis, in the plane of
    /// the first two: its cosine to the description (the first axis) is
    /// cos(angle), which is what makes the expected order readable.
    static QList<float> at(double angle);
    void addImages(const QList<std::tuple<QString, QList<float>, QString>>& images);
    SearchQuery showsQuery(const QString& more = QString()) const;

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<IndexDatabase> m_index;
    qint64 m_volume = -1;
    qint64 m_scan = -1;
};

QList<float> TestImageLike::at(double angle)
{
    QList<float> v(kDimension, 0.0f);
    v[0] = static_cast<float>(std::cos(angle));
    v[1] = static_cast<float>(std::sin(angle));
    return v;
}

void TestImageLike::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    m_index = std::make_unique<IndexDatabase>(QDir(m_dir->path()).filePath(QStringLiteral("index.sqlite")));
    QVERIFY(m_index->open().ok());
    m_volume = m_index->upsertVolume(VfsUri::fromString(QStringLiteral("file:///photos")), QStringLiteral("photos"))
                   .value();
}

void TestImageLike::cleanup()
{
    m_index.reset();
    m_dir.reset();
}

void TestImageLike::addImages(const QList<std::tuple<QString, QList<float>, QString>>& images)
{
    const Result<qint64> scan = m_index->beginScan(m_volume);
    QVERIFY(scan.ok());
    QList<IndexedFile> rows;
    QList<DerivedResult> vectors;
    for (const auto& [name, vector, revision] : images) {
        IndexedFile row;
        row.name = name;
        row.parentPath = QStringLiteral("/photos");
        row.path = QStringLiteral("/photos/") + name;
        row.extension = name.section(QLatin1Char('.'), -1);
        row.size = 1000;
        row.modifiedEpoch = 1700000000;
        rows.append(row);
        DerivedResult result;
        result.volumeId = m_volume;
        result.path = row.path;
        result.size = row.size;
        result.modifiedEpoch = row.modifiedEpoch;
        result.kind = DerivedKind::Vector;
        result.revision = revision;
        result.vector = vector;
        vectors.append(result);
    }
    QVERIFY(m_index->insertBatch(m_volume, scan.value(), rows).ok());
    ScanOptions options;
    options.imageSearch = true;
    QVERIFY(m_index->commitScan(m_volume, scan.value(), QDateTime::currentDateTime(), options).ok());
    QVERIFY(m_index->writeDerived(vectors).ok());
}

SearchQuery TestImageLike::showsQuery(const QString& more) const
{
    SearchQuery query;
    query.addIfSet(SearchPredicate::imageLike(QStringLiteral("pies na plaży")));
    if (!more.isEmpty())
        query.addIfSet(SearchPredicate::extensions({ more }));
    return query;
}

void TestImageLike::theClosestLeadsAndTheUnlikeAreLeftOut()
{
    addImages({
        { QStringLiteral("a-far.jpg"), at(1.2), QStringLiteral("m1") }, // cos 0.36
        { QStringLiteral("b-closest.jpg"), at(0.1), QStringLiteral("m1") }, // cos 0.995
        { QStringLiteral("c-near.jpg"), at(0.6), QStringLiteral("m1") }, // cos 0.83
        { QStringLiteral("d-unlike.jpg"), at(1.5), QStringLiteral("m1") }, // cos 0.07
    });
    ImageLikeScoring scoring;
    scoring.vector = at(0);
    scoring.revision = QStringLiteral("m1");
    scoring.threshold = 0.2f;
    const Result<QList<IndexSearchHit>> hits = m_index->search(showsQuery(), &scoring);
    QVERIFY(hits.ok());
    QStringList names;
    for (const IndexSearchHit& hit : hits.value())
        names.append(hit.name);
    QCOMPARE(names,
        (QStringList { QStringLiteral("b-closest.jpg"), QStringLiteral("c-near.jpg"), QStringLiteral("a-far.jpg") }));
    // Half precision on the way in, so close rather than equal.
    QVERIFY(std::abs(hits.value().first().similarity - std::cos(0.1)) < 0.01);
    QCOMPARE(scoring.vectorsRead, 4);
    QCOMPARE(scoring.otherRevision, 0);

    // At most `keep`, and still the best ones.
    scoring.keep = 1;
    const Result<QList<IndexSearchHit>> one = m_index->search(showsQuery(), &scoring);
    QCOMPARE(one.value().size(), 1);
    QCOMPARE(one.value().first().name, QStringLiteral("b-closest.jpg"));
}

void TestImageLike::nothingAboveTheThresholdIsAnEmptyAnswer()
{
    addImages({ { QStringLiteral("unlike.jpg"), at(1.5), QStringLiteral("m1") } });
    ImageLikeScoring scoring;
    scoring.vector = at(0);
    scoring.revision = QStringLiteral("m1");
    scoring.threshold = 0.2f;
    const Result<QList<IndexSearchHit>> hits = m_index->search(showsQuery(), &scoring);
    QVERIFY(hits.ok());
    QVERIFY(hits.value().isEmpty());

    // And asking without anything to compare with is refused, not answered.
    QVERIFY(!m_index->search(showsQuery()).ok());
}

void TestImageLike::theOtherCriteriaNarrowBeforeAnyVectorIsRead()
{
    addImages({
        { QStringLiteral("one.jpg"), at(0.1), QStringLiteral("m1") },
        { QStringLiteral("two.png"), at(0.1), QStringLiteral("m1") },
        { QStringLiteral("three.png"), at(0.1), QStringLiteral("m1") },
    });
    ImageLikeScoring scoring;
    scoring.vector = at(0);
    scoring.revision = QStringLiteral("m1");
    const Result<QList<IndexSearchHit>> hits = m_index->search(showsQuery(QStringLiteral("jpg")), &scoring);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);
    QCOMPARE(scoring.vectorsRead, 1);
}

void TestImageLike::anotherModelsVectorsAreSkippedAndCounted()
{
    addImages({
        { QStringLiteral("mine.jpg"), at(0.3), QStringLiteral("m2") },
        { QStringLiteral("old-a.jpg"), at(0.0), QStringLiteral("m1") },
        { QStringLiteral("old-b.jpg"), at(0.0), QStringLiteral("m1") },
    });
    ImageLikeScoring scoring;
    scoring.vector = at(0);
    scoring.revision = QStringLiteral("m2");
    const Result<QList<IndexSearchHit>> hits = m_index->search(showsQuery(), &scoring);
    QVERIFY(hits.ok());
    QCOMPARE(hits.value().size(), 1);
    QCOMPARE(hits.value().first().name, QStringLiteral("mine.jpg"));
    QCOMPARE(scoring.otherRevision, 2);
}

void TestImageLike::aSearchCanBeCancelledWhileItScores()
{
    QList<std::tuple<QString, QList<float>, QString>> images;
    for (int i = 0; i < 3000; ++i)
        images.append({ QStringLiteral("img%1.jpg").arg(i), at(0.1), QStringLiteral("m1") });
    addImages(images);

    // Cancelled the first time it is asked, which is after the first chunk:
    // the condition the scoring checks, not a clock.
    int asked = 0;
    ImageLikeScoring scoring;
    scoring.vector = at(0);
    scoring.revision = QStringLiteral("m1");
    scoring.cancelled = [&asked] { return ++asked >= 1; };
    const Result<QList<IndexSearchHit>> hits = m_index->search(showsQuery(), &scoring);
    QVERIFY(hits.ok());
    QVERIFY(scoring.wasCancelled);
    QVERIFY(hits.value().isEmpty());
    QCOMPARE(asked, 1);
    QVERIFY2(scoring.vectorsRead < 3000, "the scoring stopped part of the way through");
}

void TestImageLike::theTaskEmbedsTheDescriptionAndHandsOverTheRanking()
{
    addImages({
        { QStringLiteral("far.jpg"), at(1.0), QStringLiteral("m1") },
        { QStringLiteral("close.jpg"), at(0.2), QStringLiteral("m1") },
        { QStringLiteral("old.jpg"), at(0.0), QStringLiteral("m0") },
    });
    TaskManager tasks;
    auto* task = new IndexSearchTask(m_index.get(), showsQuery());
    QString embedded;
    task->setImageLike(
        [&embedded](const QString& text, QList<float>* vector, QString*) {
            embedded = text;
            *vector = at(0);
            return true;
        },
        QStringLiteral("m1"), 0.3f);
    QSignalSpy ranking(task, &IndexSearchTask::rankingReady);
    tasks.submit(task);
    QVERIFY(waitForTask(task));
    QCOMPARE(task->state(), Task::State::Succeeded);
    QCOMPARE(embedded, QStringLiteral("pies na plaży"));
    QCOMPARE(ranking.size(), 1);
    const QStringList uris = ranking.first().at(0).toStringList();
    QCOMPARE(uris.size(), 2);
    QVERIFY(uris.first().endsWith(QStringLiteral("/close.jpg")));
    const QList<float> similarities = ranking.first().at(2).value<QList<float>>();
    QCOMPARE(similarities.size(), 2);
    QVERIFY(similarities.at(0) > similarities.at(1));
    QCOMPARE(task->otherRevision(), 1);

    // Without a model there is nothing to compare with, and the task says so.
    auto* bare = new IndexSearchTask(m_index.get(), showsQuery());
    tasks.submit(bare);
    QVERIFY(waitForTask(bare));
    QCOMPARE(bare->state(), Task::State::Failed);
    QVERIFY(bare->error().message.contains(QStringLiteral("image-search model")));
}

void TestImageLike::aHundredThousandVectorsAreScoredInTime()
{
    // The measurement MOLE-481 asked for, at the chosen model's dimension, on
    // one core. Run on request, because writing the fixture takes longer than
    // the rest of the suite: MOLE_MEASURE_IMAGE_SEARCH=1.
    if (qEnvironmentVariableIsEmpty("MOLE_MEASURE_IMAGE_SEARCH"))
        QSKIP("set MOLE_MEASURE_IMAGE_SEARCH=1 to measure");
    // A count other than a hundred thousand can be asked for by giving it.
    const int asked = qEnvironmentVariableIntValue("MOLE_MEASURE_IMAGE_SEARCH");
    const int kCount = asked > 1 ? asked - asked % 10000 : 100000;
    QElapsedTimer writing;
    writing.start();
    constexpr int kWide = 768;
    const Result<qint64> scan = m_index->beginScan(m_volume);
    QVERIFY(scan.ok());
    QRandomGenerator random(481);
    const auto unit = [&random] {
        QList<float> v(kWide);
        double length = 0;
        for (float& x : v) {
            x = static_cast<float>(random.generateDouble() * 2 - 1);
            length += double(x) * x;
        }
        for (float& x : v)
            x = static_cast<float>(x / std::sqrt(length));
        return v;
    };
    for (int from = 0; from < kCount; from += 10000) {
        QList<IndexedFile> rows;
        QList<DerivedResult> vectors;
        for (int i = from; i < from + 10000; ++i) {
            IndexedFile row;
            row.name = QStringLiteral("img%1.jpg").arg(i);
            row.parentPath = QStringLiteral("/photos");
            row.path = QStringLiteral("/photos/") + row.name;
            row.extension = QStringLiteral("jpg");
            row.size = 1000;
            row.modifiedEpoch = 1700000000;
            rows.append(row);
            DerivedResult result;
            result.volumeId = m_volume;
            result.path = row.path;
            result.size = row.size;
            result.modifiedEpoch = row.modifiedEpoch;
            result.kind = DerivedKind::Vector;
            result.revision = QStringLiteral("m1");
            result.vector = unit();
            vectors.append(result);
        }
        QVERIFY(m_index->insertBatch(m_volume, scan.value(), rows).ok());
        if (from + 10000 >= kCount)
            QVERIFY(m_index->commitScan(m_volume, scan.value(), QDateTime::currentDateTime(), ScanOptions {}).ok());
        QVERIFY(m_index->writeDerived(vectors).ok());
    }

    qInfo("wrote the fixture in %lld ms", writing.elapsed());
    ImageLikeScoring scoring;
    scoring.vector = unit();
    scoring.revision = QStringLiteral("m1");
    scoring.threshold = -1; // every one of them kept as a candidate for the top 500
    QElapsedTimer timer;
    timer.start();
    const Result<QList<IndexSearchHit>> hits = m_index->search(showsQuery(), &scoring);
    const qint64 elapsed = timer.elapsed();
    QVERIFY(hits.ok());
    QCOMPARE(scoring.vectorsRead, kCount);
    QCOMPARE(hits.value().size(), 500);
    qInfo("scored %d vectors of %d dimensions in %lld ms", kCount, kWide, elapsed);
    QVERIFY2(elapsed < 2000, "over the two seconds that would make a vector index worth its cost");
}

MOLE_TEST_MAIN(TestImageLike)
#include "tst_ImageLike.moc"
