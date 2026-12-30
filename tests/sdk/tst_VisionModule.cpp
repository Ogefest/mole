#include "support/MoleTestMain.h"
#include "support/TestSupport.h"
#include "support/VisionBuild.h"

#include "core/vision/ModelManifest.h"
#include "core/vision/ModelStore.h"
#include "sdk/VisionModuleLoader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include "SentencePiece.h"

#include <cmath>

using namespace mole;

namespace {

const QString kTiny = QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/tiny");

/// An installed model over files in `directory`, as ModelStore would hand one to
/// a scan.
InstalledModel model(const QString& family, const QString& directory, const QJsonObject& parameters)
{
    InstalledModel installed;
    installed.entry.role
        = family == QLatin1String("siglip2") ? modelManifest::imageSearchRole() : modelManifest::imageTextRole();
    installed.entry.family = family;
    installed.entry.revision = family + QStringLiteral("-tiny");
    installed.entry.title = QStringLiteral("A tiny %1").arg(family);
    installed.entry.parameters = parameters;
    installed.directory = directory;
    return installed;
}

InstalledModel tinyOcr()
{
    return model(QStringLiteral("ppocr"), kTiny + QStringLiteral("/ppocr"),
        QJsonObject {
            { QStringLiteral("detection"), QStringLiteral("det.onnx") },
            { QStringLiteral("recognition"), QStringLiteral("rec.onnx") },
            { QStringLiteral("dictionary"), QStringLiteral("rec.yml") },
            { QStringLiteral("minConfidence"), 0.5 },
        });
}

InstalledModel tinySearch()
{
    return model(QStringLiteral("siglip2"), kTiny + QStringLiteral("/siglip2"),
        QJsonObject {
            { QStringLiteral("image"), QStringLiteral("vision.onnx") },
            { QStringLiteral("text"), QStringLiteral("text.onnx") },
            { QStringLiteral("tokenizer"), QStringLiteral("tokenizer.model") },
            { QStringLiteral("imageSize"), 224 },
            { QStringLiteral("textLength"), 64 },
            { QStringLiteral("dimension"), 4 },
        });
}

double degreesAlong(const VisionTextLine& line)
{
    const QPointF along = line.corners.at(1) - line.corners.at(0);
    double d = std::atan2(along.y(), along.x()) * 180 / M_PI;
    while (d > 90)
        d -= 180;
    while (d <= -90)
        d += 180;
    return d;
}

int levenshtein(const QList<uint>& a, const QList<uint>& b)
{
    QList<int> previous(b.size() + 1);
    for (int j = 0; j <= b.size(); ++j)
        previous[j] = j;
    for (int i = 1; i <= a.size(); ++i) {
        QList<int> current(b.size() + 1);
        current[0] = i;
        for (int j = 1; j <= b.size(); ++j)
            current[j] = std::min({ previous[j] + 1, current[j - 1] + 1, previous[j - 1] + (a[i - 1] != b[j - 1]) });
        previous = current;
    }
    return previous.last();
}

} // namespace

/// The vision module: loading it, refusing the ones that must be refused, and the
/// two families through the boundary. On tiny graphs whose answers are known by
/// construction, so nothing here downloads anything; with MOLE_TEST_MODELS
/// naming a models directory, the real models are held to the numbers ADR-0108
/// measured on the committed fixtures. See MOLE-477 and ADR-0111.
class TestVisionModule : public QObject
{
    Q_OBJECT

private slots:
    void withNoModuleVisionIsUnavailableAndSaysWhy();
    void aFileThatIsNotAModuleIsRefusedWithTheLoadersWords();
    void aModuleBuiltAgainstANewerQtIsRefused();
    void aModuleSpeakingAnotherInterfaceIsRefused();
    void theLoadersMessagesAreTurnedIntoReasons();
    void aSessionGetsAFewThreadsAndNeverAll();

    void theModuleLoadsWithTheRuntimeBesideIt();
    void barsOfInkAreReadAsLinesInReadingOrder();
    void aTiltedLineIsReadAlongItsAxis();
    void aTallPictureIsReadInTilesAndEveryLineOnce();
    void aPictureAndTextAreDescribedAsTheGraphsSay();
    void aFamilyTheModuleDoesNotImplementIsSaidByName();
    void aSessionRefusesTheOtherRolesQuestion();

    void theRealModelsReproduceTheAdrsNumbers();

private:
    /// The module this build has, or nothing when it could not be loaded, which is
    /// said once.
    const visionModule::State* module();
    std::unique_ptr<VisionSession> open(const InstalledModel& installed, QString* error = nullptr);
};

const visionModule::State* TestVisionModule::module()
{
    static const visionModule::State state = [] {
        visionModule::State loaded = visionModule::loadFrom({ QStringLiteral(MOLE_TEST_VISION_MODULE) });
        if (!loaded.loaded)
            qWarning("the vision module this build made is not usable: %s", qPrintable(loaded.reason));
        return loaded;
    }();
    return state.loaded ? &state : nullptr;
}

std::unique_ptr<VisionSession> TestVisionModule::open(const InstalledModel& installed, QString* error)
{
    const visionModule::State* state = module();
    if (!state)
        return {};
    const QJsonObject entry = installed.entry.toJson();
    QString why;
    std::unique_ptr<VisionSession> session(state->open(&entry, &installed.directory, 1, &why));
    if (error)
        *error = why;
    return session;
}

void TestVisionModule::withNoModuleVisionIsUnavailableAndSaysWhy()
{
    const visionModule::State state = visionModule::loadFrom({ QStringLiteral("/nonexistent/mole-vision.so") });
    QVERIFY(!state.loaded);
    QVERIFY(!state.open);
    QVERIFY2(state.reason.startsWith(QStringLiteral("this build has no vision module")), qPrintable(state.reason));
}

void TestVisionModule::aFileThatIsNotAModuleIsRefusedWithTheLoadersWords()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("mole-vision.so"));
    QFile fake(path);
    QVERIFY(fake.open(QIODevice::WriteOnly));
    fake.write("this is not a shared object");
    fake.close();
    const visionModule::State state = visionModule::loadFrom({ path });
    QVERIFY(!state.loaded);
    QVERIFY2(state.reason.startsWith(QStringLiteral("it could not be loaded")), qPrintable(state.reason));
}

void TestVisionModule::aModuleBuiltAgainstANewerQtIsRefused()
{
    const visionModule::State state = visionModule::loadFrom({ QStringLiteral(MOLE_TEST_FAKE_VISION_NEWER_QT) });
    QVERIFY(!state.loaded);
    QVERIFY2(state.reason.contains(QStringLiteral("built for a newer system")), qPrintable(state.reason));
}

void TestVisionModule::aModuleSpeakingAnotherInterfaceIsRefused()
{
    const visionModule::State state = visionModule::loadFrom({ QStringLiteral(MOLE_TEST_FAKE_VISION_OTHER_ABI) });
    QVERIFY(!state.loaded);
    QVERIFY2(state.reason.contains(QStringLiteral("different Mole")), qPrintable(state.reason));
}

void TestVisionModule::theLoadersMessagesAreTurnedIntoReasons()
{
    QVERIFY(visionModule::explainLoadFailure(
        QStringLiteral("libonnxruntime.so.1: cannot open shared object file: No such file or directory"))
                .startsWith(QStringLiteral("the ONNX Runtime library that belongs beside it is missing")));
    QVERIFY(visionModule::explainLoadFailure(QStringLiteral("version `GLIBCXX_3.4.34' not found"))
                .startsWith(QStringLiteral("it was built for a newer system")));
    QVERIFY(visionModule::explainLoadFailure(QStringLiteral("libQt6Gui.so.6: cannot open shared object file"))
                .startsWith(QStringLiteral("a library it needs is not installed")));
}

void TestVisionModule::aSessionGetsAFewThreadsAndNeverAll()
{
    const int threads = visionModule::defaultThreads();
    QVERIFY(threads >= 1 && threads <= 4);
    QVERIFY(threads <= std::max(1, QThread::idealThreadCount() / 2));
}

void TestVisionModule::theModuleLoadsWithTheRuntimeBesideIt()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    // Found through the module's own RPATH of $ORIGIN: the build tree has no
    // absolute path to the runtime in it, so this is what an install does.
    QCOMPARE(module()->runtimeVersion, QStringLiteral(MOLE_TEST_ONNXRUNTIME_VERSION));
    QVERIFY(QFileInfo::exists(QFileInfo(module()->path).dir().filePath(QStringLiteral("libonnxruntime.so.1"))));
}

void TestVisionModule::barsOfInkAreReadAsLinesInReadingOrder()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    QString error;
    std::unique_ptr<VisionSession> session = open(tinyOcr(), &error);
    QVERIFY2(session, qPrintable(error));

    // The tiny detector sees ink; the tiny recogniser reads a run of ink as "x".
    QImage page(420, 200, QImage::Format_RGB888);
    page.fill(Qt::white);
    QPainter painter(&page);
    painter.fillRect(QRect(40, 30, 220, 16), Qt::black); // a line on its own
    painter.fillRect(QRect(260, 122, 120, 16), Qt::black); // right of the next band, a little lower
    painter.fillRect(QRect(40, 120, 150, 16), Qt::black); // left of it
    painter.end();

    QList<VisionTextLine> lines;
    QVERIFY2(session->readText(page, &lines, &error), qPrintable(error));
    QCOMPARE(lines.size(), 3);
    for (const VisionTextLine& line : lines) {
        QCOMPARE(line.text, QStringLiteral("x"));
        QVERIFY(line.confidence > 0.9f);
        QCOMPARE(line.corners.size(), 4);
    }
    // Top first, then the band left to right.
    QVERIFY(lines.at(0).corners.at(0).y() < 40);
    QVERIFY(lines.at(1).corners.at(0).x() < 60);
    QVERIFY(lines.at(2).corners.at(0).x() > 240);
    // And each rectangle holds the ink it was read from.
    const QRectF first = QPolygonF(lines.at(0).corners.toVector()).boundingRect();
    QVERIFY2(first.contains(QRectF(40, 30, 220, 16)), qPrintable(QStringLiteral("%1,%2 %3x%4").arg(first.x()).arg(first.y()).arg(first.width()).arg(first.height())));
}

void TestVisionModule::aTiltedLineIsReadAlongItsAxis()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    std::unique_ptr<VisionSession> session = open(tinyOcr());
    QVERIFY(session);
    QImage page(400, 300, QImage::Format_RGB888);
    page.fill(Qt::white);
    QPainter painter(&page);
    painter.translate(200, 150);
    painter.rotate(20);
    painter.fillRect(QRectF(-120, -8, 240, 16), Qt::black);
    painter.end();

    QList<VisionTextLine> lines;
    QString error;
    QVERIFY2(session->readText(page, &lines, &error), qPrintable(error));
    QCOMPARE(lines.size(), 1);
    QCOMPARE(lines.first().text, QStringLiteral("x"));
    QVERIFY2(std::abs(degreesAlong(lines.first()) - 20) < 1.5, qPrintable(QString::number(degreesAlong(lines.first()))));
}

void TestVisionModule::aTallPictureIsReadInTilesAndEveryLineOnce()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    std::unique_ptr<VisionSession> session = open(tinyOcr());
    QVERIFY(session);
    // Nine times as tall as it is wide, with a line every 50 pixels -- some of
    // them in the overlap between two tiles, which must not be read twice.
    QImage page(200, 1800, QImage::Format_RGB888);
    page.fill(Qt::white);
    QPainter painter(&page);
    int drawn = 0;
    for (int y = 20; y + 16 < 1800; y += 50, ++drawn)
        painter.fillRect(QRect(30, y, 140, 16), Qt::black);
    painter.end();

    QList<VisionTextLine> lines;
    QString error;
    QVERIFY2(session->readText(page, &lines, &error), qPrintable(error));
    QCOMPARE(lines.size(), drawn);
    for (int i = 1; i < lines.size(); ++i)
        QVERIFY(lines.at(i).corners.at(0).y() > lines.at(i - 1).corners.at(0).y());
}

void TestVisionModule::aPictureAndTextAreDescribedAsTheGraphsSay()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    QString error;
    std::unique_ptr<VisionSession> session = open(tinySearch(), &error);
    QVERIFY2(session, qPrintable(error));

    QFile file(kTiny + QStringLiteral("/expected.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject expected = QJsonDocument::fromJson(file.readAll()).object();

    // A plain colour scales to the same plain colour, so the expected vector is
    // exact whatever the scaling.
    const QJsonObject images = expected.value(QStringLiteral("images")).toObject();
    QVERIFY(images.size() >= 4);
    for (auto it = images.constBegin(); it != images.constEnd(); ++it) {
        const QJsonArray rgb = it.value().toObject().value(QStringLiteral("rgb")).toArray();
        QImage picture(300, 200, QImage::Format_RGB888);
        picture.fill(QColor(rgb.at(0).toInt(), rgb.at(1).toInt(), rgb.at(2).toInt()));
        QList<float> vector;
        QVERIFY2(session->embedImage(picture, &vector, &error), qPrintable(error));
        const QJsonArray want = it.value().toObject().value(QStringLiteral("vector")).toArray();
        QCOMPARE(vector.size(), want.size());
        for (int i = 0; i < vector.size(); ++i)
            QVERIFY2(std::abs(vector.at(i) - want.at(i).toDouble()) < 1e-3, qPrintable(it.key()));
    }

    const QJsonObject texts = expected.value(QStringLiteral("texts")).toObject();
    QVERIFY(texts.size() >= 7);
    for (auto it = texts.constBegin(); it != texts.constEnd(); ++it) {
        QList<float> vector;
        QVERIFY2(session->embedText(it.key(), &vector, &error), qPrintable(error));
        const QJsonArray want = it.value().toArray();
        for (int i = 0; i < vector.size(); ++i)
            QVERIFY2(std::abs(vector.at(i) - want.at(i).toDouble()) < 1e-5, qPrintable(it.key()));
    }
}

void TestVisionModule::aFamilyTheModuleDoesNotImplementIsSaidByName()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    QString error;
    QVERIFY(!open(model(QStringLiteral("florence"), kTiny, {}), &error));
    QCOMPARE(error, QStringLiteral("this build cannot use a model of family florence"));
    // And files that are not there are said as that, not as a crash.
    InstalledModel missing = tinyOcr();
    missing.directory = QStringLiteral("/nonexistent");
    QVERIFY(!open(missing, &error));
    QVERIFY2(error.contains(QStringLiteral("/nonexistent")), qPrintable(error));
}

void TestVisionModule::aSessionRefusesTheOtherRolesQuestion()
{
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    std::unique_ptr<VisionSession> reader = open(tinyOcr());
    std::unique_ptr<VisionSession> describer = open(tinySearch());
    QVERIFY(reader && describer);
    QImage picture(10, 10, QImage::Format_RGB888);
    picture.fill(Qt::white);
    QList<float> vector;
    QList<VisionTextLine> lines;
    QString error;
    QVERIFY(!reader->embedImage(picture, &vector, &error));
    QVERIFY(!reader->embedText(QStringLiteral("x"), &vector, &error));
    QVERIFY(!describer->readText(picture, &lines, &error));
    QVERIFY(!error.isEmpty());
}

void TestVisionModule::theRealModelsReproduceTheAdrsNumbers()
{
    const QString directory = qEnvironmentVariable("MOLE_TEST_MODELS");
    if (directory.isEmpty())
        QSKIP("MOLE_TEST_MODELS names no directory of installed models");
    MOLE_SKIP_WITHOUT_VISION();
    QVERIFY(module());
    const ModelStore store(directory);
    const std::optional<InstalledModel> ocr = store.forRole(modelManifest::imageTextRole());
    const std::optional<InstalledModel> search = store.forRole(modelManifest::imageSearchRole());
    QVERIFY2(ocr && search, "MOLE_TEST_MODELS must hold one model of each role");

    QString error;
    const visionModule::State* state = module();
    const auto openReal = [&](const InstalledModel& installed) {
        const QJsonObject entry = installed.entry.toJson();
        return std::unique_ptr<VisionSession>(state->open(&entry, &installed.directory, 4, &error));
    };

    // Text: CER over the twelve fixtures, at most 0.5% -- ADR-0108 measured
    // 0.21%, and the margin is for Qt's scaling against Pillow's.
    std::unique_ptr<VisionSession> reader = openReal(*ocr);
    QVERIFY2(reader, qPrintable(error));
    const QDir texts(QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/text"));
    qint64 characters = 0;
    qint64 errors = 0;
    for (const QString& name : texts.entryList({ QStringLiteral("*.png") })) {
        QFile truthFile(texts.filePath(name.chopped(4) + QStringLiteral(".txt")));
        QVERIFY(truthFile.open(QIODevice::ReadOnly));
        const QString truth = QString::fromUtf8(truthFile.readAll()).simplified();
        QList<VisionTextLine> lines;
        QVERIFY2(reader->readText(QImageReader(texts.filePath(name)).read(), &lines, &error), qPrintable(error));
        QStringList read;
        for (const VisionTextLine& line : lines)
            read << line.text;
        const QString got = read.join(QLatin1Char(' ')).simplified();
        const int wrong = levenshtein(truth.toUcs4(), got.toUcs4());
        qInfo("%s: %d errors in %d characters", qPrintable(name), wrong, int(truth.toUcs4().size()));
        characters += truth.toUcs4().size();
        errors += wrong;
    }
    const double cer = double(errors) / characters;
    qInfo("character error rate %.2f%%", cer * 100);
    QVERIFY2(cer <= 0.005, qPrintable(QStringLiteral("CER %1%").arg(cer * 100)));

    // The tokenizer, against the ids Hugging Face's tokenizers gives.
    QFile tokensFile(QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/siglip2-tokens.json"));
    QVERIFY(tokensFile.open(QIODevice::ReadOnly));
    const QJsonObject tokens = QJsonDocument::fromJson(tokensFile.readAll()).object();
    QFile model(QDir(search->directory).filePath(search->entry.parameters.value(QStringLiteral("tokenizer")).toString()));
    QVERIFY(model.open(QIODevice::ReadOnly));
    vision::SentencePiece tokenizer;
    QVERIFY2(tokenizer.load(model.readAll(), &error), qPrintable(error));
    QVERIFY(tokens.size() >= 75);
    for (auto it = tokens.constBegin(); it != tokens.constEnd(); ++it) {
        QList<qint64> want;
        for (const QJsonValue& id : it.value().toArray())
            want.append(id.toInteger());
        QCOMPARE(tokenizer.encode(it.key(), 64), want);
    }

    // Images: recall@5 100% and recall@1 at least 96% in every language.
    std::unique_ptr<VisionSession> describer = openReal(*search);
    QVERIFY2(describer, qPrintable(error));
    const QDir photos(QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/photos"));
    QFile queriesFile(photos.filePath(QStringLiteral("queries.json")));
    QVERIFY(queriesFile.open(QIODevice::ReadOnly));
    const QJsonObject queries = QJsonDocument::fromJson(queriesFile.readAll()).object();
    QStringList names = queries.keys();
    names.sort();
    QList<QList<float>> pictures;
    for (const QString& name : names) {
        QList<float> vector;
        QVERIFY2(describer->embedImage(QImageReader(photos.filePath(name + QStringLiteral(".jpg"))).read(), &vector, &error),
            qPrintable(error));
        pictures.append(vector);
    }
    const auto score = [](const QList<float>& a, const QList<float>& b) {
        double dot = 0;
        for (int i = 0; i < a.size(); ++i)
            dot += double(a[i]) * b[i];
        return dot;
    };
    const double threshold = search->entry.parameters.value(QStringLiteral("threshold")).toDouble();
    int matchingAbove = 0;
    int matching = 0;
    for (const QString language : { QStringLiteral("pl"), QStringLiteral("en"), QStringLiteral("de") }) {
        int first = 0;
        int five = 0;
        for (int i = 0; i < names.size(); ++i) {
            const QString query = queries.value(names[i]).toObject().value(language).toString();
            QVERIFY2(tokens.contains(query), qPrintable(query));
            QList<float> vector;
            QVERIFY2(describer->embedText(query, &vector, &error), qPrintable(error));
            QList<QPair<double, int>> ranked;
            for (int j = 0; j < pictures.size(); ++j)
                ranked.append({ score(pictures[j], vector), j });
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            int rank = 0;
            while (ranked[rank].second != i)
                ++rank;
            first += rank == 0;
            five += rank < 5;
            ++matching;
            matchingAbove += score(pictures[i], vector) >= threshold;
        }
        qInfo("%s: recall@1 %d/%d, recall@5 %d/%d", qPrintable(language), first, int(names.size()), five, int(names.size()));
        QCOMPARE(five, int(names.size()));
        QVERIFY(first >= int(std::ceil(0.96 * names.size())));
    }
    qInfo("%d of %d matching pairs at or above the threshold %.3f", matchingAbove, matching, threshold);
    QVERIFY(matchingAbove >= int(std::ceil(0.95 * matching)));
}

MOLE_TEST_MAIN(TestVisionModule)
#include "tst_VisionModule.moc"
