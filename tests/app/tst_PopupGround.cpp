#include "support/PaintedGround.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/Palette.h"

#include "core/CoreMetaTypes.h"

#include <QGuiApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <memory>

using namespace mole;
using namespace mole::test;

/// That a list or a menu has something behind it.
///
/// The style paints the ground of a popup through a layer effect, and a layer effect
/// is a shader: where the scene is drawn without a GPU -- a virtual machine, a remote
/// desktop, every picture in the guide, and this suite -- the ground is not painted
/// at all, and whatever is underneath reads straight through the entries. So this
/// looks at the pixels, and not at a property that says what was meant to be there.
/// The dialogs have the same question asked in tst_DrivesDialog. See MOLE-552 and
/// MOLE-559.
class TestPopupGround : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aPopupIsPaintedFromEdgeToEdge_data();
    void aPopupIsPaintedFromEdgeToEdge();

private:
    /// Brings the named popup up over something that is not its own colour, or
    /// answers nothing when it cannot.
    QObject* open(const QString& name);
    /// The row a list draws lit from edge to edge, in window coordinates.
    static QRect litRow(const QObject* popup);

    std::unique_ptr<QmlAppHarness> m_harness;
};

void TestPopupGround::init()
{
    m_harness = std::make_unique<QmlAppHarness>();
    QString error;
    QVERIFY2(m_harness->start({}, &error), qPrintable(error));
    // Rows behind the popup, so that a ground which is not there shows something.
    for (int i = 0; i < 40; ++i)
        QVERIFY(
            m_harness->writeFile(QStringLiteral("behind-the-popup-%1.txt").arg(i, 2, 10, QLatin1Char('0'))));
    m_harness->app()->triggerAction(QStringLiteral("mole.view.refresh"));
    m_harness->settle();
}

void TestPopupGround::cleanup()
{
    m_harness.reset();
}

QObject* TestPopupGround::open(const QString& name)
{
    QObject* popup = nullptr;
    if (name == QLatin1String("searchScope")) {
        // A picker, and its list is the control's own popup.
        if (m_harness->app()->openFeatureTab(QStringLiteral("mole.livesearch")) < 0)
            return nullptr;
        QQuickItem* more = m_harness->item(QStringLiteral("advancedArea"));
        if (!more || !more->setProperty("visible", true))
            return nullptr;
        m_harness->settle();
        QQuickItem* picker = m_harness->item(name);
        popup = picker ? picker->property("popup").value<QObject*>() : nullptr;
    } else {
        if (name == QLatin1String("searchScopeMenu")) {
            if (m_harness->app()->openFeatureTab(QStringLiteral("mole.livesearch")) < 0)
                return nullptr;
        } else if (name == QLatin1String("ribbonOverflowMenu")) {
            m_harness->window()->resize(520, 700);
            m_harness->app()->setRibbonShown(true);
        }
        m_harness->settle();
        popup = m_harness->object(name);
    }
    if (!popup)
        return nullptr;

    const bool asked = name == QLatin1String("notificationPopup")
        ? QMetaObject::invokeMethod(popup, "show", Q_ARG(QVariant, QStringLiteral("Something was said")))
        : QMetaObject::invokeMethod(popup, "open");
    // `opened` and not `visible`: a popup is visible from the first frame of the
    // transition it grows in with, at nine tenths of its size.
    if (!asked || !m_harness->until([popup] { return popup->property("opened").toBool(); }))
        return nullptr;
    m_harness->settle();
    return popup;
}

QRect TestPopupGround::litRow(const QObject* popup)
{
    const auto* list = popup->property("contentItem").value<QQuickItem*>();
    const auto* row = list ? list->property("currentItem").value<QQuickItem*>() : nullptr;
    return row ? QRectF(row->mapToScene(QPointF(0, 0)), QSizeF(row->width(), row->height())).toAlignedRect()
               : QRect();
}

void TestPopupGround::aPopupIsPaintedFromEdgeToEdge_data()
{
    QTest::addColumn<QString>("name");
    QTest::newRow("a picker's list") << QStringLiteral("searchScope");
    QTest::newRow("the search's scope menu") << QStringLiteral("searchScopeMenu");
    QTest::newRow("the ribbon's overflow menu") << QStringLiteral("ribbonOverflowMenu");
    QTest::newRow("the application menu") << QStringLiteral("appMenu");
    QTest::newRow("a toast") << QStringLiteral("notificationPopup");
}

void TestPopupGround::aPopupIsPaintedFromEdgeToEdge()
{
    QFETCH(QString, name);
    QObject* popup = open(name);
    QVERIFY(popup);
    const QRect frame = popupFrame(popup);
    QVERIFY2(frame.width() > 60 && frame.height() > 30,
        qPrintable(QStringLiteral("%1x%2").arg(frame.width()).arg(frame.height())));
    const QRect lit = litRow(popup);

    const auto look = [&](const QString& theme) {
        m_harness->app()->setTheme(theme);
        m_harness->settle();
        const QImage shot = m_harness->window()->grabWindow();
        return shot.isNull() ? QStringLiteral("nothing was grabbed")
                             : gapInTheGround(shot, frame, m_harness->app()->colour()->panel(), lit);
    };
    for (const QString& theme : Palette::themeNames()) {
        const QString gap = look(theme);
        QVERIFY2(gap.isEmpty(), qPrintable(theme + QStringLiteral(": ") + gap));
    }

    // And with it gone the same pixels are something else, or none of the above
    // could have failed.
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QVERIFY(m_harness->until([popup] { return !popup->property("visible").toBool(); }));
    for (const QString& theme : Palette::themeNames())
        QVERIFY2(!look(theme).isEmpty(),
            qPrintable(theme + QStringLiteral(": the window behind is the same colour")));
}

// The style the application runs with: a menu's rows are the style's own.
int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Mole"));
    app.setApplicationName(QStringLiteral("mole-tests"));
    QQuickStyle::setStyle(QStringLiteral("Material"));
    registerCoreMetaTypes();
    TestPopupGround testObject;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_PopupGround.moc"
