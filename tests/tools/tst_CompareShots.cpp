#include "support/MoleTestMain.h"

#include <QDir>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <functional>

/// What counts as the same picture, asked of the program that decides it.
///
/// Both halves matter. Too strict, and a picture is rewritten every time it is taken
/// although nobody can see a difference; too lenient, and a digit that changed goes
/// into the guide unseen. So every case that has to pass has one beside it that must
/// not. See ADR-0063, ADR-0120 and MOLE-563.
class TestCompareShots : public QObject
{
    Q_OBJECT

private slots:
    void aPictureIsJudgedTheWayAnEyeWould_data();
    void aPictureIsJudgedTheWayAnEyeWould();
    void withoutAReachAPixelIsComparedWithItsOwnPlace();
    void aPictureOfAnotherSizeIsAChange();

private:
    using Paint = std::function<void(QPainter&)>;

    /// Paints a picture on the guide's own dark ground.
    static QImage picture(const Paint& paint, const QSize& size = QSize(120, 40));
    /// Writes the two pictures out and says what the program makes of them, as its exit
    /// code: 0 for the same, 1 for changed.
    static int judge(const QImage& before, const QImage& after, const QStringList& arguments);
};

QImage TestCompareShots::picture(const Paint& paint, const QSize& size)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor(0x15, 0x19, 0x22));
    QPainter painter(&image);
    painter.setPen(QColor(0xe6, 0xe6, 0xe6));
    paint(painter);
    return image;
}

int TestCompareShots::judge(const QImage& before, const QImage& after, const QStringList& arguments)
{
    const QTemporaryDir directory;
    const QDir root(directory.path());
    if (!root.mkpath(QStringLiteral("before")) || !root.mkpath(QStringLiteral("after"))
        || !before.save(root.filePath(QStringLiteral("before/one.png")))
        || !after.save(root.filePath(QStringLiteral("after/one.png"))))
        return -1;
    QProcess program;
    program.start(QStringLiteral(MOLE_COMPARE_SHOTS),
        QStringList { root.filePath(QStringLiteral("before")), root.filePath(QStringLiteral("after")) }
            + arguments);
    if (!program.waitForFinished() || program.exitStatus() != QProcess::NormalExit)
        return -1;
    return program.exitCode();
}

namespace {

/// A letter drawn by hand, because the fonts a machine has are not what is asked here.
/// `at` may be a fraction of a pixel, which is where a floating label comes to rest. One
/// shape, so that no pixel is painted over twice.
void letterE(QPainter& painter, qreal at)
{
    QPainterPath letter;
    letter.setFillRule(Qt::WindingFill);
    letter.addRect(QRectF(at, 10, 1.4, 9));
    for (const int bar : { 10, 14, 18 })
        letter.addRect(QRectF(at, bar, 6, 1.2));
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillPath(letter, painter.pen().color());
}

/// Two digits a clock changes between, at the size of the guide's smallest text.
void one(QPainter& painter, int at)
{
    painter.drawLine(at + 3, 10, at + 3, 18);
}

void seven(QPainter& painter, int at)
{
    painter.drawLine(at, 10, at + 5, 10);
    painter.drawLine(at + 5, 10, at + 2, 18);
}

} // namespace

void TestCompareShots::aPictureIsJudgedTheWayAnEyeWould_data()
{
    QTest::addColumn<QImage>("before");
    QTest::addColumn<QImage>("after");
    QTest::addColumn<int>("verdict");

    const QImage nothing = picture([](QPainter&) { });
    const QImage letter = picture([](QPainter& p) { letterE(p, 20); });
    QTest::newRow("the same") << letter << letter << 0;
    QTest::newRow("a letter a third of a pixel along")
        << letter << picture([](QPainter& p) { letterE(p, 20.35); }) << 0;
    QTest::newRow("a letter a whole pixel along")
        << letter << picture([](QPainter& p) { letterE(p, 21); }) << 0;
    QTest::newRow("a letter three pixels along")
        << letter << picture([](QPainter& p) { letterE(p, 23); }) << 1;
    QTest::newRow("one digit for another")
        << picture([](QPainter& p) { one(p, 20); }) << picture([](QPainter& p) { seven(p, 20); }) << 1;

    // Both ways round, because what has gone is missing from only one of the two.
    const QImage hairline = picture([](QPainter& p) { p.drawLine(0, 20, 119, 20); });
    QTest::newRow("a hairline that has gone") << hairline << nothing << 1;
    QTest::newRow("a hairline that has come") << nothing << hairline << 1;

    // Flat colour has nothing beside it to match, so this is what it always was.
    QTest::newRow("a ground eight levels lighter")
        << nothing << picture([](QPainter& p) { p.fillRect(0, 0, 120, 40, QColor(0x1d, 0x21, 0x2a)); }) << 0;
    QTest::newRow("a ground nine levels lighter")
        << nothing << picture([](QPainter& p) { p.fillRect(0, 0, 120, 40, QColor(0x1e, 0x22, 0x2b)); }) << 1;
}

void TestCompareShots::aPictureIsJudgedTheWayAnEyeWould()
{
    QFETCH(QImage, before);
    QFETCH(QImage, after);
    QFETCH(int, verdict);
    // The numbers both callers use, `make guide-images` and check-screenshots.sh.
    QCOMPARE(judge(before, after,
                 { QStringLiteral("--tolerance"), QStringLiteral("8"), QStringLiteral("--pixels"),
                     QStringLiteral("0"), QStringLiteral("--reach"), QStringLiteral("1") }),
        verdict);
}

void TestCompareShots::withoutAReachAPixelIsComparedWithItsOwnPlace()
{
    QCOMPARE(
        judge(picture([](QPainter& p) { letterE(p, 20); }), picture([](QPainter& p) { letterE(p, 21); }), {}),
        1);
}

void TestCompareShots::aPictureOfAnotherSizeIsAChange()
{
    const Paint nothing = [](QPainter&) { };
    QCOMPARE(judge(picture(nothing), picture(nothing, QSize(121, 40)),
                 { QStringLiteral("--reach"), QStringLiteral("1") }),
        1);
}

MOLE_TEST_MAIN(TestCompareShots)
#include "tst_CompareShots.moc"
