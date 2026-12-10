#include "support/MoleTestMain.h"
#include "support/TestSupport.h"

#include "ImageTensor.h"
#include "OcrGeometry.h"
#include "OcrText.h"
#include "SentencePiece.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTest>

#include <cmath>
#include <vector>

using namespace mole::vision;

namespace {

/// A probability map with `value` inside a rectangle of `w` by `h` centred at
/// (cx, cy) and turned by `degrees`, and 0 outside.
std::vector<float> mapWithBar(int width, int height, double cx, double cy, double w, double h, double degrees,
    float value = 0.95f)
{
    std::vector<float> map(size_t(width) * height, 0.0f);
    const double a = degrees * M_PI / 180;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const double dx = x + 0.5 - cx;
            const double dy = y + 0.5 - cy;
            const double along = dx * std::cos(a) + dy * std::sin(a);
            const double across = -dx * std::sin(a) + dy * std::cos(a);
            if (std::abs(along) <= w / 2 && std::abs(across) <= h / 2)
                map[size_t(y) * width + x] = value;
        }
    }
    return map;
}

double degreesOf(const OrientedBox& box)
{
    double d = std::atan2(box.uy, box.ux) * 180 / M_PI;
    // An axis has no direction: 200 degrees is the same line as 20.
    while (d > 90)
        d -= 180;
    while (d <= -90)
        d += 180;
    return d;
}

} // namespace

/// The parts of the vision module that need no runtime: where text is in a
/// probability map, cutting a line out along its axis, reading order, CTC, the
/// dictionary, the tokenizer and images into tensors. Each against an answer
/// known by construction. See ADR-0108 for the rules and MOLE-477.
class TestVisionAlgorithms : public QObject
{
    Q_OBJECT

private slots:
    void aStraightBarIsOneBoxWhereItIs();
    void aTiltedBarIsABoxAlongItsOwnAxis();
    void aWeakOrTinyComponentIsDropped();
    void twoBarsAreTwoBoxes();
    void aTallPictureIsCutIntoTilesThatOwnEveryRowOnce();
    void linesAreReadTopToBottomAndLeftToRightWithinABand();
    void aLineIsCutAlongItsAxis();
    void aBoxTallerThanWideIsReadAcrossItsLongSide();
    void theDictionaryIsReadByTheRuleTheAdrChecked();
    void aDictionaryEntryOfTwoCharactersIsRefused();
    void ctcCollapsesRepeatsAndDropsBlanks();
    void theTokenizerMergesByScoreAndFallsBackToBytes();
    void aFileThatIsNotATokenizerIsRefused();
    void aTensorIsInTheChannelOrderAskedForAndPadded();
};

void TestVisionAlgorithms::aStraightBarIsOneBoxWhereItIs()
{
    const std::vector<float> map = mapWithBar(200, 100, 100, 50, 120, 20, 0);
    const QList<OrientedBox> boxes = boxesFromMap(map.data(), 200, 100, DetectionParameters {});
    QCOMPARE(boxes.size(), 1);
    const OrientedBox& box = boxes.first();
    QVERIFY(std::abs(box.cx - 100) < 0.6);
    QVERIFY(std::abs(box.cy - 50) < 0.6);
    QVERIFY(std::abs(degreesOf(box)) < 0.5);
    // 120 by 20 measured from pixel edges, then grown on every side by
    // w h 1.5 / (2 (w + h)) = 120 * 20 * 1.5 / 280.
    const double grow = 120.0 * 20 * 1.5 / 280;
    QVERIFY2(std::abs(box.halfWidth - (60 + grow)) < 1.0, qPrintable(QString::number(box.halfWidth)));
    QVERIFY2(std::abs(box.halfHeight - (10 + grow)) < 1.0, qPrintable(QString::number(box.halfHeight)));
    QVERIFY(box.score > 0.9f);
}

void TestVisionAlgorithms::aTiltedBarIsABoxAlongItsOwnAxis()
{
    // What an axis-aligned box cannot do: at 25 degrees its rectangle would take
    // in the lines above and below.
    for (const double tilt : { 3.0, 12.0, 25.0, -18.0 }) {
        const std::vector<float> map = mapWithBar(300, 200, 150, 100, 200, 16, tilt);
        const QList<OrientedBox> boxes = boxesFromMap(map.data(), 300, 200, DetectionParameters {});
        QCOMPARE(boxes.size(), 1);
        QVERIFY2(std::abs(degreesOf(boxes.first()) - tilt) < 1.0,
            qPrintable(QStringLiteral("%1 measured as %2").arg(tilt).arg(degreesOf(boxes.first()))));
        QVERIFY(std::abs(boxes.first().cx - 150) < 1.0);
        QVERIFY(std::abs(boxes.first().cy - 100) < 1.0);
        QVERIFY(boxes.first().halfWidth > boxes.first().halfHeight * 5);
    }
}

void TestVisionAlgorithms::aWeakOrTinyComponentIsDropped()
{
    // Above the binary threshold and below the box threshold: noise.
    std::vector<float> map = mapWithBar(100, 60, 50, 30, 60, 10, 0, 0.45f);
    QVERIFY(boxesFromMap(map.data(), 100, 60, DetectionParameters {}).isEmpty());
    // Strong and two pixels on a side.
    map.assign(100 * 60, 0.0f);
    map[30 * 100 + 50] = map[30 * 100 + 51] = map[31 * 100 + 50] = map[31 * 100 + 51] = 0.99f;
    QVERIFY(boxesFromMap(map.data(), 100, 60, DetectionParameters {}).isEmpty());
}

void TestVisionAlgorithms::twoBarsAreTwoBoxes()
{
    std::vector<float> map = mapWithBar(200, 100, 60, 30, 80, 10, 0);
    const std::vector<float> second = mapWithBar(200, 100, 120, 75, 100, 12, 0);
    for (size_t i = 0; i < map.size(); ++i)
        map[i] = std::max(map[i], second[i]);
    QCOMPARE(boxesFromMap(map.data(), 200, 100, DetectionParameters {}).size(), 2);
}

void TestVisionAlgorithms::aTallPictureIsCutIntoTilesThatOwnEveryRowOnce()
{
    QCOMPARE(tilesFor(800, 1600).size(), 1);
    const QList<Tile> tiles = tilesFor(760, 4200);
    QVERIFY(tiles.size() > 5);
    QCOMPARE(tiles.first().top, 0);
    QCOMPARE(tiles.last().bottom, 4200);
    // Every row owned by exactly one tile, so a line in an overlap is read once.
    for (int row = 0; row < 4200; ++row) {
        int owners = 0;
        for (const Tile& tile : tiles)
            owners += tile.ownedFrom <= row && row < tile.ownedTo;
        QVERIFY2(owners == 1, qPrintable(QStringLiteral("row %1 has %2 owners").arg(row).arg(owners)));
    }
    for (const Tile& tile : tiles) {
        QVERIFY(tile.bottom - tile.top <= 760);
        QVERIFY(tile.top <= tile.ownedFrom && tile.ownedTo <= tile.bottom);
    }
}

void TestVisionAlgorithms::linesAreReadTopToBottomAndLeftToRightWithinABand()
{
    // Two bubbles on one row of a chat, the second a little lower, then a line
    // below: the band keeps the first two together and left to right.
    const QList<QRectF> bounds {
        QRectF(400, 12, 200, 20), // right, same band
        QRectF(20, 100, 300, 20), // the next line
        QRectF(20, 10, 300, 20), // left
    };
    QCOMPARE(readingOrder(bounds), (QList<int> { 2, 0, 1 }));
}

void TestVisionAlgorithms::aLineIsCutAlongItsAxis()
{
    QImage image(100, 60, QImage::Format_RGB888);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.fillRect(QRect(20, 20, 40, 10), Qt::black);
    painter.end();

    OrientedBox box;
    box.cx = 40;
    box.cy = 25;
    box.halfWidth = 25;
    box.halfHeight = 10;
    const QImage cut = cutAlong(image, box);
    QCOMPARE(cut.size(), QSize(50, 20));
    // The bar fills the middle of the cut and white surrounds it.
    QCOMPARE(QColor(cut.pixel(25, 10)), QColor(Qt::black));
    QCOMPARE(QColor(cut.pixel(1, 10)), QColor(Qt::white));
    QCOMPARE(QColor(cut.pixel(25, 1)), QColor(Qt::white));

    // The same bar seen through a box turned by 180 degrees is the bar upside
    // down: what was at the left is at the right.
    painter.begin(&image);
    painter.fillRect(QRect(20, 20, 5, 10), Qt::red);
    painter.end();
    OrientedBox turned = box;
    turned.ux = -1;
    turned.uy = 0;
    const QImage back = cutAlong(image, turned);
    QCOMPARE(QColor(back.pixel(47 - 5, 10)).red(), 255);
    QCOMPARE(QColor(back.pixel(7, 10)), QColor(Qt::black));
}

void TestVisionAlgorithms::aBoxTallerThanWideIsReadAcrossItsLongSide()
{
    QImage image(60, 100, QImage::Format_RGB888);
    image.fill(Qt::white);
    OrientedBox box;
    box.cx = 30;
    box.cy = 50;
    box.halfWidth = 8;
    box.halfHeight = 40;
    const QImage cut = cutAlong(image, box);
    QCOMPARE(cut.size(), QSize(80, 16));
}

void TestVisionAlgorithms::theDictionaryIsReadByTheRuleTheAdrChecked()
{
    const QByteArray yml = "Global:\n  model_name: x\nPostProcess:\n  name: CTCLabelDecode\n  character_dict:\n"
                           "  - '0'\n  - a\n  - ''''\n  - '\"'\n  - ż\n  - '#'\nNext: 1\n  - not this\n";
    QString error;
    const QStringList dictionary = parseDictionary(yml, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(dictionary, (QStringList { QStringLiteral("0"), QStringLiteral("a"), QStringLiteral("'"),
                             QStringLiteral("\""), QStringLiteral("ż"), QStringLiteral("#") }));

    QVERIFY(parseDictionary("Global:\n  x: 1\n", &error).isEmpty());
    QVERIFY(!error.isEmpty());
}

void TestVisionAlgorithms::aDictionaryEntryOfTwoCharactersIsRefused()
{
    QString error;
    QVERIFY(parseDictionary("PostProcess:\n  character_dict:\n  - a\n  - ab\n", &error).isEmpty());
    QVERIFY2(error.contains(QStringLiteral("ab")), qPrintable(error));
}

void TestVisionAlgorithms::ctcCollapsesRepeatsAndDropsBlanks()
{
    // Classes: blank, a, b, space. Steps: a a blank a b b space blank b.
    const QStringList dictionary { QStringLiteral("a"), QStringLiteral("b") };
    const int pick[] = { 1, 1, 0, 1, 2, 2, 3, 0, 2 };
    std::vector<float> probabilities(9 * 4, 0.01f);
    for (int t = 0; t < 9; ++t)
        probabilities[t * 4 + pick[t]] = 0.9f;
    const Decoded decoded = ctcDecode(probabilities.data(), 9, 4, dictionary);
    QCOMPARE(decoded.text, QStringLiteral("aab b"));
    QVERIFY(std::abs(decoded.confidence - 0.9f) < 1e-6f);
    // Nothing but blank is nothing, at no confidence.
    std::vector<float> blank(3 * 4, 0.0f);
    for (int t = 0; t < 3; ++t)
        blank[t * 4] = 1.0f;
    QCOMPARE(ctcDecode(blank.data(), 3, 4, dictionary).text, QString());
    QCOMPARE(ctcDecode(blank.data(), 3, 4, dictionary).confidence, 0.0f);
}

void TestVisionAlgorithms::theTokenizerMergesByScoreAndFallsBackToBytes()
{
    QFile model(QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/tiny/siglip2/tokenizer.model"));
    QVERIFY(model.open(QIODevice::ReadOnly));
    SentencePiece tokenizer;
    QString error;
    QVERIFY2(tokenizer.load(model.readAll(), &error), qPrintable(error));

    // The ids scripts/vision/make_tiny_fixtures.py computed with the Python
    // version of the same algorithm, which is held against Hugging Face's
    // tokenizers on the real model.
    QFile expected(QStringLiteral(MOLE_SOURCE_ROOT "/tests/data/vision/tiny/expected.json"));
    QVERIFY(expected.open(QIODevice::ReadOnly));
    const QJsonObject tokens = QJsonDocument::fromJson(expected.readAll()).object().value(QStringLiteral("tokens")).toObject();
    QVERIFY(tokens.size() >= 7);
    for (auto it = tokens.constBegin(); it != tokens.constEnd(); ++it) {
        QList<qint64> want;
        for (const QJsonValue& id : it.value().toArray())
            want.append(id.toInteger());
        QCOMPARE(tokenizer.encode(it.key(), 64), want);
    }
}

void TestVisionAlgorithms::aFileThatIsNotATokenizerIsRefused()
{
    SentencePiece tokenizer;
    QString error;
    QVERIFY(!tokenizer.load(QByteArray("\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", 11), &error));
    QVERIFY(!error.isEmpty());
    // A well-formed protobuf with pieces but no <eos>.
    QByteArray noEos;
    noEos.append("\x0a\x05\x0a\x01" "a" "\x18\x01", 7);
    QVERIFY(!tokenizer.load(noEos, &error));
    QVERIFY2(error.contains(QStringLiteral("<eos>")), qPrintable(error));
}

void TestVisionAlgorithms::aTensorIsInTheChannelOrderAskedForAndPadded()
{
    QImage image(2, 1, QImage::Format_RGB888);
    image.setPixelColor(0, 0, QColor(255, 0, 0));
    image.setPixelColor(1, 0, QColor(0, 0, 255));
    const std::array<float, 3> zero { 0, 0, 0 };
    const std::array<float, 3> one { 1, 1, 1 };

    // RGB: channel 0 is red.
    const std::vector<float> rgb = toTensor(image, ChannelOrder::Rgb, zero, one);
    QCOMPARE(rgb.size(), size_t(6));
    QCOMPARE(rgb[0], 1.0f); // red of the red pixel
    QCOMPARE(rgb[2 * 2 + 1], 1.0f); // blue of the blue pixel

    // BGR, with mean and deviation per tensor channel, padded to four columns.
    const std::vector<float> bgr = toTensor(image, ChannelOrder::Bgr, { 0.5f, 0, 0 }, { 0.5f, 1, 1 }, 4);
    QCOMPARE(bgr.size(), size_t(12));
    QCOMPARE(bgr[0], -1.0f); // blue of the red pixel: (0 - 0.5) / 0.5
    QCOMPARE(bgr[1], 1.0f); // blue of the blue pixel: (1 - 0.5) / 0.5
    QCOMPARE(bgr[2], 0.0f); // padding
    QCOMPARE(bgr[2 * 4 + 0], 1.0f); // red of the red pixel, in channel 2
}

MOLE_TEST_MAIN(TestVisionAlgorithms)
#include "tst_VisionAlgorithms.moc"
