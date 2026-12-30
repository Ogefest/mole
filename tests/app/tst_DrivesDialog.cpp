#include "support/MoleTestMain.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/Palette.h"

#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>
#include <cstdlib>
#include <memory>

using namespace mole;
using namespace mole::test;

/// What the drives dialog looks like laid out: a ground under all of it, a list
/// whose names sit beside their ticks, and a form with one arrangement. What the
/// dialog *does* is walked through in tst_Walkthrough. See MOLE-552.
class TestDrivesDialog : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aDialogIsPaintedFromItsTitleToItsFooter_data();
    void aDialogIsPaintedFromItsTitleToItsFooter();
    void aDriveNameSitsBesideItsTickAndIsShortenedWhenItIsLong();
    void aDiskIsNotDrawnAsTheDriveBeingEdited();
    void theOneButtonStandsAtTheEdge();
    void everyFieldOfTheFormHasItsLabelOnTheSameSide();
    void theControlsFollowTheFormRatherThanTheBottomOfTheDialog();

private:
    /// Opens the dialog and waits for it to have finished growing.
    QObject* open(const QString& name);
    /// The rectangle the dialog covers, in window coordinates.
    QRectF frameOf(QObject* dialog) const;
    /// Points the form at a kind of drive, the way choosing one does.
    void showForm(QObject* dialog, const QString& factory, const QString& variant);

    std::unique_ptr<QmlAppHarness> m_harness;
};

void TestDrivesDialog::init()
{
    m_harness = std::make_unique<QmlAppHarness>();
    QString error;
    QVERIFY2(m_harness->start({}, &error), qPrintable(error));
    // Rows behind the dialog, so that a ground which is not there shows something.
    for (int i = 0; i < 30; ++i)
        QVERIFY(m_harness->writeFile(QStringLiteral("behind-the-dialog-%1.txt").arg(i, 2, 10, QLatin1Char('0'))));
    m_harness->app()->triggerAction(QStringLiteral("mole.view.refresh"));
    m_harness->settle();
}

void TestDrivesDialog::cleanup()
{
    m_harness.reset();
}

QObject* TestDrivesDialog::open(const QString& name)
{
    QObject* dialog = m_harness->object(name);
    if (!dialog || !QMetaObject::invokeMethod(dialog, "open"))
        return nullptr;
    // `opened` and not `visible`: a dialog is visible from the first frame of the
    // transition it grows in with, at nine tenths of its size.
    if (!m_harness->until([dialog] { return dialog->property("opened").toBool(); }))
        return nullptr;
    m_harness->settle();
    return dialog;
}

QRectF TestDrivesDialog::frameOf(QObject* dialog) const
{
    const auto* content = dialog->property("contentItem").value<QQuickItem*>();
    const QQuickItem* frame = content ? content->parentItem() : nullptr;
    return frame ? QRectF(frame->mapToScene(QPointF(0, 0)), QSizeF(frame->width(), frame->height()))
                 : QRectF();
}

void TestDrivesDialog::showForm(QObject* dialog, const QString& factory, const QString& variant)
{
    dialog->setProperty("factory", factory);
    dialog->setProperty("variant", variant);
    m_harness->settle();
}

namespace {

/// The same colour, give or take the rounding of a renderer putting a frame
/// together: a busy machine has been seen one step out on one channel. What shows
/// through a dialog with no ground is a dozen steps away and more.
bool isGround(const QColor& seen, const QColor& ground)
{
    constexpr int kRounding = 2;
    return std::abs(seen.red() - ground.red()) <= kRounding
        && std::abs(seen.green() - ground.green()) <= kRounding
        && std::abs(seen.blue() - ground.blue()) <= kRounding;
}

} // namespace

/// The style paints a dialog's ground through a layer effect, and a layer effect
/// is a shader: where the scene is drawn without a GPU -- a virtual machine, a
/// remote desktop, every picture in the guide -- the ground is not painted at all
/// and the listing reads straight through the middle of the dialog. The two bands
/// that *were* painted, the title's and the footer's, were each a shape of their
/// own. So this looks at the pixels, and not at a property that says what was
/// meant to be there.
void TestDrivesDialog::aDialogIsPaintedFromItsTitleToItsFooter_data()
{
    QTest::addColumn<QString>("name");
    QTest::newRow("drives") << QStringLiteral("drivesDialog");
    QTest::newRow("compress") << QStringLiteral("compressDialog");
    QTest::newRow("keyboard") << QStringLiteral("shortcutDialog");
    QTest::newRow("about") << QStringLiteral("aboutDialog");
}

void TestDrivesDialog::aDialogIsPaintedFromItsTitleToItsFooter()
{
    QFETCH(QString, name);
    QObject* dialog = open(name);
    QVERIFY(dialog);

    for (const QString& theme : Palette::themeNames()) {
        m_harness->app()->setTheme(theme);
        m_harness->settle();
        const QColor ground = m_harness->app()->colour()->panel();
        const QRect frame = frameOf(dialog).toRect();
        QVERIFY(frame.width() > 100 && frame.height() > 100);
        const QImage shot = m_harness->window()->grabWindow();
        QVERIFY(!shot.isNull());

        // Down both margins, where no dialog draws anything of its own, from under
        // the top corner's curve to above the bottom one's.
        constexpr int kMargin = 4;
        constexpr int kCurve = 30;
        for (const int x : { frame.left() + kMargin, frame.right() - kMargin }) {
            for (int y = frame.top() + kCurve; y <= frame.bottom() - kCurve; ++y) {
                const QColor seen = shot.pixelColor(x, y);
                QVERIFY2(isGround(seen, ground),
                    qPrintable(QStringLiteral("%1: at %2,%3 of a %4x%5 dialog the ground is %6, not %7")
                                   .arg(theme)
                                   .arg(x - frame.left())
                                   .arg(y - frame.top())
                                   .arg(frame.width())
                                   .arg(frame.height())
                                   .arg(seen.name(), ground.name())));
            }
        }
        // And across the bottom edge: the footer is the dialog's shape, so the
        // ground begins as far in from the left as from the right -- a pixel or two
        // apart is the edge being smoothed, and a band beside the panel is more.
        for (const int up : { 2, 4, 6, 9 }) {
            const auto startsAt = [&shot, &frame, &ground, up](int edge, int step) {
                int inset = 0;
                while (inset < kCurve
                    && !isGround(shot.pixelColor(edge + step * inset, frame.bottom() - up), ground))
                    ++inset;
                return inset;
            };
            const int left = startsAt(frame.left(), 1);
            const int right = startsAt(frame.right(), -1);
            QVERIFY2(left < kCurve && std::abs(left - right) <= 2,
                qPrintable(QStringLiteral("%1: %2 up, the footer begins %3 in on the left and %4 on the right")
                               .arg(theme)
                               .arg(up)
                               .arg(left)
                               .arg(right)));
        }
    }
}

void TestDrivesDialog::aDriveNameSitsBesideItsTickAndIsShortenedWhenItIsLong()
{
    const QString longName
        = QStringLiteral("The archive of every project from the old office, scanned and sorted by year");
    QVERIFY(m_harness->app()->saveDrive(QStringLiteral("long"), longName, QStringLiteral("archive"),
        QString(), QString(), { { QStringLiteral("path"), QStringLiteral("/nowhere.zip") } }));
    QVERIFY(open(QStringLiteral("drivesDialog")));

    const QList<QQuickItem*> names = m_harness->items(QStringLiteral("driveRowName"));
    QVERIFY2(names.size() >= 3, qPrintable(QStringLiteral("%1 rows").arg(names.size())));
    bool longSeen = false;
    for (QQuickItem* name : names) {
        QQuickItem* column = name->parentItem();
        QQuickItem* row = column->parentItem();
        QVERIFY(column && row);
        const QString text = name->property("text").toString();
        // The whole of what the row has left for it, which is also what lets a
        // long one be shortened instead of pushing the row.
        QCOMPARE(name->width(), column->width());
        QQuickItem* tick = QmlAppHarness::itemIn(row, QStringLiteral("driveShownTick"));
        QVERIFY(tick);
        const double gap = name->mapToItem(row, QPointF(0, 0)).x()
            - tick->mapToItem(row, QPointF(tick->width(), 0)).x();
        QVERIFY2(gap >= 0 && gap <= 12,
            qPrintable(QStringLiteral("%1 starts %2 from its tick").arg(text).arg(gap)));
        QVERIFY2(tick->width() <= 40, qPrintable(QStringLiteral("the tick is %1 wide").arg(tick->width())));
        for (QQuickItem* inRow : row->childItems()) {
            if (inRow->isVisible())
                QVERIFY2(inRow->x() + inRow->width() <= row->width() + 0.5, qPrintable(text));
        }
        if (text == longName) {
            longSeen = true;
            QVERIFY2(name->property("truncated").toBool(), "a name with no room for it is shortened");
        }
    }
    QVERIFY(longSeen);
}

/// A disk the machine found has no configuration and so no id, and neither has the
/// form while a drive is being added: the two compared equal, and the dialog opened
/// with every detected volume painted as the selected row.
void TestDrivesDialog::aDiskIsNotDrawnAsTheDriveBeingEdited()
{
    QVERIFY(m_harness->app()->saveDrive(QStringLiteral("mine"), QStringLiteral("Mine"),
        QStringLiteral("archive"), QString(), QString(),
        { { QStringLiteral("path"), QStringLiteral("/nowhere.zip") } }));
    QObject* dialog = open(QStringLiteral("drivesDialog"));
    QVERIFY(dialog);
    const QColor selection = m_harness->app()->colour()->selection();
    const auto selected = [this, selection] {
        QStringList names;
        for (QQuickItem* row : m_harness->items(QStringLiteral("driveRow"))) {
            if (row->property("color").value<QColor>() == selection)
                names.append(row->property("displayName").toString());
        }
        return names;
    };
    QVERIFY(m_harness->items(QStringLiteral("driveRow")).size() >= 3);
    QCOMPARE(selected(), QStringList());

    const QVariantMap configured = m_harness->app()->driveConfiguration(QStringLiteral("mine"));
    QVERIFY(QMetaObject::invokeMethod(dialog, "startEditing", Q_ARG(QVariant, QVariant(configured))));
    m_harness->settle();
    QCOMPARE(selected(), QStringList { QStringLiteral("Mine") });
}

/// A dialog with one way out hides the acting button, and the list the buttons are
/// laid out in went on keeping its place.
void TestDrivesDialog::theOneButtonStandsAtTheEdge()
{
    QObject* dialog = open(QStringLiteral("drivesDialog"));
    QVERIFY(dialog);
    QQuickItem* close = m_harness->item(QStringLiteral("dialogReject"));
    QVERIFY(close && close->isVisible());
    const QRectF frame = frameOf(dialog);
    const double gap = frame.right() - close->mapToScene(QPointF(close->width(), 0)).x();
    QVERIFY2(gap >= 0 && gap <= 24, qPrintable(QStringLiteral("Close is %1 from the edge").arg(gap)));
}

/// `Kind`, `Name` and `Folder` had their label beside the field and everything the
/// backend asked for had it above, in another size: one form, laid out two ways.
void TestDrivesDialog::everyFieldOfTheFormHasItsLabelOnTheSameSide()
{
    QObject* dialog = open(QStringLiteral("drivesDialog"));
    QVERIFY(dialog);

    int formsSeen = 0;
    for (const QVariant& entry : m_harness->app()->driveKinds()) {
        const QVariantMap kind = entry.toMap();
        if (!kind.value(QStringLiteral("available")).toBool())
            continue;
        showForm(dialog, kind.value(QStringLiteral("factory")).toString(),
            kind.value(QStringLiteral("variant")).toString());

        QSet<int> columns;
        QSet<int> sizes;
        QStringList seen;
        for (QQuickItem* label : m_harness->items(QStringLiteral("driveFormLabel"))) {
            if (!label->isVisible() || label->height() <= 0)
                continue;
            seen.append(label->property("text").toString());
            columns.insert(qRound(label->mapToScene(QPointF(0, 0)).x()));
            sizes.insert(label->property("font").value<QFont>().pixelSize());
        }
        QVERIFY2(seen.size() >= 4, qPrintable(seen.join(QStringLiteral(", "))));
        QVERIFY2(columns.size() == 1, qPrintable(seen.join(QStringLiteral(", "))));
        QCOMPARE(sizes, QSet<int> { m_harness->app()->secondaryTextSize() });

        // Above the field, which starts in the same column as its label.
        for (const QString& field :
            { QStringLiteral("driveKindPicker"), QStringLiteral("driveNameField"), QStringLiteral("driveRootField") }) {
            QQuickItem* item = m_harness->item(field);
            QVERIFY2(item && item->isVisible(), qPrintable(field));
            QCOMPARE(qRound(item->mapToScene(QPointF(0, 0)).x()), *columns.constBegin());
        }
        ++formsSeen;
    }
    QVERIFY(formsSeen >= 4);
}

void TestDrivesDialog::theControlsFollowTheFormRatherThanTheBottomOfTheDialog()
{
    QObject* dialog = open(QStringLiteral("drivesDialog"));
    QVERIFY(dialog);
    // One field of its own, which is the form that ended half way down.
    showForm(dialog, QStringLiteral("archive"), QString());

    QQuickItem* fields = m_harness->item(QStringLiteral("driveFieldRepeater"));
    QQuickItem* save = m_harness->item(QStringLiteral("saveDriveButton"));
    QVERIFY(fields && save);
    QVERIFY(fields->property("count").toInt() > 0);
    double end = 0;
    for (QQuickItem* row : fields->property("contentItem").value<QQuickItem*>()->childItems()) {
        if (row->isVisible())
            end = std::max(end, row->mapToScene(QPointF(0, row->height())).y());
    }
    const double gap = save->mapToScene(QPointF(0, 0)).y() - end;
    QVERIFY2(gap >= 0 && gap <= 32,
        qPrintable(QStringLiteral("Save is %1 below the last field").arg(gap)));
}

MOLE_TEST_MAIN_GUI(TestDrivesDialog)

#include "tst_DrivesDialog.moc"
