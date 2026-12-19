#include "host/ActionRegistry.h"
#include "support/MoleTestMain.h"
#include "support/QmlAppHarness.h"
#include "support/TestSupport.h"
#include "ui/AppController.h"
#include "ui/models/CommandPaletteModel.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"

#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSignalSpy>
#include <QTest>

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

MOLE_TEST_MAIN_GUI(TestRibbon)

#include "tst_Ribbon.moc"
