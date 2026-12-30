#include "host/ActionRegistry.h"
#include "support/MoleTestMain.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/Palette.h"
#include "ui/models/CommandPaletteModel.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"

#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace mole;
using namespace mole::test;

/// View → Ribbon: every action as a row of buttons, drawn from the registry the
/// menu and the palette read. Everything here goes through the real window. See
/// MOLE-546.
class TestRibbon : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void isOffByDefaultAndTheWindowIsAsItWas();
    void holdsEveryActionTheMenuHoldsUnderTheSameSections();
    void aClickRunsTheActionTheMenuRuns();
    void theListingKeepsTheKeyboardAfterAClick();
    void inADualPaneTabAnOperationGoesToTheActivePane();
    void aButtonGreysOutWhenItsActionStopsApplying();
    void tickingManyRowsIsOneRefresh();
    void anActionAPluginRegistersAppearsWithNoChangeToQml();
    void theChoiceAndTheFoldSurviveARestart();
    void atANarrowWidthEverythingIsBehindTheOverflowButton();
    void theRibbonTheMenuAndThePaletteOfferTheSameActions();
    void whatIsUnderThePointerStandsOutInEveryTheme();
    void aCheckedEntryIsRecognisableWithoutHoveringIt();

private:
    QObject* ribbon() const { return m_harness->item(QStringLiteral("ribbon")); }
    /// The ids shown for the section at `index`, as buttons and behind the
    /// overflow button.
    QSet<QString> idsOnSection(int index);
    QQuickItem* buttonFor(const QString& id) const;
    int sectionIndex(const QString& title) const;
    QObject* paneController() const;

    std::unique_ptr<QmlAppHarness> m_harness;
};

void TestRibbon::init()
{
    m_harness = std::make_unique<QmlAppHarness>();
    QString error;
    QVERIFY2(m_harness->start({}, &error), qPrintable(error));
    QVERIFY(m_harness->writeFile(QStringLiteral("one.txt")));
    QVERIFY(m_harness->writeFile(QStringLiteral("two.txt")));
    QVERIFY(m_harness->makeDirs(QStringLiteral("empty")));
    m_harness->app()->triggerAction(QStringLiteral("mole.view.refresh"));
    QObject* pane = paneController();
    QVERIFY(pane);
    QVERIFY(m_harness->until([pane] {
        auto* files = pane->property("files").value<QAbstractItemModel*>();
        return files && files->rowCount() == 3;
    }));
}

void TestRibbon::cleanup()
{
    m_harness.reset();
}

QObject* TestRibbon::paneController() const
{
    QObject* tab = m_harness->app()->tabs()->currentController();
    return tab ? tab->property("activePane").value<QObject*>() : nullptr;
}

int TestRibbon::sectionIndex(const QString& title) const
{
    const QVariantList sections = m_harness->app()->buildMenu();
    for (int i = 0; i < sections.size(); ++i) {
        if (sections.at(i).toMap().value(QStringLiteral("title")).toString() == title)
            return i;
    }
    return -1;
}

QQuickItem* TestRibbon::buttonFor(const QString& id) const
{
    for (QQuickItem* button : m_harness->items(QStringLiteral("ribbonButton"))) {
        if (button->property("actionId").toString() == id && button->isVisible())
            return button;
    }
    return nullptr;
}

QSet<QString> TestRibbon::idsOnSection(int index)
{
    ribbon()->setProperty("currentSection", index);
    m_harness->settle();
    QSet<QString> ids;
    for (QQuickItem* button : m_harness->items(QStringLiteral("ribbonButton"))) {
        if (button->isVisible())
            ids.insert(button->property("actionId").toString());
    }
    // The overflow, as the body arranged it.
    if (QQuickItem* body = m_harness->item(QStringLiteral("ribbonBody"))) {
        const QVariantMap arranged = body->property("arranged").toMap();
        for (const QVariant& action : arranged.value(QStringLiteral("overflow")).toList())
            ids.insert(action.toMap().value(QStringLiteral("id")).toString());
    }
    return ids;
}

void TestRibbon::isOffByDefaultAndTheWindowIsAsItWas()
{
    QVERIFY(!m_harness->app()->ribbonShown());
    QVERIFY2(!ribbon(), "the ribbon was built while it is off");
    QQuickItem* loader = m_harness->item(QStringLiteral("ribbonLoader"));
    QVERIFY(loader);
    QCOMPARE(loader->height(), 0.0);
}

void TestRibbon::holdsEveryActionTheMenuHoldsUnderTheSameSections()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    m_harness->settle();

    const QVariantList sections = m_harness->app()->buildMenu();
    QCOMPARE(m_harness->items(QStringLiteral("ribbonTab")).size(), sections.size());
    for (int i = 0; i < sections.size(); ++i) {
        const QVariantMap section = sections.at(i).toMap();
        QSet<QString> expected;
        for (const QVariant& action : section.value(QStringLiteral("actions")).toList())
            expected.insert(action.toMap().value(QStringLiteral("id")).toString());
        QCOMPARE(idsOnSection(i), expected);
    }
}

void TestRibbon::aClickRunsTheActionTheMenuRuns()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("View")));
    m_harness->settle();

    QObject* tab = m_harness->app()->tabs()->currentController();
    QCOMPARE(tab->property("viewMode").toInt(), 0);
    QQuickItem* dual = buttonFor(QStringLiteral("mole.view.dualPane"));
    QVERIFY(dual);
    QVERIFY(m_harness->clickOn(dual));
    QVERIFY(m_harness->until([tab] { return tab->property("viewMode").toInt() == 1; }));
}

void TestRibbon::theListingKeepsTheKeyboardAfterAClick()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("View")));
    m_harness->settle();

    // Inside the file pane showing the active pane's listing, and nowhere in the
    // ribbon. Asked by ancestry rather than by item: refreshing rebuilds the
    // rows, so the row that held the keyboard is a new object afterwards.
    const auto keyboardIsInTheListing = [this] {
        QObject* pane = paneController();
        bool inPane = false;
        for (QQuickItem* at = m_harness->window()->activeFocusItem(); at; at = at->parentItem()) {
            if (at->objectName() == QLatin1String("ribbon"))
                return false;
            if (at->property("paneController").value<QObject*>() == pane)
                inPane = true;
        }
        return inPane;
    };
    QVERIFY(keyboardIsInTheListing());
    QQuickItem* refresh = buttonFor(QStringLiteral("mole.view.refresh"));
    QVERIFY(refresh);
    QVERIFY(m_harness->clickOn(refresh));
    m_harness->settle();
    QVERIFY2(keyboardIsInTheListing(), qPrintable(m_harness->focusChain()));
}

void TestRibbon::inADualPaneTabAnOperationGoesToTheActivePane()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    QObject* tab = m_harness->app()->tabs()->currentController();
    tab->setProperty("viewMode", 1);
    tab->setProperty("activePaneIndex", 1);
    m_harness->settle();
    QObject* active = tab->property("activePane").value<QObject*>();
    QVERIFY(active);
    QVERIFY(active != tab->property("otherPane").value<QObject*>());
    QMetaObject::invokeMethod(active, "navigateTo", Q_ARG(QString, m_harness->fixtureUri()));
    QVERIFY(m_harness->until([active] {
        auto* files = active->property("files").value<QAbstractItemModel*>();
        return files && files->rowCount() > 0;
    }));
    QMetaObject::invokeMethod(active, "cursorToEnd");
    m_harness->settle();

    QSignalSpy asked(m_harness->app(), &AppController::paneOperationRequested);
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("Operations")));
    m_harness->settle();
    QQuickItem* copy = buttonFor(QStringLiteral("mole.ops.copy"));
    QVERIFY(copy);
    QVERIFY(m_harness->clickOn(copy));
    QVERIFY(m_harness->until([&asked] { return asked.count() == 1; }));
    QCOMPARE(asked.first().at(0).value<QObject*>(), active);
    QCOMPARE(asked.first().at(1).toString(), QStringLiteral("copy"));
}

void TestRibbon::aButtonGreysOutWhenItsActionStopsApplying()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("Operations")));
    m_harness->settle();
    QQuickItem* remove = buttonFor(QStringLiteral("mole.ops.delete"));
    QVERIFY(remove);
    QVERIFY(remove->isEnabled());

    // Somewhere with nothing to delete, and the ribbon not reopened.
    QMetaObject::invokeMethod(
        paneController(), "navigateTo", Q_ARG(QString, m_harness->fixtureUri() + QStringLiteral("/empty")));
    QVERIFY(m_harness->until([this] {
        QQuickItem* button = buttonFor(QStringLiteral("mole.ops.delete"));
        return button && !button->isEnabled();
    }));
}

void TestRibbon::tickingManyRowsIsOneRefresh()
{
    for (int i = 0; i < 60; ++i)
        QVERIFY(m_harness->writeFile(QStringLiteral("many-%1.txt").arg(i)));
    m_harness->app()->triggerAction(QStringLiteral("mole.view.refresh"));
    QObject* pane = paneController();
    auto* files = pane->property("files").value<FileListModel*>();
    QVERIFY(files);
    QVERIFY(m_harness->until([files] { return files->rowCount() == 63; }));
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    m_harness->settle();

    const int before = m_harness->app()->actionsRevision();
    for (int row = 0; row < files->rowCount(); ++row)
        files->toggleSelected(row);
    m_harness->settle();
    QCOMPARE(m_harness->app()->actionsRevision(), before + 1);
}

void TestRibbon::anActionAPluginRegistersAppearsWithNoChangeToQml()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("Workflows")));
    m_harness->settle();

    MenuAction action;
    action.id = QStringLiteral("org.example.hello");
    action.section = MenuAction::Section::Workflows;
    action.title = QStringLiteral("Hello");
    action.icon = QStringLiteral("puzzle");
    action.group = QStringLiteral("Analyse");
    bool ran = false;
    action.trigger = [&ran] { ran = true; };
    QVERIFY(m_harness->app()->actions()->addAction(std::move(action)));

    QVERIFY(m_harness->until([this] { return buttonFor(QStringLiteral("org.example.hello")) != nullptr; }));
    QVERIFY(m_harness->clickOn(buttonFor(QStringLiteral("org.example.hello"))));
    QVERIFY(m_harness->until([&ran] { return ran; }));
}

void TestRibbon::theChoiceAndTheFoldSurviveARestart()
{
    m_harness->app()->setRibbonShown(true);
    m_harness->app()->setRibbonCollapsed(true);
    QString error;
    QVERIFY2(m_harness->restart(&error), qPrintable(error));
    QVERIFY(m_harness->app()->ribbonShown());
    QVERIFY(m_harness->app()->ribbonCollapsed());
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    QVERIFY(ribbon()->property("collapsed").toBool());
    QVERIFY2(!buttonFor(QStringLiteral("mole.file.closeTab")), "a folded ribbon still showed its buttons");
}

void TestRibbon::atANarrowWidthEverythingIsBehindTheOverflowButton()
{
    m_harness->window()->resize(520, 700);
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    const int operations = sectionIndex(QStringLiteral("Operations"));
    QSet<QString> expected;
    for (const QVariant& action :
        m_harness->app()->buildMenu().at(operations).toMap().value(QStringLiteral("actions")).toList())
        expected.insert(action.toMap().value(QStringLiteral("id")).toString());

    QCOMPARE(idsOnSection(operations), expected);
    QQuickItem* overflow = m_harness->item(QStringLiteral("ribbonOverflow"));
    QVERIFY(overflow);
    QVERIFY2(overflow->isVisible(), "at this width something has to be behind the overflow button");
}

/// The three views of the registry, held to one another in one place. The menu
/// is the reference; the ribbon shows every entry it shows; the palette shows
/// the ones that can run now, because offering a greyed-out entry in a list of
/// things to do is what it was built not to do. A fourth view of the registry
/// is added here. See MOLE-547.
void TestRibbon::theRibbonTheMenuAndThePaletteOfferTheSameActions()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    m_harness->settle();

    QSet<QString> menu;
    QSet<QString> runnable;
    const QVariantList sections = m_harness->app()->buildMenu();
    for (const QVariant& section : sections) {
        for (const QVariant& entry : section.toMap().value(QStringLiteral("actions")).toList()) {
            const QVariantMap action = entry.toMap();
            menu.insert(action.value(QStringLiteral("id")).toString());
            if (action.value(QStringLiteral("enabled")).toBool())
                runnable.insert(action.value(QStringLiteral("id")).toString());
        }
    }

    QSet<QString> onTheRibbon;
    for (int i = 0; i < sections.size(); ++i)
        onTheRibbon.unite(idsOnSection(i));

    CommandPaletteModel* palette = m_harness->app()->commands();
    palette->setFilter(QString());
    palette->refresh();
    QSet<QString> inThePalette;
    for (int row = 0; row < palette->rowCount(); ++row) {
        const QString id = palette->index(row, 0).data(CommandPaletteModel::ActionIdRole).toString();
        if (!id.isEmpty())
            inThePalette.insert(id);
    }

    QCOMPARE(onTheRibbon, menu);
    QCOMPARE(inThePalette, runnable);
}

namespace {

/// What an item's `color` comes to on screen, laid over what is behind it: a
/// `transparent` fill is the ground, and saying so by comparing colours is what
/// keeps this case from having to know any token's name.
QColor over(const QColor& ground, const QColor& paint)
{
    const double a = paint.alphaF();
    const auto mix = [a](int below, int above) { return qRound(below * (1.0 - a) + above * a); };
    return QColor(mix(ground.red(), paint.red()), mix(ground.green(), paint.green()),
        mix(ground.blue(), paint.blue()));
}

/// The colour directly behind `item`: the nearest painted thing it stands in, or
/// the window's own ground when there is none.
QColor groundBehind(QQuickWindow* window, const QQuickItem* item)
{
    for (const QQuickItem* at = item->parentItem(); at; at = at->parentItem()) {
        const QVariant colour = at->property("color");
        if (colour.isValid() && colour.value<QColor>().alpha() == 255)
            return colour.value<QColor>();
    }
    return window->color();
}

/// What a control's own background draws, as it lands on what is behind it.
QColor drawnBehindTheLabel(QQuickWindow* window, const QQuickItem* control)
{
    const QColor ground = groundBehind(window, control);
    const auto* background = control->property("background").value<QQuickItem*>();
    if (!background)
        return ground;
    return over(ground, background->property("color").value<QColor>());
}

/// Far enough apart to be seen, which `!=` does not say: two greys a single step
/// apart are different values and one colour to the eye. WCAG's ratio, and the
/// floor is the least the shipped palette puts between two of its own grounds --
/// the window and the panel in Midnight.
double contrast(const QColor& a, const QColor& b)
{
    const auto luminance = [](const QColor& c) {
        const auto channel
            = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) + 0.0722 * channel(c.blueF());
    };
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}
constexpr double kSeen = 1.07;

} // namespace

/// The states were drawn, in exactly the colour of what they were drawn on: a
/// hovered button filled itself with the window's colour while standing on the
/// window's colour. So this compares the colours that come out, in every theme,
/// and never a token's name -- a later theme that gives two of them one value
/// fails here. See MOLE-551.
void TestRibbon::whatIsUnderThePointerStandsOutInEveryTheme()
{
    // Narrow, so the overflow button is there to be hovered as well.
    m_harness->window()->resize(620, 700);
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("Operations")));
    m_harness->settle();

    QStringList failures;
    const auto apart = [&failures](const QString& what, const QColor& a, const QColor& b) {
        const double ratio = contrast(a, b);
        if (ratio < kSeen)
            failures.append(
                QStringLiteral("%1: %2 on %3 is %4:1").arg(what, a.name(), b.name()).arg(ratio, 0, 'f', 3));
    };

    for (const QString& theme : Palette::themeNames()) {
        m_harness->app()->setTheme(theme);
        m_harness->settle();

        QQuickItem* body = m_harness->item(QStringLiteral("ribbonBody"));
        QVERIFY(body);
        const QColor bodyGround = groundBehind(m_harness->window(), body);
        const QColor tabRowGround = ribbon()->property("color").value<QColor>();
        apart(theme + QStringLiteral(", the buttons' ground against the window's"), bodyGround,
            m_harness->window()->color());
        apart(theme + QStringLiteral(", the buttons' ground against the tab row's"), bodyGround, tabRowGround);

        QQuickItem* button = nullptr;
        for (QQuickItem* candidate : m_harness->items(QStringLiteral("ribbonButton"))) {
            if (!button && candidate->isVisible() && candidate->isEnabled())
                button = candidate;
        }
        QQuickItem* tab = nullptr;
        for (QQuickItem* candidate : m_harness->items(QStringLiteral("ribbonTab"))) {
            if (!tab && candidate->property("index").toInt() != ribbon()->property("currentSection").toInt())
                tab = candidate;
        }
        QQuickItem* overflow = m_harness->item(QStringLiteral("ribbonOverflow"));
        const QList<std::pair<QString, QQuickItem*>> hoverable { { QStringLiteral("a button"), button },
            { QStringLiteral("an inactive tab"), tab },
            { QStringLiteral("the overflow button"), overflow } };
        for (const auto& [name, control] : hoverable) {
            QVERIFY2(control && control->isVisible(), qPrintable(name));
            QQuickItem* const under = control;
            QVERIFY2(m_harness->until([this, under] {
                m_harness->moveTo(m_harness->centreOf(under));
                return under->property("hovered").toBool();
            }),
                qPrintable(theme + QStringLiteral(": the pointer never reached ") + name));
            apart(theme + QStringLiteral(", ") + name + QStringLiteral(" under the pointer"),
                drawnBehindTheLabel(m_harness->window(), control),
                groundBehind(m_harness->window(), control));
        }
    }
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
}

/// View → Ribbon is on while the ribbon is on the screen, so there is always a
/// checked entry to look at. See MOLE-551.
void TestRibbon::aCheckedEntryIsRecognisableWithoutHoveringIt()
{
    m_harness->app()->setRibbonShown(true);
    QVERIFY(m_harness->until([this] { return ribbon() != nullptr; }));
    ribbon()->setProperty("currentSection", sectionIndex(QStringLiteral("View")));
    m_harness->settle();

    for (const QString& theme : Palette::themeNames()) {
        m_harness->app()->setTheme(theme);
        m_harness->settle();
        QQuickItem* checked = buttonFor(QStringLiteral("mole.view.ribbon"));
        QVERIFY(checked);
        QVERIFY(!checked->property("hovered").toBool());
        const double ratio = contrast(drawnBehindTheLabel(m_harness->window(), checked),
            groundBehind(m_harness->window(), checked));
        QVERIFY2(ratio >= kSeen, qPrintable(QStringLiteral("%1: %2:1").arg(theme).arg(ratio)));
    }
}

MOLE_TEST_MAIN_GUI(TestRibbon)

#include "tst_Ribbon.moc"
