#pragma once

#include "sdk/FeatureController.h"
#include "sdk/IFeature.h"
#include "ui/models/BrowserPaneController.h"

#include "core/vfs/VfsTypes.h"

namespace mole {

/// State of one browser tab: one or two panes and which of them has focus.
///
/// Dual pane is not a mode bolted on the side -- it is simply a second pane of
/// the same kind, which is why copy, move and compare between them are ordinary
/// operations rather than special cases.
class BrowserController final : public FeatureController
{
    Q_OBJECT
    Q_PROPERTY(mole::BrowserPaneController* left READ left CONSTANT)
    Q_PROPERTY(mole::BrowserPaneController* right READ right CONSTANT)
    Q_PROPERTY(mole::BrowserPaneController* activePane READ activePane NOTIFY activePaneChanged)
    Q_PROPERTY(mole::BrowserPaneController* otherPane READ otherPane NOTIFY activePaneChanged)
    Q_PROPERTY(ViewMode viewMode READ viewMode WRITE setViewMode NOTIFY viewModeChanged)
    Q_PROPERTY(bool splitEnabled READ splitEnabled NOTIFY viewModeChanged)
    Q_PROPERTY(bool gridEnabled READ gridEnabled NOTIFY viewModeChanged)
    Q_PROPERTY(bool galleryEnabled READ galleryEnabled NOTIFY viewModeChanged)
    Q_PROPERTY(bool tilesEnabled READ tilesEnabled NOTIFY viewModeChanged)
    Q_PROPERTY(int tileWidth READ tileWidth NOTIFY viewModeChanged)
    Q_PROPERTY(int tileHeight READ tileHeight NOTIFY viewModeChanged)
    Q_PROPERTY(int activePaneIndex READ activePaneIndex WRITE setActivePaneIndex NOTIFY activePaneChanged)
    /// A property, not a method. As an invokable it had no change signal, so
    /// QML evaluated the binding once and Copy/Move never enabled when the user
    /// switched to dual pane -- the condition became true with nothing to
    /// notice it.
    Q_PROPERTY(bool canTransfer READ canTransfer NOTIFY transferAvailabilityChanged)

    /// What is already known about the folder the active pane is showing, so
    /// the strip can say so instead of the user having to go and find out.
    Q_PROPERTY(bool hasReport READ hasReport NOTIFY folderFactsChanged)
    Q_PROPERTY(QString reportAgeText READ reportAgeText NOTIFY folderFactsChanged)
    Q_PROPERTY(int alertCount READ alertCount NOTIFY folderFactsChanged)
    Q_PROPERTY(int triggeredAlertCount READ triggeredAlertCount NOTIFY folderFactsChanged)
    Q_PROPERTY(bool indexed READ isIndexed NOTIFY folderFactsChanged)
    Q_PROPERTY(QString indexedText READ indexedText NOTIFY folderFactsChanged)
    /// What the current user may do here. Empty when the drive cannot say --
    /// which is a real answer for a bucket or an archive, not a gap to fill in.
    Q_PROPERTY(QString accessText READ accessText NOTIFY folderFactsChanged)
    Q_PROPERTY(QString accessDetail READ accessDetail NOTIFY folderFactsChanged)
    Q_PROPERTY(bool accessKnown READ isAccessKnown NOTIFY folderFactsChanged)
    Q_PROPERTY(bool readOnlyHere READ isReadOnlyHere NOTIFY folderFactsChanged)
    /// Whether hidden files are shown, which is one answer for the whole
    /// application rather than one per pane: the `browser.showHidden`
    /// preference. Writing it writes the preference, and every pane of every tab
    /// follows. See MOLE-441.
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)

public:
    enum class ViewMode {
        Single, ///< one pane, rows
        Dual, ///< two panes side by side, commander style
        Grid, ///< one pane, small tiles
        Gallery ///< one pane, tiles big enough to see a picture in
    };
    Q_ENUM(ViewMode)

    BrowserController(
        PluginServices services, QString startUri, ViewMode initialMode, QObject* parent = nullptr);

    /// The preference that holds it, and nowhere else does -- saveState() does
    /// not carry it, because two records would be two answers after a restart.
    static constexpr const char* kShowHiddenKey = "browser.showHidden";

    /// The window was activated again: the panes on screen re-list themselves if
    /// they have been away long enough for it to be worth what it costs. Both in a
    /// dual view, the active one otherwise -- a guess that a folder might have
    /// changed should not read a pane nobody is looking at, unlike EventBus's
    /// directoryChanged, which is a fact and asks both. Panes in other tabs are
    /// not asked at all. Returns how many re-listed. See MOLE-437.
    Q_INVOKABLE int refreshStalePanes();
    bool showHidden() const;
    void setShowHidden(bool show);

    /// Where this tab is looking: the folder each visible pane shows. In dual
    /// that is both of them; in single or grid the other pane still exists and is
    /// not on screen, so nobody is looking at it.
    QStringList openLocations() const override;

    BrowserPaneController* left() const { return m_left; }
    BrowserPaneController* right() const { return m_right; }
    BrowserPaneController* activePane() const;
    /// The pane operations transfer *to*. Equal to activePane() in single mode.
    BrowserPaneController* otherPane() const;

    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);
    bool splitEnabled() const { return m_viewMode == ViewMode::Dual; }
    /// Tiles instead of rows. Orthogonal to how many panes there are, which is
    /// why the pane takes it as a flag rather than switching on the mode.
    bool gridEnabled() const { return m_viewMode == ViewMode::Grid; }
    /// Tiles big enough to see a picture in. The fourth way of looking at a
    /// folder, and the same pane: selection, F5, filter-by-typing, sorting and F3
    /// all come with it because none of them knows which mode it is in.
    bool galleryEnabled() const { return m_viewMode == ViewMode::Gallery; }
    /// Either of the two tile views. The pane takes a size rather than a mode,
    /// for the same reason gridEnabled() is a flag: one GridView serves both.
    bool tilesEnabled() const { return gridEnabled() || galleryEnabled(); }
    /// The cell a tile is drawn in. The gallery's is square and large enough for
    /// a 160-pixel picture with the name under it in two lines and the size under
    /// that; the grid's is what it has always been.
    int tileWidth() const { return galleryEnabled() ? 200 : 132; }
    int tileHeight() const { return galleryEnabled() ? 200 : 104; }
    int activePaneIndex() const { return m_activePaneIndex; }
    void setActivePaneIndex(int index);

    Q_INVOKABLE void toggleSplit();
    /// Moves focus to the other pane; the Tab key in a commander.
    Q_INVOKABLE void focusOtherPane();
    Q_INVOKABLE void navigateActive(const QString& uri);
    /// Points the inactive pane at the active pane's location.
    Q_INVOKABLE void mirrorToOtherPane();

    // ---- commander operations -------------------------------------------

    /// F5: copy the active pane's targets into the other pane's directory.
    Q_INVOKABLE void copyToOtherPane();
    /// F6: the same, then remove the sources once every byte arrived.
    Q_INVOKABLE void moveToOtherPane();
    /// True when a transfer would have somewhere to go and something to send.
    bool canTransfer() const;

    bool hasReport() const { return m_hasReport; }
    QString reportAgeText() const { return m_reportAgeText; }
    int alertCount() const { return m_alertCount; }
    int triggeredAlertCount() const { return m_triggeredAlertCount; }
    bool isIndexed() const { return m_indexedFiles > 0; }
    QString indexedText() const { return m_indexedText; }
    QString accessText() const { return m_accessText; }
    QString accessDetail() const { return m_accessDetail; }
    bool isAccessKnown() const { return !m_accessText.isEmpty(); }
    bool isReadOnlyHere() const { return m_readOnlyHere; }

    /// "3 items → /backup", for the confirmation prompt.
    Q_INVOKABLE QString transferSummary() const;

    /// What a transfer would actually do, for the confirmation to show before
    /// it happens: how much, where to, which names already exist there, and
    /// whether a single item could be given a different name on arrival.
    ///
    /// Collisions come from the other pane's loaded listing, so this costs
    /// nothing and can be shown as the dialog opens.
    Q_INVOKABLE QVariantMap transferPlan() const;

    /// Runs the transfer. `targetName` renames a single item on arrival; empty
    /// keeps the original. `conflict` is "skip", "overwrite" or "stop".
    Q_INVOKABLE void runTransfer(bool move, const QString& targetName, const QString& conflict);

    QVariantMap saveState() const override;
    void restoreState(const QVariantMap& state) override;

signals:
    void transferAvailabilityChanged();
    void folderFactsChanged();
    void viewModeChanged();
    void activePaneChanged();
    void showHiddenChanged();
    void fileActivated(const QString& uri);
    void operationFailed(const QString& message);
    /// A drive-contributed action answered. Relayed from whichever pane ran it,
    /// because the answer is shown by the tab rather than by a pane -- and the
    /// tab does not know what the action was, only which of the two kinds of
    /// answer came back. See ADR-0075.
    void driveActionText(const QString& title, const QString& text, const QString& validUntilText);
    void driveActionUris(const QString& title, const QVariantList& choices);

private:
    void refreshLabels();
    /// Both panes to whatever showHidden() says now.
    void applyShowHidden();
    /// The tags under the listing: a report, alerts, the index, and access.
    ///
    /// `askTheDrive` says whether the drive is asked what this account may do
    /// here. It used to be asked every time, and this runs on every alert-rule
    /// write and every index refresh as well as on every navigation --
    /// `AlertsController::runCheck()` puts one rule per result and
    /// `AlertStore::put()` announces each, so `Check all` over twenty rules with
    /// four tabs open was eighty stats for an answer that had not changed. Only a
    /// change of location can change it. See MOLE-380.
    enum class AskTheDrive { No, Yes };
    void refreshFolderFacts(AskTheDrive askTheDrive = AskTheDrive::No);
    void applyAccess(const AccessInfo& access);
    void startTransfer(bool move, const QString& targetName, const QString& conflict);

    PluginServices m_services;
    BrowserPaneController* m_left = nullptr;
    BrowserPaneController* m_right = nullptr;
    ViewMode m_viewMode = ViewMode::Single;
    int m_activePaneIndex = 0;
    /// Only where there is no preference store to hold it, which is a test
    /// building a controller by hand. With one, the store is the answer.
    bool m_showHiddenWithoutPreferences = false;

    /// Refreshed when the active pane moves. Cached because the strip reads
    /// them on every repaint and two of the three answers come from a file.
    bool m_hasReport = false;
    QString m_reportAgeText;
    int m_alertCount = 0;
    int m_triggeredAlertCount = 0;
    qint64 m_indexedFiles = 0;
    QString m_indexedText;
    QString m_accessText;
    QString m_accessDetail;
    bool m_readOnlyHere = false;
};

/// The browsing workflow. Registered twice -- once as a plain single-pane
/// browser and once as a dual-pane commander -- so the two are separate
/// contexts in the new-tab menu while sharing every line of behaviour.
class BrowserFeature final : public IFeature
{
public:
    struct Config
    {
        QString id;
        QString title;
        QString description;
        QString iconText;
        /// The bundled icon, by name. See IFeature::icon().
        QString icon;
        int sortOrder = 100;
        BrowserController::ViewMode initialMode = BrowserController::ViewMode::Single;
    };

    BrowserFeature(PluginServices services, QString defaultUri, Config config);

    static Config singlePaneConfig();
    static Config dualPaneConfig();

    QString id() const override { return m_config.id; }
    QString title() const override { return m_config.title; }
    QString description() const override { return m_config.description; }
    QString iconText() const override { return m_config.iconText; }
    QString icon() const override { return m_config.icon; }
    int sortOrder() const override { return m_config.sortOrder; }
    /// Both browsers: a second one, on a second folder, is the whole point.
    bool opensFromNothing() const override { return true; }

    QUrl viewSource() const override;
    FeatureController* createController(QObject* parent) override;

private:
    PluginServices m_services;
    QString m_defaultUri;
    Config m_config;
};

} // namespace mole
