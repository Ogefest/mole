#include "support/MoleTestMain.h"
#include "support/TestSupport.h"
#include "support/VisionBuild.h"

#include "core/index/IndexDatabase.h"
#include "core/index/ScanTask.h"
#include "core/tasks/TaskManager.h"
#include "core/search/SearchQuery.h"
#include "core/vfs/backends/LocalFileSystem.h"
#include "core/vision/ModelManifest.h"
#include "core/vision/ModelStore.h"
#include "sdk/ScanReaders.h"
#include "sdk/VisionModuleLoader.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>

using namespace mole;
using namespace mole::test;

namespace {

const QString kTiny = QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/tiny");

/// Installs a tiny model into `models` the way ModelDownloadTask leaves one:
/// its files beside an entry.json naming each with its size and hash.
bool install(const QString& models, const QString& family, const QString& revision, const QStringList& files,
    const QJsonObject& parameters)
{
    const QString directory = QDir(models).filePath(revision);
    if (!QDir().mkpath(directory))
        return false;
    QJsonArray listed;
    for (const QString& name : files) {
        const QString from = QDir(kTiny + QLatin1Char('/') + family).filePath(name);
        if (!QFile::copy(from, QDir(directory).filePath(name)))
            return false;
        QFile file(from);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const QByteArray bytes = file.readAll();
        listed.append(QJsonObject {
            { QStringLiteral("name"), name },
            { QStringLiteral("size"), bytes.size() },
            { QStringLiteral("sha256"),
                QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) },
            { QStringLiteral("sources"), QJsonArray {} },
        });
    }
    const QJsonObject entry {
        { QStringLiteral("role"),
            family == QLatin1String("siglip2") ? modelManifest::imageSearchRole() : modelManifest::imageTextRole() },
        { QStringLiteral("family"), family },
        { QStringLiteral("revision"), revision },
        { QStringLiteral("title"), QStringLiteral("A tiny %1").arg(family) },
        { QStringLiteral("files"), listed },
        { QStringLiteral("parameters"), parameters },
    };
    QFile out(QDir(directory).filePath(QStringLiteral("entry.json")));
    return out.open(QIODevice::WriteOnly) && out.write(QJsonDocument(entry).toJson()) > 0;
}

QByteArray png(const QImage& image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

QImage page(int width, int height, bool ink)
{
    QImage image(width, height, QImage::Format_RGB888);
    image.fill(Qt::white);
    if (ink) {
        QPainter painter(&image);
        painter.fillRect(QRect(20, 20, width - 60, 14), Qt::black);
    }
    return image;
}

} // namespace

/// A scan asked to read images, with the real vision module and the tiny graphs
/// standing in for the models: what is written for which file, and what is not.
/// Skips where this build has no module. See MOLE-478.
class TestImageScan : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void aScanWithBothOptionsDescribesEveryImageAndNothingElse();
    void thePhotographsAnswerTheirDescriptionsThroughTheIndex();

private:
    QTemporaryDir m_models;
};

void TestImageScan::initTestCase()
{
    QVERIFY(m_models.isValid());
    QVERIFY(install(m_models.path(), QStringLiteral("ppocr"), QStringLiteral("ppocr-tiny-1"),
        { QStringLiteral("det.onnx"), QStringLiteral("rec.onnx"), QStringLiteral("rec.yml") },
        QJsonObject { { QStringLiteral("detection"), QStringLiteral("det.onnx") },
            { QStringLiteral("recognition"), QStringLiteral("rec.onnx") },
            { QStringLiteral("dictionary"), QStringLiteral("rec.yml") }, { QStringLiteral("minConfidence"), 0.5 } }));
    QVERIFY(install(m_models.path(), QStringLiteral("siglip2"), QStringLiteral("siglip2-tiny-1"),
        { QStringLiteral("vision.onnx"), QStringLiteral("text.onnx"), QStringLiteral("tokenizer.model") },
        QJsonObject { { QStringLiteral("image"), QStringLiteral("vision.onnx") },
            { QStringLiteral("text"), QStringLiteral("text.onnx") },
            { QStringLiteral("tokenizer"), QStringLiteral("tokenizer.model") }, { QStringLiteral("dimension"), 4 } }));
    QCOMPARE(ModelStore(m_models.path()).installed().size(), 2);
    // Where applyScanOptions() looks, the way MOLE_INDEX_PATH moves the index.
    qputenv("MOLE_MODELS_PATH", m_models.path().toLocal8Bit());
}

void TestImageScan::aScanWithBothOptionsDescribesEveryImageAndNothingElse()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY2(visionModule::isAvailable(), qPrintable(visionModule::current().reason));

    TempTree tree;
    QVERIFY(tree.writeFile(QStringLiteral("shots/line.png"), png(page(320, 120, true))));
    QVERIFY(tree.writeFile(QStringLiteral("shots/blank.png"), png(page(300, 200, false))));
    // An image by its contents, whatever it is called: saved with no suffix.
    QVERIFY(tree.writeFile(QStringLiteral("shots/capture"), png(page(320, 120, true))));
    // And not one, whatever it is called.
    QVERIFY(tree.writeFile(QStringLiteral("shots/fake.png"), QByteArray("this is a text file\n")));
    QVERIFY(tree.writeFile(QStringLiteral("shots/notes.txt"), QByteArray("prezentacja wyniki\n")));
    // Too small to hold text or to be worth describing.
    QVERIFY(tree.writeFile(QStringLiteral("shots/icon.png"), png(page(32, 32, false))));

    QTemporaryDir indexDir;
    IndexDatabase index(QDir(indexDir.path()).filePath(QStringLiteral("index.sqlite")));
    QVERIFY(index.open().ok());
    TaskManager tasks;
    const VfsUri root = tree.rootUri();
    auto fs = std::make_shared<LocalFileSystem>();
    auto* task = new ScanTask(fs, root, QStringLiteral("shots"), &index);
    ScanOptions options;
    options.imageText = true;
    options.imageSearch = true;
    applyScanOptions(*task, options, PluginServices {}, fs, root);
    tasks.submit(task);
    QVERIFY(waitForTask(task, 60000));
    QCOMPARE(task->state(), Task::State::Succeeded);

    const IndexVolume volume = index.volumes().value().first();
    QVERIFY(volume.scan->imageText);
    QVERIFY(volume.scan->imageSearch);
    const auto path = [&](const QString& name) { return root.path() + QStringLiteral("/shots/") + name; };

    // A transcript for each image, and the tiny recogniser reads a bar of ink as
    // "x"; an image with no text has an empty one, which is a result.
    QCOMPARE(index.transcript(volume.id, path(QStringLiteral("line.png"))).value(), std::optional<QString>(QStringLiteral("x")));
    QCOMPARE(index.transcript(volume.id, path(QStringLiteral("capture"))).value(), std::optional<QString>(QStringLiteral("x")));
    QCOMPARE(index.transcript(volume.id, path(QStringLiteral("blank.png"))).value(), std::optional<QString>(QString()));
    // A vector for each image, of the model's four dimensions.
    const QList<DerivedVector> vectors = index.vectors(volume.id,
        { path(QStringLiteral("line.png")), path(QStringLiteral("capture")), path(QStringLiteral("blank.png")) },
        QStringLiteral("siglip2-tiny-1")).value();
    QCOMPARE(vectors.size(), 3);
    for (const DerivedVector& vector : vectors)
        QCOMPARE(vector.dimension, 4);

    // And nothing for anything else.
    for (const QString& name : { QStringLiteral("fake.png"), QStringLiteral("notes.txt"), QStringLiteral("icon.png") }) {
        QVERIFY2(!index.transcript(volume.id, path(name)).value().has_value(), qPrintable(name));
        QVERIFY2(index.vectors(volume.id, { path(name) }, QStringLiteral("siglip2-tiny-1")).value().isEmpty(), qPrintable(name));
    }
    QCOMPARE(task->imagesRead(), 3);
    QCOMPARE(task->imagesDescribed(), 3);

    // While the scan ran, the models were held: none could be removed under it.
    // Afterwards they are free again.
    QVERIFY(!ModelStore(m_models.path()).isHeld(QStringLiteral("ppocr-tiny-1")));
}

void TestImageScan::thePhotographsAnswerTheirDescriptionsThroughTheIndex()
{
    // MOLE-481's end to end: the photographs scanned with the real image-search
    // model, and each description in Polish, English and German asked through
    // IndexDatabase::search() -- the path `shows:` takes -- with the model's own
    // threshold. ADR-0108 records recall@5 100% and recall@1 at least 96%.
    const QString directory = qEnvironmentVariable("MOLE_TEST_MODELS");
    if (directory.isEmpty())
        QSKIP("MOLE_TEST_MODELS names no directory of installed models");
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY2(visionModule::isAvailable(), qPrintable(visionModule::current().reason));
    const std::optional<InstalledModel> model = ModelStore(directory).forRole(modelManifest::imageSearchRole());
    QVERIFY(model);

    const QDir photos(QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/photos"));
    QFile queriesFile(photos.filePath(QStringLiteral("queries.json")));
    QVERIFY(queriesFile.open(QIODevice::ReadOnly));
    const QJsonObject queries = QJsonDocument::fromJson(queriesFile.readAll()).object();

    QTemporaryDir indexDir;
    IndexDatabase index(QDir(indexDir.path()).filePath(QStringLiteral("index.sqlite")));
    QVERIFY(index.open().ok());
    TaskManager tasks;
    const VfsUri root = VfsUri::fromLocalPath(photos.absolutePath());
    auto fs = std::make_shared<LocalFileSystem>();
    auto* task = new ScanTask(fs, root, QStringLiteral("photos"), &index);
    ScanOptions options;
    options.imageSearch = true;
    qputenv("MOLE_MODELS_PATH", directory.toLocal8Bit());
    applyScanOptions(*task, options, PluginServices {}, fs, root);
    tasks.submit(task);
    QVERIFY(waitForTask(task, 300000));
    qputenv("MOLE_MODELS_PATH", m_models.path().toLocal8Bit());
    QCOMPARE(task->state(), Task::State::Succeeded);
    QCOMPARE(task->imagesDescribed(), queries.size());

    QString error;
    std::unique_ptr<VisionSession> session = visionModule::open(*model, 4, &error);
    QVERIFY2(session, qPrintable(error));
    const float threshold = static_cast<float>(model->entry.parameters.value(QStringLiteral("threshold")).toDouble());
    for (const QString language : { QStringLiteral("pl"), QStringLiteral("en"), QStringLiteral("de") }) {
        int first = 0;
        int five = 0;
        for (const QString& name : queries.keys()) {
            SearchQuery query;
            query.addIfSet(SearchPredicate::imageLike(queries.value(name).toObject().value(language).toString()));
            ImageLikeScoring scoring;
            QVERIFY2(session->embedText(query.predicates.first().text, &scoring.vector, &error), qPrintable(error));
            scoring.revision = model->entry.revision;
            scoring.threshold = threshold;
            const Result<QList<IndexSearchHit>> hits = index.search(query, &scoring);
            QVERIFY(hits.ok());
            QCOMPARE(scoring.otherRevision, 0);
            const QString wanted = name + QStringLiteral(".jpg");
            for (int rank = 0; rank < hits.value().size() && rank < 5; ++rank) {
                if (hits.value().at(rank).name == wanted) {
                    first += rank == 0;
                    ++five;
                }
            }
        }
        qInfo("%s through the index: recall@1 %d/%d, recall@5 %d/%d", qPrintable(language), first,
            int(queries.size()), five, int(queries.size()));
        QCOMPARE(five, int(queries.size()));
        QVERIFY(first * 100 >= 96 * queries.size());
    }
}

MOLE_TEST_MAIN(TestImageScan)
#include "tst_ImageScan.moc"
