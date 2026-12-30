#include "ui/AppController.h"

#include "host/ActionRegistry.h"
#include "host/ArchiveRegistry.h"
#include "host/FeatureRegistry.h"
#include "host/MetadataRegistry.h"
#include "host/PluginManager.h"
#include "host/PreviewRegistry.h"
#include "host/ThumbnailRegistry.h"
#include "sdk/FeatureController.h"
#include "sdk/ScanReaders.h"
#include "ui/DragSource.h"
#include "ui/FileLauncher.h"
#include "ui/IconSet.h"
#include "ui/PastePlan.h"
#include "ui/SessionStore.h"
#include "ui/UpdateCheck.h"
#include "ui/models/BrowserPaneController.h"
#include "ui/models/CommandPaletteModel.h"
#include "ui/models/DriveListModel.h"
#include "ui/models/FileListModel.h"
#include "ui/models/TabsModel.h"
#include "ui/models/TaskListModel.h"

#include "core/alerts/AlertStore.h"
#include "core/analysis/AnalysisStore.h"
#include "core/automation/ScheduleStore.h"
#include "core/credentials/SecretStore.h"
#include "core/diagnostics/Diagnostics.h"
#include "core/events/EventBus.h"
#include "core/index/IndexDatabase.h"
#include "core/index/IndexSummary.h"
#include "core/index/ScanTask.h"
#include "core/sets/FileSetStore.h"
#include "core/settings/Preferences.h"
#include "core/tasks/CallTask.h"
#include "core/tasks/DriveCheckTask.h"
#include "core/tasks/Extraction.h"
#include "core/tasks/FolderSizesTask.h"
#include "core/tasks/SweepLeftoversTask.h"
#include "core/tasks/TaskManager.h"
#include "core/vfs/IFileSystemFactory.h"
#include "core/vfs/MountTableWatch.h"
#include "core/vfs/RemoteRegistry.h"
#include "core/vfs/SystemVolumeMounts.h"
#include "core/vfs/SystemVolumes.h"
#include "core/vfs/VfsManager.h"

#include <QAbstractItemModel>
#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QKeySequence>
#include <QLocale>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QMimeData>
#include <QPointer>
#include <QRegularExpression>
#include <QScreen>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QTimer>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace mole {

AppController::AppController(QObject* parent)
    : QObject(parent)
    , m_colour(new Palette(this))
{
    // Built here rather than in initialise(), because every binding in the window
    // reaches through it: a null palette during startup would leave the first
    // frame painted in Qt's defaults.
}

bool AppController::restoreSession()
{
    if (!m_session)
        return false;

    const Session saved = m_session->load();
    m_window = saved.window;
    if (saved.tabs.isEmpty()) {
        // Said rather than left out. A window that came up on a default tab is
        // either a first run or a session file that went missing, and those are
        // different problems.
        qInfo("Session: nothing to restore");
        return false;
    }

    // Opening tabs marks the session dirty; suppress that so a restore cannot
    // overwrite the file it is still reading from.
    m_restoring = true;
    const int restored = m_tabs->restoreSession(saved);
    m_restoring = false;

    // Logged here rather than in recordStartup(), because this is where the fact
    // is. A tab in the file that no longer has a feature to open -- a plugin that
    // did not load this time -- is silently absent otherwise, and "4 of 5" is the
    // line that would explain a window that came back missing something.
    if (restored == saved.tabs.size())
        qInfo("Session: %d tabs restored", restored);
    else
        qInfo("Session: %d of %lld tabs restored", restored, static_cast<long long>(saved.tabs.size()));

    return restored > 0;
}

void AppController::watchStore(JsonFileStore* store)
{
    // A change the interface has already shown and the disk has not taken is the
    // failure nobody can see. Every store says so the same way, through one
    // place, rather than each caller of save() deciding for itself -- which is
    // what "nothing at all" turned out to mean. See ADR-0089.
    connect(store, &JsonFileStore::saveFailed, this, [this](const QString& reason) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Not saved"), reason);
    });
    // Named by file rather than by path: this goes on a screen and into the
    // session log, and neither may carry a directory off somebody's machine.
    connect(store, &JsonFileStore::loadFoundDamage, this, [this](const QString& kept) {
        emit notification(static_cast<int>(EventBus::Severity::Warning),
            QStringLiteral("A settings file could not be read"),
            QStringLiteral("It was kept as %1, and nothing has been written over it.")
                .arg(QFileInfo(kept).fileName()));
    });
}

void AppController::saveSessionNow()
{
    if (!m_session || !m_tabs || m_restoring)
        return;

    Session session = m_tabs->captureSession();
    session.window = m_window;
    QString reason;
    if (!m_session->save(session, &reason)) {
        // Said out loud. This runs on the way out as well as during a run, and a
        // session that did not reach the disk is a window that comes back wrong
        // with nothing having been said at any point.
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Not saved"), reason);
    }
}

bool AppController::geometryIsOnScreen(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0)
        return false;

    const QList<QScreen*> screens = QGuiApplication::screens();
    // No screens at all means this is not a GUI process and there is nothing
    // to check against. Refusing the position would be a guess dressed up as
    // caution.
    if (screens.isEmpty())
        return true;

    // Overlap, not containment: a window nudged half off the edge is fine, a
    // window on a monitor that is no longer plugged in is not.
    const QRect wanted(x, y, width, height);
    for (const QScreen* screen : screens) {
        if (screen->availableGeometry().intersects(wanted))
            return true;
    }
    return false;
}

/// Qt's own visibility, reduced to the three states worth restoring.
///
/// Minimized deliberately reads as Normal, which is what it did when this was a
/// boolean: a minimised window is not a state to come back in, and the metrics
/// it reports are the ones it will be restored to anyway.
WindowState AppController::windowStateOf(int visibility)
{
    switch (static_cast<QWindow::Visibility>(visibility)) {
    case QWindow::Maximized:
        return WindowState::Maximized;
    case QWindow::FullScreen:
        return WindowState::FullScreen;
    default:
        break;
    }
    return WindowState::Normal;
}

QVariantMap AppController::savedWindowGeometry() const
{
    if (!m_window.isValid())
        return {};

    QVariantMap out;
    out[QStringLiteral("width")] = m_window.width;
    out[QStringLiteral("height")] = m_window.height;
    out[QStringLiteral("windowState")] = windowStateName(m_window.state);

    // The size is always safe to restore; the position only when it still
    // lands somewhere visible.
    if (m_window.hasPosition()
        && geometryIsOnScreen(m_window.x, m_window.y, m_window.width, m_window.height)) {
        out[QStringLiteral("x")] = m_window.x;
        out[QStringLiteral("y")] = m_window.y;
    }
    return out;
}

void AppController::rememberWindowGeometry(int x, int y, int width, int height, int visibility)
{
    WindowGeometry updated = m_window;
    updated.state = windowStateOf(visibility);

    // A maximised window reports the screen size, and so does a full-screen
    // one; keeping the size it had before is what makes coming back out of
    // either return somewhere sensible rather than filling the display again.
    if (updated.state == WindowState::Normal) {
        updated.x = x;
        updated.y = y;
        updated.width = width;
        updated.height = height;
        // Stated, because a coordinate of -1 or -1200 is a coordinate. See
        // WindowGeometry::positionKnown.
        updated.positionKnown = true;
    }

    if (updated.x == m_window.x && updated.y == m_window.y && updated.width == m_window.width
        && updated.height == m_window.height && updated.state == m_window.state) {
        return;
    }

    m_window = updated;
    if (!m_restoring && m_sessionSaveTimer) {
        m_sessionTouched = true;
        m_sessionSaveTimer->start();
    }
}

AppController::~AppController()
{
    // The credential store is a child of this object and goes after this body;
    // an unlock in flight is inside it, holding its lock and about to write the
    // derived key. Waited for, which costs at most one derivation. It stays on
    // QtConcurrent rather than becoming a task because ADR-0090 keeps it out of
    // the strip and the log, and a task cut loose at quit would be no better
    // here. See MOLE-535.
    if (m_unlocking.isRunning())
        m_unlocking.waitForFinished();

    // The debounce may still be pending; losing the last few seconds of
    // navigation because the user quit quickly would be its own small bug.
    //
    // Only when something actually changed, though. `mole --plugins` and
    // `mole --diagnostics` build this controller, initialise it, print what they
    // were asked for and return -- and this destructor then wrote the user's
    // session from a run that opened no window. Harmless while the file came back
    // whole; not harmless at all with a plugin missing, and the person typing
    // `mole --plugins` to find out why a plugin will not load is exactly the
    // person whose tabs it would have taken. Restoring does not count as a
    // change: it sets m_restoring, which is what suppresses the marker below.
    // See MOLE-350.
    if (m_sessionTouched)
        saveSessionNow();

    // Order matters: running tasks may still be writing to the index, so the
    // task manager (which joins its pool) has to go first. Leaving this to the
    // QObject child list would be a coin flip.
    //
    // **And only if it did join it.** Past its grace the manager cuts a stuck
    // task loose, and that task may be merely slow -- an image being read for
    // text, a scan inside commitScan() -- rather than blocked for good. Carrying
    // on would destroy the index, the mounts and the registries under it, and
    // when it came back it wrote into freed memory, on a SQLite connection
    // closeAll() had just removed. So the process ends here instead: the
    // session is already saved, the warning naming the stuck task is already
    // in the log (each line is flushed as it is written), and nothing else here
    // is worth a torn write. std::_Exit rather than releasing only the index
    // and the stores while keeping the mounts alive, because what a stuck task
    // holds is not known here, and every partial answer leaves some pointer
    // dangling. See MOLE-532.
    if (m_taskManager && !m_taskManager->shutDown())
        std::_Exit(0);
    delete m_taskManager;
    m_taskManager = nullptr;
    if (m_index)
        m_index->doNotQueryFrom(nullptr);
    if (m_reports)
        m_reports->doNotReadFrom(nullptr);
    m_index.reset();
    IFileSystem::doNotCallFrom(nullptr);
}

bool AppController::initialise(std::vector<std::unique_ptr<IPlugin>> builtIns, QString* errorOut)
{
    m_events = new EventBus(this);
    m_vfs = new VfsManager(this);
    m_taskManager = new TaskManager(this);
    m_features = new FeatureRegistry(this);
    m_previews = new PreviewRegistry(this);
    m_metadata = new MetadataRegistry(this);
    m_thumbnails = new ThumbnailRegistry(this);
    m_actions = new ActionRegistry(this);
    m_archives = new ArchiveRegistry(this);

    m_index = std::make_unique<IndexDatabase>(IndexDatabase::defaultFilePath());
    if (Result<void> opened = m_index->open(); !opened.ok()) {
        if (errorOut)
            *errorOut = opened.error().message;
        return false;
    }

    m_schedules = new ScheduleStore(ScheduleStore::defaultPath(), this);
    watchStore(m_schedules);
    m_schedules->load();
    m_scheduler = new Scheduler(m_schedules, this);

    m_reports = std::make_unique<AnalysisStore>(AnalysisStore::defaultDirectory());

    m_sets = new FileSetStore(FileSetStore::defaultPath(), this);
    watchStore(m_sets);
    m_sets->load();
    m_preferences = new Preferences(Preferences::defaultPath(), this);
    watchStore(m_preferences);

    // What the window is painted in, from the last time somebody chose. Applied
    // here rather than in the constructor because that is where the preferences
    // are, and before the engine loads a line of QML, so the first frame is
    // already the right colour. An absent or unknown value opens on the default.
    m_colour->setTheme(m_preferences->value(QStringLiteral("ui.theme"), Palette::defaultTheme()).toString());

    // Built here, where the preferences it reads and writes already exist, and
    // started later -- see startUpdateCheck(). Building it sends nothing.
    m_updateCheck = new UpdateCheck(m_preferences, QStringLiteral(MOLE_VERSION), this);
    // The page is kept here rather than handed to the window: what the window
    // needs is a version to name, and openReleasePage() is the only thing that
    // ever opens a URL that arrived over the network.
    connect(
        m_updateCheck, &UpdateCheck::newVersionFound, this, [this](const QString& version, const QUrl& page) {
            m_releasePage = page;
            emit versionAvailable(version);
        });

    m_secrets = new SecretStore(SecretStore::defaultPath(), this);
    connect(m_secrets, &SecretStore::unlockedChanged, this, &AppController::credentialsChanged);

    m_remotes = new RemoteRegistry(RemoteRegistry::defaultPath(), m_secrets, this);
    watchStore(m_remotes);
    m_remotes->load();

    m_alerts = new AlertStore(AlertStore::defaultPath(), this);
    watchStore(m_alerts);
    m_alerts->load();
    // An alert nobody is told about is not an alert. Only transitions are
    // announced -- the store takes care of not repeating itself.
    connect(m_alerts, &AlertStore::alertRaised, this, [this](const AlertRule& rule) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), rule.label,
            rule.message.isEmpty() ? rule.describe() : rule.message);
    });

    m_services.vfs = m_vfs;
    m_services.tasks = m_taskManager;
    m_services.index = m_index.get();
    m_services.events = m_events;
    m_services.previews = m_previews;
    m_services.metadata = m_metadata;
    m_services.thumbnails = m_thumbnails;
    m_services.scheduler = m_scheduler;
    m_services.alerts = m_alerts;
    m_services.reports = m_reports.get();
    m_services.sets = m_sets;
    m_services.preferences = m_preferences;

    // What the interface knows about the index, so that nothing on this thread
    // has to ask the database -- see ADR-0066. Created after the task manager
    // and the bus, because it needs both: one to read on, one to be told when
    // the index has changed under it.
    m_indexSummary = new IndexSummary(m_index.get(), m_taskManager, m_events, this);
    m_services.indexSummary = m_indexSummary;
    // From here on a read of the index from this thread is a fault and says so.
    // Set after open(), which legitimately runs here.
    m_index->doNotQueryFrom(QThread::currentThread());
    // And the same for a drive, which is the other thing the interface must not
    // touch: ARCHITECTURE.md's first rule, and seven places were breaking it.
    // See IFileSystem::doNotCallFrom() and MOLE-360.
    IFileSystem::doNotCallFrom(QThread::currentThread());
    // And for the report store, which is a directory of JSON files that three
    // tabs were parsing whole on this thread on every bus event. Primed on a
    // task; everything after that reads what it kept. See MOLE-380.
    if (m_reports) {
        m_reports->doNotReadFrom(QThread::currentThread());
        m_taskManager->submit(new ReadReportSummariesTask(m_reports.get()));
    }
    m_indexSummary->refresh();

    // The mount table is the source of truth; the bus just broadcasts it so
    // views do not have to know about VfsManager.
    connect(m_vfs, &VfsManager::mountsChanged, this, [this] { m_events->postMountsChanged(); });
    // And the question that comes back the other way: somewhere in the window is
    // pointed at a drive that is not mounted, and connecting one is this object's
    // job rather than a pane's.
    connect(m_events, &EventBus::driveNeeded, this, &AppController::arrangeDriveFor);

    PluginManager::Destinations destinations;
    destinations.vfs = m_vfs;
    destinations.features = m_features;
    destinations.previews = m_previews;
    destinations.metadata = m_metadata;
    destinations.thumbnails = m_thumbnails;
    destinations.actions = m_actions;
    destinations.archives = m_archives;

    m_plugins = new PluginManager(m_services, destinations, this);

    for (auto& plugin : builtIns)
        m_plugins->addBuiltIn(std::move(plugin));
    m_plugins->loadFromDefaultPaths();

    // Now that the factories are known: a configured drive's name becomes a uri
    // scheme, and it must not become one somebody else already answers. A drive
    // called "File" used to be addressed as `file` -- see
    // RemoteRegistry::setReservedSchemes() and MOLE-359.
    {
        QStringList taken;
        for (const IFileSystemFactory* factory : m_vfs->factories())
            taken.append(factory->scheme());
        m_remotes->setReservedSchemes(taken);
    }

    // Handed the sets store, because a set bookmark's name and its liveness are
    // read from it rather than copied. The store exists by now -- see above. See
    // ADR-0061.
    m_bookmarks = new BookmarkModel(BookmarkModel::defaultFilePath(), m_sets, this);
    // The bookmarks are a list model and cannot derive from JsonFileStore, so
    // they carry the same signal by hand. The loading happens in their
    // constructor, which is before anything could hear about damage -- a
    // bookmarks file that could not be read is in the session log and will not
    // be written over, which is the half that matters.
    connect(m_bookmarks, &BookmarkModel::saveFailed, this, [this](const QString& reason) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Not saved"), reason);
    });
    connect(m_bookmarks, &BookmarkModel::countChanged, this, &AppController::refreshBookmarkActions);
    // A set bookmark's name comes from the store, so renaming a set changes what
    // the Bookmarks menu should say without any bookmark being added or removed.
    connect(m_bookmarks, &BookmarkModel::dataChanged, this, &AppController::refreshBookmarkActions);

    // Before the palette, which is handed a pointer to it. Built after, the palette
    // held a null one for the lifetime of the application and quietly offered no
    // drives at all -- everything else about it worked, which is why nobody noticed.
    // The preference is what makes a hidden drive still hidden tomorrow, and it
    // is the same store the theme choice lives in. See MOLE-311.
    m_drives = new DriveListModel(m_vfs, m_remotes, m_taskManager, m_preferences, this);

    // The dialog lists what somebody set up; the sidebar lists everything. One
    // model underneath both, filtered rather than rebuilt, so there is a single
    // answer to what state a drive is in.
    m_configuredDrives = new QSortFilterProxyModel(this);
    m_configuredDrives->setSourceModel(m_drives);
    m_configuredDrives->setFilterRole(DriveListModel::ConfiguredIdRole);
    // Any non-empty id: a mount nobody configured has none.
    m_configuredDrives->setFilterRegularExpression(QRegularExpression(QStringLiteral(".+")));

    // What the *sidebar* draws, which is no longer everything: a drive somebody
    // has taken out of the list is still configured, still mounted and still
    // reachable, and simply not on the strip. The dialog goes on showing the whole
    // model, because a list you cannot see is a list you cannot tick. See
    // MOLE-311.
    //
    // Filtered on the role rather than rebuilt, the way the configured list above
    // is, so every row in either place is the same answer about the same drive.
    m_sidebarDrives = new QSortFilterProxyModel(this);
    m_sidebarDrives->setSourceModel(m_drives);
    m_sidebarDrives->setFilterRole(DriveListModel::ShownRole);
    m_sidebarDrives->setFilterRegularExpression(QRegularExpression(QStringLiteral("^true$")));

    // The palette knows nothing about tabs or navigation: it says what was chosen
    // and the shell does it, which is why the model can be a plain view over the
    // registries.
    m_commands = new CommandPaletteModel(m_actions, m_bookmarks, m_drives, this);
    connect(m_commands, &CommandPaletteModel::actionRequested, this, &AppController::triggerAction);
    connect(m_commands, &CommandPaletteModel::locationRequested, this, &AppController::goTo);
    connect(m_commands, &CommandPaletteModel::bookmarkRequested, this, &AppController::openPlace);
    // The same calls the sidebar buttons make, so the two cannot drift into
    // doing subtly different things to the same drive.
    connect(m_commands, &CommandPaletteModel::driveCommandRequested, this,
        [this](CommandPaletteModel::DriveCommand what, const QString& driveId) {
            switch (what) {
            case CommandPaletteModel::DriveCommand::Connect:
                connectDrive(driveId);
                return;
            case CommandPaletteModel::DriveCommand::Eject:
                disconnectDrive(driveId);
                return;
            case CommandPaletteModel::DriveCommand::Check:
                checkDrive(driveId);
                return;
            case CommandPaletteModel::DriveCommand::Unlock:
                emit credentialsRequested();
                return;
            }
        });

    m_launcher = new FileLauncher(m_services, this);
    connect(m_launcher, &FileLauncher::failed, this, [this](const QString& uri, const VfsError& error) {
        emit notification(static_cast<int>(EventBus::Severity::Warning),
            QStringLiteral("Cannot open %1").arg(VfsUri::fromString(uri).fileName()), error.message);
        // The launcher's error, with its own code, rather than everything wrapped
        // as IoError. That wrapping told the reader their server was down
        // whenever this machine had no application for a file -- and
        // noteFailureAt() reads IoError as "the drive has gone", which is right
        // for a read that stopped mid-extraction and wrong for six of the eight
        // things that can go wrong here. See MOLE-395 and FileLauncher::failed.
        if (m_drives)
            m_drives->noteFailureAt(VfsUri::fromString(uri), error);
    });

    // A drag has no result to look at afterwards, so both outcomes it can have
    // besides working are said out loud. Silence would be indistinguishable from
    // a pointer that missed.
    m_dragSource = new DragSource(m_services, this);
    connect(m_dragSource, &DragSource::refused, this, [this](const QString& reason) {
        emit notification(
            static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Nothing was dragged"), reason);
    });
    connect(m_dragSource, &DragSource::leftBehind, this, [this](int sent, int left) {
        emit notification(static_cast<int>(EventBus::Severity::Warning),
            QStringLiteral("Dragging %1 of %2").arg(sent).arg(sent + left),
            QStringLiteral("No drive is mounted for the other %1, so there is nothing to fetch them "
                           "from.")
                .arg(left));
    });
    // Not a failure: the drag will work, a moment from now. Said in the same place
    // as the rest, because a gesture that appears to have done nothing is the
    // thing this sentence exists to prevent.
    connect(m_dragSource, &DragSource::staging, this, [this](int count) {
        emit notification(static_cast<int>(EventBus::Severity::Info),
            count == 1 ? QStringLiteral("Fetching 1 file") : QStringLiteral("Fetching %1 files").arg(count),
            QStringLiteral("These are not on this computer yet. The drag will work once they are "
                           "here -- the task strip shows how far it has got."));
    });

    // Whatever failed, wherever it was tried from. A listing that came back
    // with an error is the plainest evidence there is that a drive is not
    // answering, and it happens in a tab that has never heard of the sidebar.
    connect(m_events, &EventBus::operationFailed, this, [this](const VfsUri& target, const VfsError& error) {
        if (m_drives)
            m_drives->noteFailureAt(target, error);
    });

    // A plugin's voice. `EventBus::postNotification()` was declared for exactly
    // this from the start and nothing was listening, so anything a feature said
    // through the bus went nowhere -- a view has no toast of its own and the
    // shell owns the one there is. See MOLE-205.
    connect(m_events, &EventBus::notificationPosted, this,
        [this](EventBus::Severity severity, const QString& title, const QString& detail) {
            emit notification(static_cast<int>(severity), title, detail);
        });

    m_taskModel = new TaskListModel(m_taskManager, this);
    m_terminal = new TerminalController(this);
    m_tabs = new TabsModel(m_features, this);
    // What Ctrl+D is about -- a folder or a set -- depends on which tab is in
    // front of you, so the two entries that act on where you are are rebuilt when
    // that changes. See MOLE-209.
    connect(m_tabs, &TabsModel::currentIndexChanged, this, &AppController::refreshBookmarkActions);
    // What a drive offers belongs to the row the cursor is on, so the entries
    // follow the pane rather than waiting for somebody to open the menu: a
    // shortcut and the command palette reach an action by id, and an entry that
    // exists only once the menu has been built is one neither can find.
    connect(m_tabs, &TabsModel::currentIndexChanged, this, &AppController::watchActivePane);
    connect(m_tabs, &TabsModel::rowsInserted, this, &AppController::watchActivePane);
    // A view that stays open asks the registry again when its answers may have
    // moved. See actionsRevision and MOLE-546.
    connect(m_tabs, &TabsModel::currentIndexChanged, this, &AppController::scheduleActionsRefresh);
    connect(m_tabs, &TabsModel::rowsInserted, this, &AppController::scheduleActionsRefresh);
    connect(m_tabs, &TabsModel::rowsRemoved, this, &AppController::scheduleActionsRefresh);
    connect(m_actions, &ActionRegistry::changed, this, &AppController::scheduleActionsRefresh);
    connect(m_colour, &Palette::changed, this, &AppController::scheduleActionsRefresh);

    // Whether *Paste* has anything to paste. There is no clipboard without a
    // QGuiApplication, and the headless tests run without one: no platform is
    // what that looks like from here, and asking for the clipboard would warn.
    if (!QGuiApplication::platformName().isEmpty()) {
        connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &AppController::noteClipboard);
        noteClipboard();
    }

    // Registered after the plugins so the "new tab" entries cover every
    // feature that exists, built-in or not.
    registerShellActions();

    mountDefaultDrives();

    // Drives that need no credentials connect straight away. The rest wait for
    // the store to be opened, and the interface asks once rather than failing
    // one drive at a time.
    for (const RemoteDrive& drive : m_remotes->drives()) {
        if (drive.mountAtStartup && drive.secretFields.isEmpty())
            connectDrive(drive.id);
    }

    // Started only now: the poll runs immediately, and a rule whose handler
    // had not been registered yet would be filed as "nothing handles this".
    // Drives are mounted first for the same reason -- a report on a disk that
    // is not mounted yet would be recorded as a failure it never had.
    connect(
        m_scheduler, &Scheduler::runFinished, this, [this](const QString&, bool ok, const QString& message) {
            if (!ok) {
                emit notification(static_cast<int>(EventBus::Severity::Warning),
                    QStringLiteral("A scheduled job failed"), message);
            }
        });
    // Before the scheduler, and the comment on recordStartup() says why: start()
    // runs checkDue() synchronously, and a due index rule would have a scan holding
    // the index's mutex by the time the block below tried to read it.
    recordStartup();

    m_scheduler->start();

    // Debounced: a tab reports state changes on every navigation, and the
    // session file is not worth rewriting for each keystroke.
    m_session = std::make_unique<SessionStore>(SessionStore::defaultFilePath());
    m_sessionSaveTimer = new QTimer(this);
    m_sessionSaveTimer->setSingleShot(true);
    m_sessionSaveTimer->setInterval(1500);
    connect(m_sessionSaveTimer, &QTimer::timeout, this, &AppController::saveSessionNow);
    connect(m_tabs, &TabsModel::sessionDirty, this, [this] {
        if (!m_restoring) {
            m_sessionTouched = true;
            m_sessionSaveTimer->start();
        }
        // The same signal answers a second question: a tab that moved may have
        // moved onto or off a drive, and the sidebar's dot says which drives are
        // in use. Nothing is polled and no drive is contacted -- see
        // DriveListModel::noteOpenLocations().
        refreshOpenDrives();
        pruneBrowsingMounts();
    });
    // Opening and closing tabs changes the answer too, and neither goes through
    // a controller's own signal.
    connect(m_tabs, &TabsModel::countChanged, this, &AppController::refreshOpenDrives);
    // A tab closing is how the last reader leaves an archive, which is the moment
    // an unlisted mount has nobody left inside it.
    connect(m_tabs, &TabsModel::countChanged, this, &AppController::pruneBrowsingMounts);
    connect(m_vfs, &VfsManager::mountsChanged, this, &AppController::refreshOpenDrives);
    // A drive that appears an hour later is the same fact arriving late, and a
    // report about "the drive was there a minute ago" needs it. Named by its root
    // rather than by its scheme: the log is read when something has gone wrong,
    // and "sftp" does not say which of two servers it was. See ADR-0012's
    // amendment of 2026-09-04, which settles that a log line may carry a uri and
    // that credentials are what stays out.
    connect(m_vfs, &VfsManager::mountAdded, this, [this](const QString& id) {
        const Mount mount = m_vfs->mount(id);
        if (mount.isValid() && !mount.internal && !mount.unlisted) {
            qInfo("Drive added: %s (%s)", qPrintable(mount.displayName), qPrintable(mount.root.toString()));
        }
    });
    connect(m_vfs, &VfsManager::mountRemoved, this,
        [](const QString& id) { qInfo("Drive removed: %s", qPrintable(id)); });

    if (!restoreSession()) {
        // Nothing to come back to: start on something useful rather than an
        // empty window. Falling back to whatever feature exists keeps a
        // stripped-down build usable.
        if (m_tabs->openTab(QStringLiteral("mole.browser")) < 0) {
            const QList<IFeature*> available = m_features->features();
            if (!available.isEmpty())
                m_tabs->openTab(available.first()->id());
        }
    }
    return true;
}

void AppController::startUpdateCheck()
{
    if (!m_updateCheck)
        return;
    // False when nothing was sent -- switched off, or a notice still inside its
    // week -- and there is nothing to do about that: it is the ordinary answer.
    m_updateCheck->start();
}

void AppController::setLinkHook(LinkHook hook)
{
    m_linkHook = std::move(hook);
}

bool AppController::openReleasePage()
{
    if (!m_releasePage.isValid() || m_releasePage.isEmpty())
        return false;
    if (m_linkHook)
        return m_linkHook(m_releasePage);
    return QDesktopServices::openUrl(m_releasePage);
}

void AppController::mountDefaultDrives()
{
    IFileSystemFactory* factory = m_vfs->factoryFor(QStringLiteral("file"));
    if (!factory)
        return;

    const auto mountLocal = [&](const QString& displayName, const QString& path, SpaceInfo declared = {}) {
        QString error;
        FileSystemPtr fs = factory->create({}, &error);
        if (!fs)
            return;

        Mount mount;
        mount.displayName = displayName;
        mount.root = VfsUri::fromLocalPath(path);
        mount.fileSystem = std::move(fs);
        mount.declaredSpace = declared;
        m_vfs->addMount(std::move(mount));
    };

    // A fixed list, when one is given, instead of whatever this machine has
    // mounted. Written as "Name=/path;Other=/path", and a path may be followed by
    // "|free:total" to say what the drive should report having rather than what is
    // measured underneath it.
    //
    // For the screenshots, and for any test that photographs the window. The
    // sidebar otherwise lists the volumes of whoever ran it, by their own names
    // and with their own capacities -- which then went into a public repository
    // as an illustration of what the application looks like. A picture of the
    // fixture says the same thing about the software and nothing about a desk.
    //
    // The capacities are why the sizes are here too. Fixing the names left the
    // figures coming from the real disk, so "135,81 GiB free" became "135,80 GiB
    // free" between one regeneration and the next and thirty-nine of the guide's
    // fifty-three pictures changed with nothing else different -- which made
    // `make guide-images` unreviewable. See MOLE-255.
    const QByteArray fixed = qgetenv("MOLE_DRIVES");
    if (!fixed.isEmpty()) {
        const QStringList entries = QString::fromLocal8Bit(fixed).split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString& entry : entries) {
            const qsizetype split = entry.indexOf(QLatin1Char('='));
            if (split <= 0)
                continue;
            QString path = entry.mid(split + 1);
            SpaceInfo declared;
            // Only the last "|free:total" counts, and only when it is exactly
            // two numbers -- a bar is a legal character in a path, and a path
            // that happens to end in one keeps it.
            const qsizetype bar = path.lastIndexOf(QLatin1Char('|'));
            if (bar > 0) {
                static const QRegularExpression sizes(QStringLiteral("^(\\d+):(\\d+)$"));
                const QRegularExpressionMatch match = sizes.match(path.mid(bar + 1));
                if (match.hasMatch()) {
                    declared.freeBytes = match.captured(1).toLongLong();
                    declared.totalBytes = match.captured(2).toLongLong();
                    path.truncate(bar);
                }
            }
            mountLocal(entry.left(split), path, declared);
        }
        return;
    }

    // Home first: it is where the user actually keeps things, whatever the
    // partition layout underneath happens to be.
    const QString home = QDir::homePath();
    mountLocal(QStringLiteral("Home"), home);

    // Then whatever the operating system has mounted -- the real disks, USB
    // sticks and network shares, not the sixty pseudo filesystems next to them.
    //
    // Asked here, on the startup path, and that is now safe where it was not:
    // enumerate() reads the mount table as text and touches none of the
    // filesystems in it. It used to construct a QStorageInfo per entry -- a
    // statvfs apiece, including on the mount that had stopped answering -- so
    // one stale share meant Mole starting with no window and no message for as
    // long as the kernel took. Twenty-four lines above recordStartup(), whose
    // comment says a synchronous storage read does not belong here. See
    // MOLE-361.
    //
    // A task was tried instead and taken out again: mounting the drives as the
    // answer arrived left eleven suites failing or timing out, because a drive
    // list that is empty for the first instant of a run is a different
    // application from the one they were written against -- and the benefit
    // would only reach the platforms without a mount table, which are the ones
    // this checkout cannot measure. TODO.md records that half.
    //
    // The volume carrying home is skipped there: on a machine where /home is its
    // own dataset it is a real disk holding everything the user owns, and it is
    // the same place as the row above, so it gets one row, under the name people
    // look for rather than the name the dataset happens to have.
    m_systemVolumes = new SystemVolumeMounts(
        m_vfs,
        [factory](const QString&) {
            QString error;
            return factory->create({}, &error);
        },
        home, this);
    m_systemVolumes->sync();

    // And again whenever the table changes, so a stick plugged in while Mole is
    // running appears and one pulled out stops being offered. A watch rather
    // than a timer: on Linux the table says when it changed, and while nothing
    // is mounted this costs nothing. Elsewhere there is no table to watch, and
    // polling what is read instead would be MOLE-361 on a schedule, so the list
    // stays as it was at startup there and the log says why. See MOLE-429 and
    // ADR-0104.
    m_mountWatch = new MountTableWatch(hostPlatform(), this);
    if (m_mountWatch->isWatching()) {
        connect(m_mountWatch, &MountTableWatch::changed, m_systemVolumes, &SystemVolumeMounts::sync);
    } else {
        qCInfo(
            driveLog, "drives mounted later are not noticed: %s", qPrintable(m_mountWatch->whyNotWatching()));
    }
}

bool AppController::credentialsAvailable() const
{
    return SecretStore::isAvailable();
}

bool AppController::credentialsExist() const
{
    return m_secrets && m_secrets->exists();
}

bool AppController::credentialsUnlocked() const
{
    return m_secrets && m_secrets->isUnlocked();
}

bool AppController::credentialsNeeded() const
{
    return m_remotes && m_remotes->needsUnlocking();
}

void AppController::unlockCredentials(const QString& passphrase)
{
    if (!m_secrets || m_credentialsBusy)
        return;

    m_credentialsError.clear();
    m_credentialsBusy = true;
    emit credentialsChanged();

    // On a task, because scrypt at this cost is a noticeable fraction of a
    // second and this used to be a button handler on the thread that draws --
    // the window stopped, with nothing saying it was working. The store takes
    // its own lock, so the window is free to go on asking it questions in the
    // meantime. See ADR-0090.
    SecretStore* secrets = m_secrets;
    const bool creating = !secrets->exists();

    auto* watcher = new QFutureWatcher<QPair<bool, QString>>(this);
    connect(watcher, &QFutureWatcher<QPair<bool, QString>>::finished, this, [this, watcher] {
        const QPair<bool, QString> answer = watcher->result();
        watcher->deleteLater();
        m_credentialsBusy = false;
        m_credentialsError = answer.second;
        finishUnlock(answer.first);
    });
    m_unlocking = QtConcurrent::run([secrets, passphrase, creating] {
        // How long the derivation took, because it is expensive by design and a
        // test that waits for its answer needs to know what "expensive" came to
        // on the machine it ran on. See MOLE-471.
        QElapsedTimer clock;
        clock.start();
        QString error;
        const bool ok = creating ? secrets->create(passphrase, &error) : secrets->unlock(passphrase, &error);
        qCInfo(taskLog).noquote() << (creating ? "Creating" : "Unlocking") << "the credential store took"
                                  << clock.elapsed() << "ms" << (ok ? "and succeeded" : "and was refused");
        return QPair<bool, QString> { ok, error };
    });
    watcher->setFuture(m_unlocking);
}

void AppController::finishUnlock(bool ok)
{
    if (!ok) {
        emit credentialsChanged();
        emit credentialsAttempted(false);
        return;
    }

    // Everything that was waiting for a password can connect now. Typing the
    // passphrase once and having the drives somebody marked "connect at startup"
    // come up is what that setting means.
    for (const RemoteDrive& drive : m_remotes->drives()) {
        if (drive.mountAtStartup && !drive.secretFields.isEmpty())
            connectDrive(drive.id);
    }

    emit credentialsChanged();

    // A tab restored onto a drive whose secret was in the store asked for it while
    // the store was shut, and now it can be built. Nothing is navigated: the pane
    // kept where it meant to be and comes back on the mount appearing, which is
    // also what brings a second pane on the same drive back.
    for (const QString& wanted : std::exchange(m_drivesWanted, QStringList()))
        prepareDriveFor(wanted);

    // And whoever opened a drive to get here is taken there, which is the whole
    // point of asking at that moment rather than at startup.
    if (!m_pendingNavigation.isEmpty()) {
        const QString waiting = std::exchange(m_pendingNavigation, QString());
        goTo(waiting);
    }
    emit credentialsAttempted(true);
}

QVariantList AppController::driveKinds() const
{
    QVariantList out;
    if (!m_vfs)
        return out;

    for (IFileSystemFactory* factory : m_vfs->factories()) {
        // A kind of drive this platform does not have is left out entirely
        // rather than greyed out. The greyed-out row is for a library somebody
        // could install; there is nothing to install for a Windows share on
        // Windows, where \\server\share is served by the local filesystem, and
        // a row saying otherwise sends people looking for a package.
        if (!factory->isApplicable())
            continue;

        // A factory whose library is missing says so instead of offering drives
        // that cannot connect. Listing it greyed out beats leaving a silent gap.
        const QVariantMap common { { QStringLiteral("factory"), factory->scheme() },
            { QStringLiteral("available"), factory->isAvailable() },
            { QStringLiteral("unavailableReason"), factory->unavailableReason() } };

        const QList<BackendVariant> variants = factory->variants();
        if (variants.isEmpty()) {
            if (factory->connectionFields().isEmpty())
                continue; // nothing to configure, so nothing to add
            QVariantMap kind = common;
            kind.insert(QStringLiteral("variant"), QString());
            kind.insert(QStringLiteral("label"), factory->displayName());
            kind.insert(QStringLiteral("description"), QString());
            out.append(kind);
            continue;
        }

        for (const BackendVariant& variant : variants) {
            QVariantMap kind = common;
            kind.insert(QStringLiteral("variant"), variant.id);
            kind.insert(QStringLiteral("label"), variant.label);
            kind.insert(QStringLiteral("description"), variant.description);
            out.append(kind);
        }
    }
    return out;
}

QVariantList AppController::driveFields(const QString& factoryScheme, const QString& variant) const
{
    QVariantList out;
    if (!m_vfs)
        return out;

    IFileSystemFactory* factory = nullptr;
    for (IFileSystemFactory* candidate : m_vfs->factories()) {
        if (candidate->scheme() == factoryScheme) {
            factory = candidate;
            break;
        }
    }
    if (!factory)
        return out;

    QList<ConnectionField> fields = factory->connectionFields();
    const QList<BackendVariant> variants = factory->variants();
    for (const BackendVariant& candidate : variants) {
        if (candidate.id == variant) {
            fields = candidate.fields;
            break;
        }
    }

    for (const ConnectionField& field : fields) {
        out.append(
            QVariantMap { { QStringLiteral("key"), field.key }, { QStringLiteral("label"), field.label },
                { QStringLiteral("kind"), static_cast<int>(field.kind) },
                { QStringLiteral("secret"), field.kind == ConnectionField::Password },
                { QStringLiteral("help"), field.help }, { QStringLiteral("required"), field.required },
                { QStringLiteral("advanced"), field.advanced }, { QStringLiteral("choices"), field.choices },
                { QStringLiteral("choiceLabels"), field.choiceLabels },
                { QStringLiteral("defaultValue"), field.defaultValue },
                { QStringLiteral("dependsOnKey"), field.dependsOnKey },
                { QStringLiteral("dependsOnValues"), field.dependsOnValues } });
    }
    return out;
}

QAbstractItemModel* AppController::configuredDrives() const
{
    return m_configuredDrives;
}

QAbstractItemModel* AppController::sidebarDrives() const
{
    return m_sidebarDrives;
}

QVariantMap AppController::driveConfiguration(const QString& id) const
{
    if (!m_remotes)
        return {};
    const RemoteDrive drive = m_remotes->drive(id);
    if (!drive.isValid())
        return {};

    // Deliberately no "connected" and no "needsUnlock". What state a drive is
    // in has one answer and it is the drive model's; a second copy here is how
    // the two come to disagree.
    return QVariantMap { { QStringLiteral("id"), drive.id }, { QStringLiteral("name"), drive.name },
        { QStringLiteral("factory"), drive.factoryScheme }, { QStringLiteral("variant"), drive.variant },
        { QStringLiteral("root"), drive.root }, { QStringLiteral("uri"), drive.rootUri().toString() },
        { QStringLiteral("settings"), drive.settings },
        { QStringLiteral("secretFields"), drive.secretFields } };
}

bool AppController::saveDrive(const QString& id, const QString& name, const QString& factoryScheme,
    const QString& variant, const QString& root, const QVariantMap& values)
{
    if (!m_remotes || !m_vfs)
        return false;

    RemoteDrive drive = m_remotes->drive(id);
    drive.id = id;
    drive.name = name.trimmed();
    drive.factoryScheme = factoryScheme;
    drive.variant = variant;
    drive.root = root;

    // Which values are secret is decided here, from the factory's own field
    // descriptions, rather than by whoever filled in the form. A view that had
    // to remember would eventually forget.
    QSet<QString> secretKeys;
    QSet<QString> knownKeys;
    const QVariantList fields = driveFields(factoryScheme, variant);
    for (const QVariant& value : fields) {
        const QVariantMap field = value.toMap();
        const QString key = field.value(QStringLiteral("key")).toString();
        knownKeys.insert(key);
        if (field.value(QStringLiteral("secret")).toBool())
            secretKeys.insert(key);
    }

    QVariantMap settings;
    QVariantMap secrets;
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        if (it.value().toString().isEmpty())
            continue;
        if (secretKeys.contains(it.key())) {
            secrets.insert(it.key(), it.value());
            continue;
        }
        // A value the backend never asked for is dropped rather than written.
        // Anything else means a caller can put a key of its own choosing into a
        // file meant to be readable -- and if that value happened to be a
        // password, it would sit there in the clear precisely because no field
        // declared it secret. The safe reading of an unrecognised key is that it
        // does not belong in the settings at all.
        if (!knownKeys.contains(it.key()))
            continue;
        settings.insert(it.key(), it.value());
    }
    drive.settings = settings;

    // Its own string, and not m_credentialsError. That field is what
    // credentialsError() hands the passphrase dialog, and this wrote into it --
    // so a drive that could not be saved put its message in front of whoever
    // opened the unlock dialog next, which is a sentence about a server in a box
    // asking for a passphrase. One field, two dialogs. See MOLE-395.
    QString saveError;
    QString storedId;
    if (!m_remotes->put(drive, secrets, &saveError, &storedId)) {
        emit notification(static_cast<int>(EventBus::Severity::Warning),
            QStringLiteral("Could not save the drive"), saveError);
        return false;
    }
    // Verified here, where it was typed. Nothing in saving a drive tests it, and
    // nothing in connecting one does either -- so a wrong endpoint or a refused
    // password used to surface much later, as an error about a certificate in the
    // middle of browsing. The check runs in the background because it does real
    // I/O; the drive is saved either way, so a failure costs nothing that was
    // typed.
    checkDrive(storedId);
    return true;
}

void AppController::checkDrive(const QString& id)
{
    if (!m_remotes || !m_vfs || !m_taskManager)
        return;

    const RemoteDrive drive = m_remotes->drive(id);
    if (!drive.isValid())
        return;

    const auto report = [this, id, name = drive.name](bool reachable, const QString& message) {
        if (m_drives)
            m_drives->noteCheckResult(id, reachable, message);
        emit driveChecked(id, reachable, message);
        emit notification(
            static_cast<int>(reachable ? EventBus::Severity::Info : EventBus::Severity::Warning),
            reachable ? QStringLiteral("%1 is reachable").arg(name)
                      : QStringLiteral("%1 cannot be reached").arg(name),
            message);
    };

    // Built on this thread, which performs no I/O; only the listing does, and
    // that happens inside the task. One call, where this and sweepDrive() and
    // connectDrive() each had the same three steps written out with their own
    // failure strings -- see RemoteRegistry::backendFor() and MOLE-395.
    QString error;
    FileSystemPtr fs = m_remotes->backendFor(drive, m_vfs->factories(), &error);
    if (!fs) {
        report(false, error);
        return;
    }

    // Not marked background: it is short, it was asked for by saving, and seeing
    // it in the task strip is part of the point.
    auto* task = new DriveCheckTask(drive.name, std::move(fs), drive.rootUri());
    connect(task, &DriveCheckTask::checked, this,
        [report](bool reachable, const QString& message) { report(reachable, message); });
    m_taskManager->submit(task);
}

void AppController::sweepDrive(const QString& id, bool discard, int olderThanHours)
{
    if (!m_remotes || !m_vfs || !m_taskManager)
        return;

    const RemoteDrive drive = m_remotes->drive(id);
    if (!drive.isValid())
        return;

    const auto report = [this, id, discard](int found, const QString& message) {
        emit driveSwept(id, found, discard, message);
        emit notification(static_cast<int>(EventBus::Severity::Info),
            discard ? QStringLiteral("Cleared up") : QStringLiteral("Looked over"), message);
    };

    QString error;
    FileSystemPtr fs = m_remotes->backendFor(drive, m_vfs->factories(), &error);
    if (!fs) {
        report(0, error);
        return;
    }

    auto* task = new SweepLeftoversTask(
        drive.name, std::move(fs), std::chrono::hours(qMax(0, olderThanHours)), discard);
    connect(task, &Task::finished, this, [this, task, report] {
        if (task->state() == Task::State::Failed)
            report(0, task->error().message);
        else
            report(static_cast<int>(task->found().size()), task->summary());
    });
    m_taskManager->submit(task);
}

bool AppController::removeDrive(const QString& id)
{
    if (!m_remotes)
        return false;
    const RemoteDrive drive = m_remotes->drive(id);
    if (drive.isValid())
        disconnectDrive(id);
    // Nothing to announce here: RemoteRegistry::remove() emits its own
    // drivesChanged() and DriveListModel listens to that. See the driveKinds
    // property for why this one is gone.
    return m_remotes->remove(id);
}

QString AppController::connectDrive(const QString& id)
{
    if (!m_remotes || !m_vfs)
        return QStringLiteral("Not ready");

    const RemoteDrive drive = m_remotes->drive(id);
    if (!drive.isValid())
        return QStringLiteral("No such drive");

    QString error;
    FileSystemPtr fs = m_remotes->backendFor(drive, m_vfs->factories(), &error);
    if (!fs)
        return error;

    Mount mount;
    mount.id = drive.id;
    mount.displayName = drive.name;
    mount.root = drive.rootUri();
    mount.fileSystem = std::move(fs);
    // Before the mount, not after. Mounted is not answered: building a backend
    // performs no I/O, so a drive pointed at a host that has been switched off
    // gets this far exactly as successfully as one that works. Marking the
    // question as out first means the row never reads Connected on its way to
    // reading Unreachable -- not even for the moment between two statements.
    if (m_drives)
        m_drives->noteCheckStarted(drive.id);

    m_vfs->addMount(mount);

    emit credentialsChanged();

    checkDrive(drive.id);
    return {};
}

void AppController::disconnectDrive(const QString& id)
{
    if (m_vfs)
        m_vfs->removeMount(id);
    emit credentialsChanged();
}

QString AppController::monospaceFont() const
{
    // A preferred list first: the fonts people install for code are markedly
    // better at distinguishing 0/O and 1/l/I than the system default, and that
    // distinction is the whole reason a preview is monospaced.
    static const QString family = [] {
        static const QStringList preferred = { QStringLiteral("JetBrains Mono"), QStringLiteral("Fira Code"),
            QStringLiteral("Cascadia Mono"), QStringLiteral("Source Code Pro"), QStringLiteral("Hack"),
            QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Liberation Mono"),
            QStringLiteral("Noto Sans Mono"), QStringLiteral("Ubuntu Mono"), QStringLiteral("Menlo"),
            QStringLiteral("Consolas") };

        const QStringList available = QFontDatabase::families();
        for (const QString& candidate : preferred) {
            if (available.contains(candidate, Qt::CaseInsensitive))
                return candidate;
        }
        // Whatever this platform calls its fixed-width font. Never empty.
        return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    }();
    return family;
}

QStringList AppController::pluginSummary() const
{
    QStringList out;
    if (!m_plugins)
        return out;
    for (const PluginManager::LoadedPlugin& plugin : m_plugins->loaded()) {
        out.append(QStringLiteral("%1 %2%3").arg(plugin.metadata.name, plugin.metadata.version,
            plugin.builtIn ? QStringLiteral(" (built-in)") : QString()));
    }
    return out;
}

QStringList AppController::pluginErrors() const
{
    return m_plugins ? m_plugins->errors() : QStringList {};
}

int AppController::openFeatureTab(const QString& featureId)
{
    // Read before opening, because opening changes which tab is current -- and
    // asking afterwards would read the new tab's empty selection back to itself.
    const QString here = currentLocation();
    const QStringList targets = currentTargets();

    const int row = m_tabs->openTab(featureId);
    if (row < 0)
        return row;

    QObject* controller = m_tabs->controllerAt(row);
    // Asked for by property rather than by type: any tab that declares a place
    // to start from gets seeded, including one from a plugin the shell has
    // never heard of.
    if (!controller)
        return row;

    if (!here.isEmpty() && controller->property("rootUri").isValid())
        controller->setProperty("rootUri", here);
    // The same idea for a tab that wants a starting suggestion rather than a
    // location: an alert opened from a folder should already be pointed at it.
    if (!here.isEmpty() && controller->property("suggestedTarget").isValid())
        controller->setProperty("suggestedTarget", here);
    // And a tab that renames, analyses or otherwise acts on a list is handed
    // whatever the previous tab was aimed at -- a selection or a set, without
    // this layer knowing which of the two it was.
    if (!targets.isEmpty() && controller->metaObject()->indexOfMethod("setTargets(QStringList)") >= 0) {
        QMetaObject::invokeMethod(controller, "setTargets", Q_ARG(QStringList, targets));
    }

    return row;
}

int AppController::openStandingTab(const QString& featureId)
{
    const int existing = m_tabs->rowOfFeature(featureId);
    if (existing >= 0) {
        m_tabs->setCurrentIndex(existing);
        return existing;
    }
    return openFeatureTab(featureId);
}

int AppController::browserTabForCurrent()
{
    // The browser this tab has already opened, switched to; otherwise a new one.
    //
    // This is what makes examining a search's results leave one tab behind
    // rather than one per result. The search tab itself is never touched, so
    // its results, its narrowing and where it was scrolled to are all still
    // there to come back to.
    const int existing = m_tabs->rowOpenedFromCurrent(QStringLiteral("mole.browser"));
    if (existing >= 0) {
        m_tabs->setCurrentIndex(existing);
        return existing;
    }
    return m_tabs->openTab(QStringLiteral("mole.browser"));
}

int AppController::openNewBrowser()
{
    return m_tabs ? m_tabs->openTab(QStringLiteral("mole.browser")) : -1;
}

int AppController::openNewCommander()
{
    return m_tabs ? m_tabs->openTab(QStringLiteral("mole.commander")) : -1;
}

int AppController::openSearchHere()
{
    return openFeatureTab(QStringLiteral("mole.livesearch"));
}

bool AppController::relayWindowKey(int key, int modifiers)
{
    // Ctrl is the whole of the claim: everything relayed is a Ctrl key, and a
    // view that wants one of them keeps it by not calling this.
    if ((modifiers & Qt::ControlModifier) == 0)
        return false;

    const bool shift = (modifiers & Qt::ShiftModifier) != 0;
    const auto act = [this](const char* id) {
        triggerAction(QString::fromLatin1(id));
        return true;
    };

    switch (key) {
    case Qt::Key_W:
        if (m_tabs)
            m_tabs->closeCurrentTab();
        return true;
    case Qt::Key_T:
        if (shift)
            openNewCommander();
        else
            openNewBrowser();
        return true;
    case Qt::Key_F:
        openSearchHere();
        return true;
    case Qt::Key_D:
        return act("mole.bookmarks.add");
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        if (m_tabs && m_tabs->rowCount() > 0) {
            const int step = (shift || key == Qt::Key_Backtab) ? -1 : 1;
            const int count = m_tabs->rowCount();
            m_tabs->setCurrentIndex(((m_tabs->currentIndex() + step) % count + count) % count);
        }
        return true;

    // The keys the QML switch did not have, and every one of them is a menu
    // action this layer already triggers. A viewer swallowed all of them.
    case Qt::Key_I:
        if (!shift)
            return false;
        openSearchEverywhere();
        return true;
    case Qt::Key_S:
        return shift ? act("mole.tools.folderSizes") : false;
    case Qt::Key_C:
        // Only with Shift: plain Ctrl+C is the viewer's own copy.
        return shift ? act("mole.path.copyFolder") : false;
    case Qt::Key_A:
        // The same rule -- plain Ctrl+A selects all in the viewer.
        return shift ? act("mole.tools.analyse") : false;
    case Qt::Key_R:
        return shift ? act("mole.tools.bulkRename") : false;
    case Qt::Key_L:
        return shift ? act("mole.tools.alerts") : false;
    case Qt::Key_J:
        return shift ? act("mole.tools.automation") : false;
    case Qt::Key_QuoteLeft:
        return act("mole.tools.terminal");
    default:
        break;
    }

    // Ctrl+1..9 jumps straight to a tab.
    if (key >= Qt::Key_1 && key <= Qt::Key_9 && m_tabs) {
        const int index = key - Qt::Key_1;
        if (index < m_tabs->rowCount())
            m_tabs->setCurrentIndex(index);
        return true;
    }

    // What is deliberately not here: Ctrl+R for the command palette, and
    // Ctrl+PgUp/PgDn -- the palette is a QML object and the paging keys are what
    // a preview uses to turn its own pages, which is why ViewerKeys has a
    // `reserved` list. Ctrl+Shift+F is the path copy in the window and Find in a
    // viewer, so the viewer keeps it.
    return false;
}

int AppController::openSearchEverywhere()
{
    const int row = openFeatureTab(QStringLiteral("mole.livesearch"));
    if (row < 0)
        return row;
    // By property, not by type: the shell has never had to know what a search
    // is, and one preset is not a reason to start.
    if (QObject* controller = m_tabs->controllerAt(row))
        controller->setProperty("everywhere", true);
    return row;
}

void AppController::openLocation(const QString& uri)
{
    // A uri into an archive whose mount has gone -- a bookmark, a back step, a
    // session restored tomorrow. Rebuilt from the uri itself, which is what makes
    // an unlisted mount's disappearance safe rather than a trap. A no-op for
    // every other uri, and for one that still has its mount.
    m_vfs->remountFor(VfsUri::fromString(uri));

    const int row = browserTabForCurrent();
    if (row < 0)
        return;
    if (auto* controller = m_tabs->controllerAt(row))
        QMetaObject::invokeMethod(controller, "navigateActive", Q_ARG(QString, uri));
}

void AppController::revealFile(const QString& fileUri)
{
    // A browser tab, because that is what can show a folder. From one already
    // open it is that tab's pane that moves: the user is looking at a folder
    // and has asked to look at a different one.
    QObject* current = m_tabs->currentController();
    QObject* pane = current ? current->property("activePane").value<QObject*>() : nullptr;
    if (!pane) {
        // From anywhere else -- a search, above all -- the one browser this tab
        // opens for, reused. The shape previewFile() has always had.
        const int row = browserTabForCurrent();
        if (row < 0)
            return;
        QObject* opened = m_tabs->controllerAt(row);
        pane = opened ? opened->property("activePane").value<QObject*>() : nullptr;
    }
    if (!pane)
        return;

    QMetaObject::invokeMethod(pane, "revealFile", Q_ARG(QString, fileUri));
}

AppController::DriveReadiness AppController::prepareDriveFor(const QString& uri)
{
    if (!m_remotes || !m_vfs)
        return DriveReadiness::Ready;

    const VfsUri target = VfsUri::fromString(uri);
    if (!target.isValid())
        return DriveReadiness::Ready;

    // Already mounted, or somewhere that is not a configured drive at all -- a
    // local path, an archive, a bookmark on a disk. Nothing to arrange.
    if (m_vfs->resolve(target))
        return DriveReadiness::Ready;

    const RemoteDrive drive = m_remotes->driveForUri(target);
    if (!drive.isValid())
        return DriveReadiness::Ready;

    // A drive whose password is in the store cannot be built while the store is
    // shut. Asked for now rather than at startup, because now is the first moment
    // anybody has a reason to answer.
    if (m_remotes->needsUnlocking(drive))
        return DriveReadiness::Waiting;

    const QString error = connectDrive(drive.id);
    if (!error.isEmpty()) {
        // Said out loud. An unconnected drive navigated to in silence is a folder
        // with nothing in it, which reads as an empty drive.
        emit notification(static_cast<int>(EventBus::Severity::Warning),
            QStringLiteral("Cannot connect %1").arg(drive.name), error);
        return DriveReadiness::Failed;
    }
    return DriveReadiness::Ready;
}

void AppController::arrangeDriveFor(const VfsUri& target)
{
    const QString uri = target.toString();
    switch (prepareDriveFor(uri)) {
    case DriveReadiness::Ready:
        // Connected, or there was never a configured drive here -- a mount that
        // has gone for good, a folder deleted. Either way whoever asked finds out
        // from the mount table.
        break;
    case DriveReadiness::Waiting:
        // Asked for once, however many tabs are waiting on however many drives:
        // the store is one store, and every drive behind it comes up together.
        if (!m_drivesWanted.contains(uri))
            m_drivesWanted.append(uri);
        emit credentialsRequested();
        break;
    case DriveReadiness::Failed:
        // prepareDriveFor() has already said so out loud.
        break;
    }
}

bool AppController::goTo(const QString& uri)
{
    // Opening a drive is what connects it. Everything arrives here -- a sidebar
    // row, the command palette, a bookmark -- so this is the one place that has
    // to know, rather than each of them.
    switch (prepareDriveFor(uri)) {
    case DriveReadiness::Ready:
        break;
    case DriveReadiness::Waiting:
        m_pendingNavigation = uri;
        emit credentialsRequested();
        return false;
    case DriveReadiness::Failed:
        return false;
    }

    navigateHereOrOpenABrowser(uri);
    return true;
}

void AppController::navigateHereOrOpenABrowser(const QString& uri)
{
    // Reuse the current tab when it knows how to navigate; otherwise the caller
    // asked to go somewhere this tab cannot take them, so open a browser.
    //
    // One function because two callers need the same rule and used to differ:
    // opening an archive went straight to browserTabForCurrent(), so activating
    // a .zip row in a browser navigated *another* tab -- whichever one had been
    // opened from this one -- and switched to it, throwing away wherever that
    // tab was. Every other row activation moves the pane the row is in.
    // See MOLE-393.
    QObject* current = m_tabs->currentController();
    if (current && current->metaObject()->indexOfMethod("navigateActive(QString)") >= 0) {
        QMetaObject::invokeMethod(current, "navigateActive", Q_ARG(QString, uri));
        return;
    }
    openLocation(uri);
}

bool AppController::openPlace(const QString& kind, const QString& target)
{
    if (target.isEmpty())
        return false;
    if (kind != QLatin1String("set"))
        return goTo(target);

    const FileSet set = m_sets ? m_sets->set(target) : FileSet {};
    if (!set.isValid()) {
        // Said out loud, the way a navigation that cannot happen is. Opening the
        // Sets tab with nothing selected would look like the bookmark worked.
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("That set is gone"),
            QStringLiteral("The bookmark still remembers it, so you can remove it when you are sure."));
        return false;
    }

    // One Sets tab, whatever the current tab is. currentSetId is already
    // writable and already saved with the session, so pointing a tab at a set
    // needs nothing new in the feature.
    const int row = openStandingTab(QStringLiteral("core.filesets"));
    if (row < 0)
        return false;
    if (QObject* controller = m_tabs->controllerAt(row))
        controller->setProperty("currentSetId", target);
    return true;
}

void AppController::recordStartup() const
{
    // One line per subject rather than a paragraph per drive: this block is read by
    // somebody scrolling past it to the interesting part.
    qInfo("Mole %s, Qt %s, %s", qPrintable(QCoreApplication::applicationVersion()), qVersion(),
        qPrintable(QSysInfo::productType()));

    const QStringList loaded = pluginSummary();
    const QStringList failed = pluginErrors();
    qInfo("Plugins: %lld loaded, %lld failed", static_cast<long long>(loaded.size()),
        static_cast<long long>(failed.size()));
    // Named individually, because "1 failed" without saying which is the report
    // arriving without the one fact it was sent for.
    //
    // At warning, not info. `mole --plugins` exits 1 when this list is not
    // empty, so the binary itself counts these as failures -- and ADR-0012 says a
    // failure is audible at warning. A line the default configuration hides is a
    // line nobody sees in the report they send. See MOLE-365.
    for (const QString& problem : failed)
        qWarning("Plugin problem: %s", qPrintable(problem));

    // And the things that are nobody's fault, kept apart from them: a host with
    // no registry for a kind of contribution is not a plugin misbehaving.
    if (m_plugins) {
        for (const QString& note : m_plugins->notes())
            qInfo("Plugin note: %s", qPrintable(note));
    }

    if (m_drives) {
        QStringList described;
        for (int row = 0; row < m_drives->rowCount(); ++row) {
            const QModelIndex at = m_drives->index(row, 0);
            const QString name = at.data(DriveListModel::DisplayNameRole).toString();
            // The root rather than the scheme, for the reason the mountAdded line
            // above gives: which drive it was is the fact a report needs.
            const QString root = at.data(DriveListModel::RootUriRole).toString();
            const QString state = at.data(DriveListModel::StateTextRole).toString();
            // Space is left out on purpose: it arrives from QuerySpaceTask, which
            // has not run yet at this point, and asking the filesystem here would
            // put a synchronous storage read on the startup path -- the shape of
            // fault MOLE-264 is about. A drive reading "Not connected" or "Locked"
            // is the operational fact wanted anyway.
            described.append(QStringLiteral("%1 (%2) %3").arg(name, root, state));
        }
        qInfo("Drives: %s",
            qPrintable(described.isEmpty() ? QStringLiteral("none") : described.join(QStringLiteral(" | "))));
    }

    // The indexes come from the snapshot, not the database -- the same reason the
    // drives' space is left out six lines above, which named this fault while the
    // block below it went on committing it. See ADR-0066.
    //
    // Which means the answer is not here yet: the snapshot is read on a pool
    // thread and this runs during startup. So the line waits for the first
    // answer instead of being dropped -- what the run started with is the whole
    // point of the log, and "Indexes: none" would be a false version of it.
    if (m_indexSummary) {
        if (m_indexSummary->isKnown()) {
            recordIndexes();
        } else {
            connect(
                m_indexSummary, &IndexSummary::changed, this, [this] { recordIndexes(); },
                Qt::SingleShotConnection);
        }
    }
}

void AppController::recordIndexes() const
{
    QStringList described;
    for (const IndexVolume& volume : m_indexSummary->volumes()) {
        described.append(QStringLiteral("%1 %2 files, scanned %3")
                             .arg(volume.label)
                             .arg(volume.fileCount)
                             .arg(volume.lastScan.isValid() ? volume.lastScan.toString(Qt::ISODate)
                                                            : QStringLiteral("never")));
    }
    // Said either way. "Indexes: none" answers "why did my search find nothing",
    // which an absent line does not.
    qInfo("Indexes: %s",
        qPrintable(described.isEmpty() ? QStringLiteral("none") : described.join(QStringLiteral(" | "))));
}

QString AppController::mountForBrowsing(
    IFileSystemFactory& factory, const QString& localPath, QString* errorOut)
{
    FileSystemPtr inside = factory.create(factory.configForFile(localPath), errorOut);
    if (!inside)
        return {};

    Mount mount;
    mount.displayName = QFileInfo(localPath).fileName();
    mount.iconName = factory.iconName();
    mount.root = factory.rootUriForFile(localPath);
    mount.fileSystem = std::move(inside);
    // Somewhere to stand, and not a drive: see Mount::unlisted. Nobody asked for
    // a sidebar row per zip they looked inside, and eleven more suffixes made it
    // a row per package as well.
    mount.unlisted = true;
    return m_vfs->addMount(std::move(mount));
}

void AppController::dropUnusedBrowsingMounts(const QList<VfsUri>& open)
{
    // The other half of an unlisted mount, and the half that matters: a mount
    // nobody can see and nobody removes is worse than the row it replaced --
    // forty of them each holding a file handle and a cached central directory,
    // with no way to eject one.
    //
    // One call, where this was twenty lines of reasoning about VfsManager's own
    // table plus a QSet of ids beside it -- a second record of "has anything been
    // inside this mount" that nothing cleared when a mount went away by another
    // route. Which mounts exist, and which have been stood in, are now one
    // record in one place. The rule itself is unchanged and is written down at
    // VfsManager::reapUnlistedMounts() and Mount::wasEntered. See MOLE-395.
    if (m_vfs)
        m_vfs->reapUnlistedMounts(open);
}

void AppController::refreshOpenDrives()
{
    if (!m_tabs || !m_drives)
        return;

    // Every tab, not only the visible one: the question is about the drive, not
    // about the window. A feature that is not anywhere -- a report, a rename --
    // answers with nothing and costs nothing.
    m_drives->noteOpenLocations(openLocationsNow());
}

void AppController::pruneBrowsingMounts()
{
    if (!m_tabs)
        return;
    // **Not on mountsChanged**, which is the trigger refreshOpenDrives() uses.
    // Adding a mount does not change who is standing inside anything -- and
    // openArchive() adds one *before* navigating into it, so pruning on that
    // signal took the mount away between the two statements. Where the answer can
    // actually change is a tab moving and a tab appearing or going.
    dropUnusedBrowsingMounts(openLocationsNow());
}

QList<VfsUri> AppController::openLocationsNow() const
{
    QList<VfsUri> open;
    if (!m_tabs)
        return open;
    // Every tab, not only the visible one, for the reason refreshOpenDrives()
    // gives: the question is about the place, not about the window.
    for (int row = 0; row < m_tabs->rowCount(); ++row) {
        auto* controller = qobject_cast<FeatureController*>(m_tabs->controllerAt(row));
        if (!controller)
            continue;
        for (const QString& uri : controller->openLocations()) {
            const VfsUri parsed = VfsUri::fromString(uri);
            if (parsed.isValid())
                open.append(parsed);
        }
    }
    return open;
}

bool AppController::isMountableArchive(const QString& uri) const
{
    const VfsUri target = VfsUri::fromString(uri);
    if (!target.isValid())
        return false;

    const QString suffix = target.suffix();
    if (suffix.isEmpty())
        return false;

    // Ask the factories rather than hardcoding a list, so a plugin that mounts
    // .iso or .sqlite works here without the host being taught about it.
    for (IFileSystemFactory* factory : m_vfs->factories()) {
        if (factory->mountableFileSuffixes().contains(suffix))
            return true;
    }
    return false;
}

QString AppController::openArchive(const QString& archiveUri)
{
    const VfsUri target = VfsUri::fromString(archiveUri);
    const QString localPath = target.toLocalPath();
    if (localPath.isEmpty()) {
        emit notification(static_cast<int>(EventBus::Severity::Warning),
            QStringLiteral("Cannot open as a drive"),
            QStringLiteral("Only local files can be mounted for now: %1").arg(archiveUri));
        return {};
    }

    const QString suffix = target.suffix();
    for (IFileSystemFactory* factory : m_vfs->factories()) {
        if (!factory->mountableFileSuffixes().contains(suffix))
            continue;

        const VfsUri root = factory->rootUriForFile(localPath);
        // Mounting the same archive twice would just duplicate the sidebar row.
        // An internal mount is not that: it is somebody reading the file and it
        // will go away again, so it must not be handed over as a place to browse.
        for (const Mount& existing : m_vfs->mounts()) {
            if (existing.internal)
                continue;
            if (existing.root == root) {
                navigateHereOrOpenABrowser(root.toString());
                return root.toString();
            }
        }

        QString error;
        const QString id = mountForBrowsing(*factory, localPath, &error);
        if (id.isEmpty()) {
            emit notification(static_cast<int>(EventBus::Severity::Error),
                QStringLiteral("Cannot mount %1").arg(QFileInfo(localPath).fileName()), error);
            return {};
        }

        navigateHereOrOpenABrowser(m_vfs->mount(id).root.toString());
        return m_vfs->mount(id).root.toString();
    }

    emit notification(static_cast<int>(EventBus::Severity::Warning),
        QStringLiteral("No plugin can mount this file"),
        QStringLiteral("Nothing registered handles .%1").arg(suffix));
    return {};
}

QVariant AppController::currentTabProperty(const char* name, const QVariant& fallback) const
{
    QObject* current = m_tabs ? m_tabs->currentController() : nullptr;
    if (!current)
        return fallback;

    // Asking the meta-object rather than casting keeps the menu working for
    // tab kinds the shell has never heard of -- a plugin's tab simply does not
    // answer, and the entry greys out.
    const QVariant value = current->property(name);
    return value.isValid() ? value : fallback;
}

void AppController::setCurrentTabProperty(const char* name, const QVariant& value)
{
    if (QObject* current = m_tabs ? m_tabs->currentController() : nullptr)
        current->setProperty(name, value);
}

void AppController::registerShellActions()
{
    // --- File ---------------------------------------------------------
    //
    // One entry per feature that opens from nothing, so a plugin that adds a tab
    // kind of that sort shows up here without touching the shell -- and one that
    // does not is not advertised as something to open from nothing. This used to
    // be one entry per feature, full stop, which offered a preview of no file, a
    // duplicates view whose own first line says "Open this from a folder to search
    // it", and a sync with neither endpoint set. See ADR-0032.
    //
    // **No key text anywhere in this function.** Every label beside a menu entry
    // used to be a string here -- including a hash of three feature ids to key
    // text, kept for nothing but the label -- while the accelerators that fire
    // are Shortcut items in QML. A copy is wrong the moment either side moves,
    // which is how MOLE-396 found five entries advertising a key that was not
    // bound or did something else, and one key printed beside two entries. The
    // window declares each key for the thing it reaches; see
    // ActionRegistry::declareShortcut() and MOLE-416.
    //
    // The two exceptions are not keys: "type to filter" and "type to find, or /"
    // say how something is reached where no accelerator exists, and there is
    // nothing anywhere else for them to disagree with.

    // In the order somebody reaches for them -- the two browsers, then the two
    // searches -- rather than in the order the plugins happened to load, which is
    // what the registry hands back. `sortOrder()` has always been documented as
    // the hint for this menu and was never read.
    QList<IFeature*> openable;
    for (IFeature* feature : m_features->features()) {
        if (feature->opensFromNothing())
            openable.append(feature);
    }
    std::sort(openable.begin(), openable.end(), [](IFeature* left, IFeature* right) {
        if (left->sortOrder() != right->sortOrder())
            return left->sortOrder() < right->sortOrder();
        return left->title() < right->title();
    });

    int order = 10;
    for (IFeature* feature : openable) {
        MenuAction action;
        action.id = QStringLiteral("mole.file.newTab.%1").arg(feature->id());
        action.icon = feature->icon();
        action.group = QStringLiteral("New");
        action.section = MenuAction::Section::File;
        action.title = QStringLiteral("New %1 tab").arg(feature->title());
        action.iconText = feature->iconText();
        action.sortOrder = order;
        action.opensFeature = feature->id();
        const QString featureId = feature->id();
        action.trigger = [this, featureId] { openFeatureTab(featureId); };
        m_actions->addAction(std::move(action));

        // Beside the search tab it opens. Ctrl+Shift+I was the only way to it,
        // short of opening a search and changing its scope by hand. See MOLE-544.
        if (featureId == QLatin1String("mole.livesearch")) {
            MenuAction everywhere;
            everywhere.id = QStringLiteral("mole.file.searchEverywhere");
            everywhere.icon = QStringLiteral("scan-search");
            everywhere.group = QStringLiteral("New");
            everywhere.section = MenuAction::Section::File;
            everywhere.title = QStringLiteral("Search everywhere indexed");
            everywhere.iconText = feature->iconText();
            everywhere.sortOrder = order + 1;
            everywhere.trigger = [this] { openSearchEverywhere(); };
            m_actions->addAction(std::move(everywhere));
        }
        order += 10;
    }

    {
        MenuAction action;
        action.id = QStringLiteral("mole.file.closeTab");
        action.icon = QStringLiteral("x");
        action.group = QStringLiteral("Close");
        action.section = MenuAction::Section::File;
        action.title = QStringLiteral("Close tab");
        action.sortOrder = 200;
        action.separatorBefore = true;
        action.enabled = [this] { return m_tabs->rowCount() > 0; };
        action.trigger = [this] { m_tabs->closeCurrentTab(); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.file.quit");
        action.icon = QStringLiteral("log-out");
        action.group = QStringLiteral("Close");
        action.section = MenuAction::Section::File;
        action.title = QStringLiteral("Quit");
        action.sortOrder = 900;
        action.separatorBefore = true;
        action.trigger = [] { QCoreApplication::quit(); };
        m_actions->addAction(std::move(action));
    }

    // --- View ---------------------------------------------------------
    //
    // These act on whichever tab is open. A tab that has no such property
    // simply greys the entry out.
    // Three ways of looking at the same tab. Presented as a set so it is
    // obvious they are alternatives, not independent switches.
    struct LayoutEntry
    {
        const char* id;
        const char* title;
        int mode;
        const char* icon;
    };
    int layoutOrder = 10;
    for (const LayoutEntry& layout : { LayoutEntry { "mole.view.singlePane", "Single pane", 0, "square" },
             LayoutEntry { "mole.view.dualPane", "Dual pane", 1, "columns-2" },
             LayoutEntry { "mole.view.gridView", "Grid of icons", 2, "layout-grid" },
             LayoutEntry { "mole.view.gallery", "Gallery", 3, "images" } }) {
        MenuAction action;
        action.id = QString::fromLatin1(layout.id);
        action.icon = QString::fromLatin1(layout.icon);
        action.group = QStringLiteral("Layout");
        action.section = MenuAction::Section::View;
        action.title = QString::fromLatin1(layout.title);
        action.sortOrder = layoutOrder;
        const int mode = layout.mode;
        action.enabled = [this] { return currentTabProperty("viewMode").isValid(); };
        action.checked = [this, mode] { return currentTabProperty("viewMode", -1).toInt() == mode; };
        action.trigger = [this, mode] { setCurrentTabProperty("viewMode", mode); };
        m_actions->addAction(std::move(action));
        layoutOrder += 10;
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.view.hiddenFiles");
        action.icon = QStringLiteral("eye-off");
        action.group = QStringLiteral("Show");
        action.section = MenuAction::Section::View;
        action.title = QStringLiteral("Show hidden files");
        action.sortOrder = 20;
        action.separatorBefore = true;

        // The tab's showHidden, which is the application-wide preference: it
        // flipped the active pane alone, so a dual view came out with its two
        // panes disagreeing -- the thing the checkbox existed to prevent -- and
        // a new tab knew nothing of it. See MOLE-441.
        action.enabled = [this] { return currentTabProperty("showHidden").isValid(); };
        action.checked = [this] { return currentTabProperty("showHidden", false).toBool(); };
        action.trigger = [this] {
            setCurrentTabProperty("showHidden", !currentTabProperty("showHidden", false).toBool());
        };
        m_actions->addAction(std::move(action));
    }
    {
        // Find in a preview, by name, so the feature does not depend on a reader
        // guessing that typing does something. The gesture is start-typing, the
        // way filtering a folder is -- Ctrl+F is a search of the folder in a new
        // tab and is a more valuable meaning for that key. See MOLE-308.
        MenuAction action;
        action.id = QStringLiteral("mole.view.findInPreview");
        action.icon = QStringLiteral("text-search");
        action.group = QStringLiteral("Show");
        action.section = MenuAction::Section::View;
        action.title = QStringLiteral("Find in this file");
        action.shortcut = QStringLiteral("type to find, or /");
        action.sortOrder = 26;
        // The bar belongs to whichever viewer is showing text, so the shell asks
        // and QML answers -- and the entry is offered whatever is on screen,
        // because a reader who asks for it and gets nothing has learnt something
        // about the tab they are on.
        action.trigger = [this] { emit dialogRequested(QStringLiteral("mole.view.findInPreview")); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.view.filter");
        action.icon = QStringLiteral("funnel");
        action.group = QStringLiteral("Show");
        action.section = MenuAction::Section::View;
        action.title = QStringLiteral("Filter this folder");
        action.shortcut = QStringLiteral("type to filter");
        action.sortOrder = 25;
        action.enabled = [this] { return currentTabProperty("activePane").value<QObject*>() != nullptr; };
        // The bar itself lives in QML, so the shell only asks for it.
        action.trigger = [this] { emit dialogRequested(QStringLiteral("mole.view.filter")); };
        m_actions->addAction(std::move(action));
    }
    // How the *window* is painted, rather than how the current tab looks. That
    // stretches ADR-0003's wording for `View` rather than contradicting it: this
    // is still the section anybody would look in, and a fifth top-level heading
    // is the thing ADR-0003 exists to prevent.
    //
    // Numbered from 100 because the numbers above already collide twice -- `Dual
    // pane` and `Show hidden files` are both 20, `Grid of icons` and `Refresh`
    // are both 30. Those two are not this group's to fix; adding a third would be.
    int themeOrder = 100;
    for (const QString& theme : Palette::themeNames()) {
        MenuAction action;
        action.id = QStringLiteral("mole.view.theme.%1").arg(theme.toLower());
        // One icon per theme, by what it looks like rather than by its name.
        static const QHash<QString, QString> themeIcons { { QStringLiteral("midnight"),
                                                              QStringLiteral("moon") },
            { QStringLiteral("slate"), QStringLiteral("cloud") },
            { QStringLiteral("paper"), QStringLiteral("sun") },
            { QStringLiteral("workbench"), QStringLiteral("monitor") } };
        action.icon = themeIcons.value(theme.toLower(), QStringLiteral("monitor"));
        action.group = QStringLiteral("Theme");
        action.section = MenuAction::Section::View;
        action.title = theme;
        action.sortOrder = themeOrder;
        // Set apart from the entries about the tab, because they are about
        // something else.
        action.separatorBefore = themeOrder == 100;
        action.checked = [this, theme] { return m_colour->theme() == theme; };
        action.trigger = [this, theme] { setTheme(theme); };
        m_actions->addAction(std::move(action));
        themeOrder += 10;
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.view.refresh");
        action.icon = QStringLiteral("refresh-cw");
        action.group = QStringLiteral("Show");
        action.section = MenuAction::Section::View;
        action.title = QStringLiteral("Refresh");
        // No shortcut of its own any more: Ctrl+R opens the command palette, where
        // this entry is one row like everything else.
        action.sortOrder = 30;
        action.enabled = [this] { return currentTabProperty("activePane").value<QObject*>() != nullptr; };
        action.trigger = [this] {
            if (QObject* pane = currentTabProperty("activePane").value<QObject*>())
                QMetaObject::invokeMethod(pane, "refresh");
        };
        m_actions->addAction(std::move(action));
    }
    {
        // The ribbon: every action as a row of buttons, for anybody who would
        // rather see them than open a menu. Off unless asked for. See MOLE-546.
        MenuAction action;
        action.id = QStringLiteral("mole.view.ribbon");
        action.icon = QStringLiteral("panel-top");
        action.group = QStringLiteral("Show");
        action.section = MenuAction::Section::View;
        action.title = QStringLiteral("Ribbon");
        action.sortOrder = 40;
        action.checked = [this] { return ribbonShown(); };
        action.trigger = [this] { setRibbonShown(!ribbonShown()); };
        m_actions->addAction(std::move(action));
    }

    // --- Pasting -------------------------------------------------------
    {
        // Whatever the clipboard holds, into the folder in front of you. What it
        // becomes is pastePlan()'s to say. See MOLE-553.
        MenuAction action;
        action.id = QStringLiteral("mole.clipboard.paste");
        action.icon = QStringLiteral("clipboard-paste");
        action.group = QStringLiteral("Clipboard");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Paste");
        action.sortOrder = 59;
        action.enabled = [this] {
            QObject* pane = currentTabProperty("activePane").value<QObject*>();
            return m_clipboardOffersAPaste && pane && pane->property("writable").toBool();
        };
        action.trigger = [this] { pasteClipboard(); };
        m_actions->addAction(std::move(action));
    }

    // --- Copying a location -------------------------------------------
    //
    // Three separate entries rather than one that guesses. They copy three
    // different things, and a single action that sometimes copied the file and
    // sometimes the folder would be a coin toss with no way to see the result
    // before pasting it.
    {
        MenuAction action;
        action.id = QStringLiteral("mole.path.copyFolder");
        action.icon = QStringLiteral("clipboard-copy");
        action.group = QStringLiteral("Clipboard");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Copy path of this folder");
        action.sortOrder = 60;
        action.enabled = [this] { return !currentLocation().isEmpty(); };
        action.trigger = [this] { copyCurrentFolderPath(); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.path.copyFile");
        action.icon = QStringLiteral("file-text");
        action.group = QStringLiteral("Clipboard");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Copy path of the selected file");
        // Ctrl+Shift+F rather than the Ctrl+Alt+C other file managers use: Ctrl+Alt
        // is AltGr on Polish and many other layouts, where AltGr+C is a letter
        // people type.
        action.sortOrder = 61;
        // Off when a folder is under the cursor rather than quietly copying that
        // folder: the entry above is what does folders.
        action.enabled = [this] { return !currentFile().isEmpty(); };
        action.trigger = [this] { copySelectedFilePath(); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.path.copyDriveRoot");
        action.icon = QStringLiteral("hard-drive");
        action.group = QStringLiteral("Clipboard");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Copy path of the drive");
        action.sortOrder = 62;
        action.enabled = [this] { return !currentLocation().isEmpty(); };
        action.trigger = [this] { copyDriveRootPath(); };
        m_actions->addAction(std::move(action));
    }

    // --- Bookmarks ----------------------------------------------------
    //
    // The saved places themselves are appended below, rebuilt whenever the
    // list changes, so they are reachable from the keyboard like anything else.
    refreshBookmarkActions();

    // --- Tools --------------------------------------------------------
    //
    // Where plugins land. Built-ins leave room above and below.
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.preview");
        action.icon = QStringLiteral("eye");
        action.group = QStringLiteral("Open");
        action.opensFeature = QStringLiteral("mole.preview");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Preview this file");
        action.sortOrder = 10;
        action.enabled = [this] { return !currentFile().isEmpty(); };
        action.trigger = [this] { previewFile(currentFile()); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.analyse");
        action.icon = QStringLiteral("chart-pie");
        action.group = QStringLiteral("Analyse");
        action.opensFeature = QStringLiteral("mole.analysis");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Analyse folder");
        action.sortOrder = 10;
        action.enabled = [this] { return !currentLocation().isEmpty(); };
        action.trigger = [this] { analyseSelection(); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.file.drives");
        action.icon = QStringLiteral("hard-drive");
        action.group = QStringLiteral("Drives");
        action.section = MenuAction::Section::File;
        action.title = QStringLiteral("Drives…");
        action.sortOrder = 30;
        action.enabled = [] { return true; };
        action.trigger = [this] { emit drivesRequested(); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.terminal");
        action.icon = QStringLiteral("square-terminal");
        action.group = QStringLiteral("Open");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Terminal here");
        action.sortOrder = 20;
        action.enabled = [this] { return m_terminal && m_terminal->isAvailable(); };
        action.trigger = [this] {
            if (!m_terminal)
                return;
            if (m_terminal->isVisible() && m_terminal->isRunning()) {
                m_terminal->setVisible(false);
                return;
            }
            m_terminal->setVisible(true);
            // Opening it from a folder starts the shell there. Navigating
            // afterwards does not drag it along -- a shell has its own idea of
            // where it is, and fighting that is worse than leaving it alone.
            m_terminal->open(currentLocation());
        };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.sync");
        action.icon = QStringLiteral("folder-sync");
        action.group = QStringLiteral("Change");
        action.opensFeature = QStringLiteral("core.sync");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Sync folders");
        action.sortOrder = 40;
        action.enabled = [this] { return !currentLocation().isEmpty(); };
        action.trigger = [this] {
            // Read before opening, or the new tab is asked to seed itself from
            // its own empty state.
            const QString here = currentLocation();
            const int row = openFeatureTab(QStringLiteral("core.sync"));
            if (row >= 0 && !here.isEmpty()) {
                if (QObject* controller = m_tabs->controllerAt(row)) {
                    // Opening from a folder makes that folder the source, which
                    // is the only reading that does not surprise anybody.
                    if (controller->property("sourceUri").toString().isEmpty())
                        controller->setProperty("sourceUri", here);
                }
            }
        };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.duplicates");
        action.icon = QStringLiteral("files");
        action.group = QStringLiteral("Analyse");
        action.opensFeature = QStringLiteral("core.duplicates");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Find duplicates");
        action.sortOrder = 20;
        action.enabled = [this] { return !currentLocation().isEmpty(); };
        action.trigger = [this] {
            // Read before opening: afterwards the current tab is the new one,
            // and it would be asked to seed itself from its own empty state.
            const QString here = currentLocation();
            const bool hadSelection = !currentTargets().isEmpty();

            const int row = openFeatureTab(QStringLiteral("core.duplicates"));
            // Nothing selected means "this folder", the same reading the report
            // takes -- and the one people expect from a scan.
            if (row >= 0 && !hadSelection && !here.isEmpty()) {
                if (QObject* controller = m_tabs->controllerAt(row)) {
                    QMetaObject::invokeMethod(
                        controller, "setTargets", Q_ARG(QStringList, QStringList { here }));
                }
            }
        };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.bulkRename");
        action.icon = QStringLiteral("text-cursor-input");
        action.group = QStringLiteral("Change");
        action.opensFeature = QStringLiteral("core.bulkrename");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Bulk rename");
        action.sortOrder = 30;
        action.enabled = [this] { return !currentTargets().isEmpty(); };
        action.trigger = [this] { openFeatureTab(QStringLiteral("core.bulkrename")); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.addToSet");
        action.icon = QStringLiteral("list-plus");
        action.group = QStringLiteral("Select");
        action.opensFeature = QStringLiteral("core.filesets");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Add to set");
        // No key, deliberately. This carried Ctrl+Shift+S, which is the window's
        // binding for Folder sizes -- so the menu advertised it beside two
        // entries and somebody pressing it to add a file to a set started a
        // measurement of everything in view. A key of its own is a decision
        // about somebody's fingers rather than a fix for a wrong label, so the
        // label goes and the menu tells the truth. See MOLE-396.
        action.sortOrder = 30;
        action.enabled = [this] { return !currentTargets().isEmpty(); };
        action.trigger = [this] {
            // Into the most recent set, or a new one when there is none. The
            // set tab is then opened so the result is visible rather than
            // silently filed away.
            const QVariantList choices = setChoices();
            const QString id = choices.isEmpty()
                ? QString()
                : choices.last().toMap().value(QStringLiteral("id")).toString();
            addToSet(id, QStringLiteral("New set"));
            openStandingTab(QStringLiteral("core.filesets"));
        };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        // openStandingTab() for this and the three below: each is a tab ADR-0032 calls
        // a standing tool, and openFeatureTab() always builds a new one -- so
        // triggering the entry twice left two tabs over one store, each with its own
        // idea of what was current. MOLE-206 built openStandingTab() and gave it to
        // the sets; this is the rest of the list, four tickets later. See MOLE-259.
        action.id = QStringLiteral("mole.tools.reports");
        action.icon = QStringLiteral("clipboard-list");
        action.group = QStringLiteral("Analyse");
        action.opensFeature = QStringLiteral("core.reports");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Saved reports");
        action.sortOrder = 50;
        action.enabled = [] { return true; };
        action.trigger = [this] { openStandingTab(QStringLiteral("core.reports")); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.indexes");
        action.icon = QStringLiteral("database");
        action.group = QStringLiteral("Watch");
        action.opensFeature = QStringLiteral("core.indexes");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Indexes");
        action.sortOrder = 55;
        // Always available, for the same reason as the tracking list below: the
        // reason to open it is usually that a search answered from something
        // older than you thought, and nothing else points you at it.
        action.enabled = [] { return true; };
        action.trigger = [this] { openStandingTab(QStringLiteral("core.indexes")); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.alerts");
        action.icon = QStringLiteral("bell");
        action.group = QStringLiteral("Watch");
        action.opensFeature = QStringLiteral("core.alerts");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Alerts");
        action.sortOrder = 60;
        action.enabled = [] { return true; };
        action.trigger = [this] { openStandingTab(QStringLiteral("core.alerts")); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.automation");
        action.icon = QStringLiteral("calendar-clock");
        action.group = QStringLiteral("Watch");
        action.opensFeature = QStringLiteral("core.automation");
        action.section = MenuAction::Section::Workflows;
        action.title = QStringLiteral("Scheduled jobs");
        action.sortOrder = 70;
        // Always available: the reason to open it is usually that something is
        // failing, which is exactly when nothing else points you at it.
        action.enabled = [] { return true; };
        action.trigger = [this] { openStandingTab(QStringLiteral("core.automation")); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.compress");
        action.icon = QStringLiteral("file-archive");
        action.group = QStringLiteral("Archive");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Compress…");
        action.iconText = QStringLiteral("\U0001F5DC");
        action.sortOrder = 25;
        // Absent rather than greyed out in a build without libarchive: there is
        // nothing to explain, the feature simply is not there. See ADR-0007.
        action.enabled = [this] { return canCompress() && !currentLocation().isEmpty(); };
        action.trigger = [this] { emit compressionRequested(); };
        if (canCompress())
            m_actions->addAction(std::move(action));
    }
    {
        // F7's dialog, reached from the menu and the palette as well. The pane owns
        // the dialog; this only says which pane is meant, so there is one dialog and
        // one code path whichever way somebody came in. See MOLE-509.
        MenuAction action;
        action.id = QStringLiteral("mole.tools.newFolder");
        action.icon = QStringLiteral("folder-plus");
        action.group = QStringLiteral("Organise");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("New folder…");
        action.iconText = QStringLiteral("\U0001F4C1");
        action.sortOrder = 5;
        // Greyed out on a drive that cannot make one -- an archive, a read-only
        // share -- rather than failing after a name has been typed.
        action.enabled = [this] {
            const QString here = currentLocation();
            if (here.isEmpty() || !m_vfs)
                return false;
            const FileSystemPtr fs = m_vfs->resolve(VfsUri::fromString(here));
            return fs && fs->capabilities().testFlag(VfsCapability::MakeDirectory);
        };
        action.trigger = [this] {
            if (QObject* pane = currentTabProperty("activePane").value<QObject*>())
                emit newFolderRequested(pane);
        };
        m_actions->addAction(std::move(action));
    }
    // The four things a file manager is for, and the two selection commands.
    // They were keys handled inside the file pane and nothing else -- F2, F5,
    // F6, F8 and Delete, Ctrl+A, * -- so the menu and the palette could not
    // reach them, and somebody working with a pointer could not rename or
    // delete a file at all. Done the way New folder… is: the pane owns the
    // dialog, the action only says which pane is meant and what was asked, and
    // the pane's keys run these same actions. The keys are declared by the pane,
    // where they are bound. See MOLE-544 and MOLE-509.
    {
        const auto activeTargets = [this]() -> int {
            QObject* pane = currentTabProperty("activePane").value<QObject*>();
            int count = 0;
            if (pane && pane->metaObject()->indexOfMethod("targetCount()") >= 0)
                QMetaObject::invokeMethod(pane, "targetCount", Q_RETURN_ARG(int, count));
            return count;
        };
        const auto hereCan = [this](VfsCapability capability) {
            const QString here = currentLocation();
            if (here.isEmpty() || !m_vfs)
                return false;
            const FileSystemPtr fs = m_vfs->resolve(VfsUri::fromString(here));
            return fs && fs->capabilities().testFlag(capability);
        };
        const auto hasRows = [this] {
            QObject* pane = currentTabProperty("activePane").value<QObject*>();
            auto* files = pane ? pane->property("files").value<QAbstractItemModel*>() : nullptr;
            return files && files->rowCount() > 0;
        };

        struct Operation
        {
            QString id;
            QString operation;
            QString title;
            int sortOrder;
            std::function<bool()> enabled;
            QString icon;
            QString group;
        };
        const Operation operations[] = {
            // Rename renames the row under the cursor, as F2 always has.
            { QStringLiteral("mole.ops.rename"), QStringLiteral("rename"), QStringLiteral("Rename…"), 1,
                [this, activeTargets, hereCan] {
                    QObject* pane = currentTabProperty("activePane").value<QObject*>();
                    return activeTargets() > 0 && pane && !pane->property("currentName").toString().isEmpty()
                        && hereCan(VfsCapability::Rename);
                },
                QStringLiteral("pencil"), QStringLiteral("Organise") },
            { QStringLiteral("mole.ops.copy"), QStringLiteral("copy"), QStringLiteral("Copy…"), 2,
                [activeTargets] { return activeTargets() > 0; }, QStringLiteral("copy"),
                QStringLiteral("Organise") },
            // A move takes the files away from here, so the drive has to be able
            // to let go of them -- an archive cannot.
            { QStringLiteral("mole.ops.move"), QStringLiteral("move"), QStringLiteral("Move…"), 3,
                [activeTargets, hereCan] { return activeTargets() > 0 && hereCan(VfsCapability::Delete); },
                QStringLiteral("folder-input"), QStringLiteral("Organise") },
            { QStringLiteral("mole.ops.delete"), QStringLiteral("delete"), QStringLiteral("Delete…"), 4,
                [activeTargets, hereCan] { return activeTargets() > 0 && hereCan(VfsCapability::Delete); },
                QStringLiteral("trash-2"), QStringLiteral("Organise") },
            { QStringLiteral("mole.ops.selectAll"), QStringLiteral("selectAll"), QStringLiteral("Select all"),
                50, hasRows, QStringLiteral("check-check"), QStringLiteral("Select") },
            { QStringLiteral("mole.ops.invertSelection"), QStringLiteral("invertSelection"),
                QStringLiteral("Invert selection"), 51, hasRows, QStringLiteral("arrow-left-right"),
                QStringLiteral("Select") },
        };
        for (const Operation& operation : operations) {
            MenuAction action;
            action.id = operation.id;
            action.icon = operation.icon;
            action.group = operation.group;
            action.section = MenuAction::Section::Operations;
            action.title = operation.title;
            action.sortOrder = operation.sortOrder;
            action.enabled = operation.enabled;
            const QString what = operation.operation;
            action.trigger = [this, what] {
                if (QObject* pane = currentTabProperty("activePane").value<QObject*>())
                    emit paneOperationRequested(pane, what);
            };
            m_actions->addAction(std::move(action));
        }
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.extract");
        action.icon = QStringLiteral("package-open");
        action.group = QStringLiteral("Archive");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Extract…");
        action.iconText = QStringLiteral("\U0001F4E4");
        action.sortOrder = 26;
        action.enabled = [this] { return canExtract(); };
        action.trigger = [this] { emit extractionRequested(); };
        // Absent, like Compress…, in a build where nothing can mount an archive.
        if (!mountableSuffixes().isEmpty())
            m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.folderSizes");
        action.icon = QStringLiteral("ruler");
        action.group = QStringLiteral("Measure");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Folder sizes");
        action.iconText = QStringLiteral("\u2211");
        action.sortOrder = 35;
        action.enabled = [this] { return !currentLocation().isEmpty(); };
        action.trigger = [this] { measureFolderSizes(); };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.tools.indexFolder");
        action.icon = QStringLiteral("scan");
        action.group = QStringLiteral("Measure");
        action.section = MenuAction::Section::Operations;
        action.title = QStringLiteral("Index this folder");
        action.iconText = QStringLiteral("\u26C1");
        action.sortOrder = 40;
        action.enabled = [this] { return currentTabProperty("activePane").value<QObject*>() != nullptr; };
        action.trigger = [this] {
            QObject* pane = currentTabProperty("activePane").value<QObject*>();
            if (!pane)
                return;
            // Read before the tab changes under us, because opening one makes a
            // different pane current.
            const QString uri = pane->property("currentUri").toString();
            const QString label = pane->property("locationName").toString();
            // The dialog rather than a scan: this entry is the one somebody
            // finds first, and it used to start the slowest and least complete
            // scan Mole has with none of its four options asked for. Two doors
            // onto one operation, and now they are the same door.
            if (openFeatureTab(QStringLiteral("mole.livesearch")) < 0)
                return;
            emit indexFolderRequested(uri, label);
        };
        m_actions->addAction(std::move(action));
    }

    // --- Help ---------------------------------------------------------
    //
    // The two dialogs live in QML, so these only announce that they were
    // picked and the shell opens the right one.
    // F1 is not named here either: the window declares it for
    // mole.help.shortcuts, the same as every other key.
    for (const auto& [id, title, sortOrder] :
        { std::tuple { QStringLiteral("mole.help.shortcuts"), QStringLiteral("Keyboard shortcuts"), 10 },
            std::tuple { QStringLiteral("mole.help.plugins"), QStringLiteral("Plugins"), 20 },
            std::tuple { QStringLiteral("mole.help.about"), QStringLiteral("About"), 30 } }) {
        MenuAction action;
        action.id = id;
        action.section = MenuAction::Section::Help;
        action.icon = id == QLatin1String("mole.help.shortcuts") ? QStringLiteral("keyboard")
            : id == QLatin1String("mole.help.plugins")           ? QStringLiteral("puzzle")
                                                                 : QStringLiteral("info");
        action.group
            = id == QLatin1String("mole.help.shortcuts") ? QStringLiteral("Help") : QStringLiteral("About");
        action.title = title;
        action.sortOrder = sortOrder;
        const QString actionId = id;
        action.trigger = [this, actionId] { emit dialogRequested(actionId); };
        m_actions->addAction(std::move(action));
    }

    // And the one Help entry that is not a dialog: whether Mole looks for a newer
    // version of itself when it starts.
    //
    // **A notice nobody can switch off is not a notice anybody should ship**, which
    // is why this is in the same ticket as the notice. Default on, which is the
    // author's decision of 2026-09-01 and the reason docs/network.md has to say the
    // request happens at all.
    //
    // Unticking stops the check and does nothing else: it does not clear which
    // version was announced, does not clear the stored ETag, and does not take
    // anything off the screen. Ticking it again resumes, and the week of silence
    // still applies -- a switch that reset the state would be a switch people use
    // to force a check, which is not what it is. See UpdateCheck.h.
    {
        MenuAction action;
        action.id = QStringLiteral("mole.help.updates");
        action.icon = QStringLiteral("download");
        action.group = QStringLiteral("About");
        action.section = MenuAction::Section::Help;
        action.title = QStringLiteral("Check for new versions");
        action.sortOrder = 40;
        // Set apart from the three dialogs above, because it is not one.
        action.separatorBefore = true;
        // Read when the menu opens rather than cached, which is what makes the tick
        // right after a restart without anybody invalidating anything.
        action.checked = [this] { return m_preferences->value(UpdateCheck::enabledKey(), true).toBool(); };
        action.trigger = [this] {
            const bool looking = m_preferences->value(UpdateCheck::enabledKey(), true).toBool();
            m_preferences->setValue(UpdateCheck::enabledKey(), !looking);
        };
        m_actions->addAction(std::move(action));
    }
}

QString AppController::currentLocation() const
{
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    return pane ? pane->property("currentUri").toString() : QString();
}

namespace {

    /// Calls a method on whatever object is given, when there is one. The four
    /// routed keys differ only in the name, so the resolution lives in one place.
    void invokeOn(QObject* target, const char* method)
    {
        if (target)
            QMetaObject::invokeMethod(target, method);
    }

} // namespace

void AppController::previewCurrent()
{
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    if (!pane)
        return;
    QObject* files = pane->property("files").value<QObject*>();
    if (!files)
        return;

    const int row = pane->property("currentIndex").toInt();
    bool isDir = false;
    QMetaObject::invokeMethod(files, "isDirAt", Q_RETURN_ARG(bool, isDir), Q_ARG(int, row));
    if (isDir) {
        bool opened = false;
        QMetaObject::invokeMethod(pane, "activate", Q_RETURN_ARG(bool, opened), Q_ARG(int, row));
        return;
    }

    const QString file = currentFile();
    if (!file.isEmpty())
        previewFile(file);
}

void AppController::goUpInCurrentPane()
{
    invokeOn(currentTabProperty("activePane").value<QObject*>(), "goUp");
}

void AppController::goBackInCurrentPane()
{
    invokeOn(currentTabProperty("activePane").value<QObject*>(), "goBack");
}

void AppController::goForwardInCurrentPane()
{
    invokeOn(currentTabProperty("activePane").value<QObject*>(), "goForward");
}

QString AppController::currentFile() const
{
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    if (!pane)
        return {};

    QObject* files = pane->property("files").value<QObject*>();
    if (!files)
        return {};

    const int row = pane->property("currentIndex").toInt();
    QString uri;
    QMetaObject::invokeMethod(files, "uriAt", Q_RETURN_ARG(QString, uri), Q_ARG(int, row));

    bool isDir = false;
    QMetaObject::invokeMethod(files, "isDirAt", Q_RETURN_ARG(bool, isDir), Q_ARG(int, row));
    return isDir ? QString() : uri;
}

QString AppController::countOf(int count, const QString& singular, const QString& plural) const
{
    // Grouped by the locale, because the sites this replaced included two that
    // formatted the number and seven that did not -- so the same figure had
    // separators in one view and none in the next.
    return QStringLiteral("%1 %2").arg(QLocale().toString(count), count == 1 ? singular : plural);
}

QString AppController::pathTextFor(const QString& uri) const
{
    const VfsUri parsed = VfsUri::fromString(uri);
    if (!parsed.isValid())
        return {};

    // Native where there is one, so it can be pasted into a terminal or a file
    // dialog; the whole uri otherwise, because the path on its own would read as
    // local and would not be.
    const QString local = parsed.toLocalPath();
    return local.isEmpty() ? parsed.toString() : local;
}

QString AppController::uriForPathText(const QString& text) const
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return {};

    // Anything with a scheme is a uri already, so remote drives stay reachable
    // by typing. Normalised through VfsUri so ".." and a trailing slash mean the
    // same thing however the location was reached -- and handed back untouched
    // when it does not parse, because the caller's error is more use to somebody
    // than an empty field.
    if (trimmed.contains(QLatin1String("://"))) {
        const VfsUri parsed = VfsUri::fromString(trimmed);
        return parsed.isValid() ? parsed.toString() : trimmed;
    }

    return VfsUri::fromLocalPath(trimmed).toString();
}

void AppController::noteClipboard()
{
    const QMimeData* clipboard = QGuiApplication::clipboard()->mimeData();
    const bool offers = clipboard && clipboardOffersAPaste(*clipboard);
    if (offers == m_clipboardOffersAPaste)
        return;
    m_clipboardOffersAPaste = offers;
    scheduleActionsRefresh();
}

void AppController::pasteClipboard()
{
    auto* pane = qobject_cast<BrowserPaneController*>(currentTabProperty("activePane").value<QObject*>());
    const QMimeData* clipboard = QGuiApplication::clipboard()->mimeData();
    if (pane && clipboard)
        pane->pasteHere(*clipboard);
}

QString AppController::copyCurrentFolderPath()
{
    return copyPathAndSay(currentLocation(), QStringLiteral("Folder path copied"));
}

QString AppController::copySelectedFilePath()
{
    return copyPathAndSay(currentFile(), QStringLiteral("File path copied"));
}

QString AppController::copyDriveRootPath()
{
    if (!m_vfs)
        return {};

    const VfsUri here = VfsUri::fromString(currentLocation());
    if (!here.isValid())
        return {};

    const Mount mount = m_vfs->mountForUri(here);
    if (!mount.isValid())
        return {};

    return copyPathAndSay(mount.root.toString(), QStringLiteral("Drive path copied"));
}

QString AppController::copyPathAndSay(const QString& uri, const QString& title)
{
    const QString text = pathTextFor(uri);
    if (text.isEmpty())
        return {};

    // Guarded rather than assumed: there is no clipboard without a QGuiApplication,
    // and the headless tests run without one. The text is returned either way, so
    // what would have been copied is still testable.
    if (QClipboard* clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);

    // Said out loud, because a clipboard gives no feedback of its own and three
    // actions that all copy "a path" are easy to confuse.
    emit notification(static_cast<int>(EventBus::Severity::Info), title, text);
    return text;
}

void AppController::whenReadable(const QStringList& uris, std::function<void()> then)
{
    for (const QString& uri : uris) {
        const VfsUri target = VfsUri::fromString(uri);
        const FileSystemPtr fs = m_vfs ? m_vfs->resolve(target) : nullptr;
        if (!fs || !fs->needsPassphrase(target))
            continue;
        const Mount mount = m_vfs->mountForUri(target);
        m_waitingOnPassphrase = WaitingOnPassphrase { uris, std::move(then), mount.root };
        // The archive's own file name: which archive is the question, and a
        // mount's display name already is that.
        emit archivePassphraseRequested(mount.displayName);
        return;
    }
    then();
}

void AppController::supplyArchivePassphrase(const QString& passphrase)
{
    if (!m_waitingOnPassphrase) {
        emit archivePassphraseAttempted(false, QStringLiteral("Nothing is waiting for a password"));
        return;
    }
    const FileSystemPtr fs = m_vfs ? m_vfs->resolve(m_waitingOnPassphrase->archive) : nullptr;
    if (!fs) {
        // The archive was closed while the dialog was open. Nothing to read.
        m_waitingOnPassphrase.reset();
        emit archivePassphraseAttempted(false, QStringLiteral("The archive is no longer open"));
        return;
    }
    // The error says why and never what was typed: see ArchiveFileSystem.
    const Result<void> accepted = fs->supplyPassphrase(passphrase);
    if (!accepted.ok()) {
        emit archivePassphraseAttempted(false, accepted.error().message);
        return;
    }
    WaitingOnPassphrase waiting = std::move(*m_waitingOnPassphrase);
    m_waitingOnPassphrase.reset();
    emit archivePassphraseAttempted(true, {});
    // Again from the top rather than straight to `then`: what was waiting may
    // reach into a second encrypted archive, and that one asks next.
    whenReadable(waiting.uris, std::move(waiting.then));
}

void AppController::abandonArchivePassphrase()
{
    m_waitingOnPassphrase.reset();
}

void AppController::transferWhenReadable(
    QObject* controller, bool move, const QString& targetName, const QString& conflict)
{
    if (!controller)
        return;
    QVariantMap plan;
    QMetaObject::invokeMethod(controller, "transferPlan", Q_RETURN_ARG(QVariantMap, plan));
    const QPointer<QObject> tab(controller);
    whenReadable(plan.value(QStringLiteral("sources")).toStringList(), [tab, move, targetName, conflict] {
        // The tab may have been closed while the password was being typed.
        if (tab) {
            QMetaObject::invokeMethod(
                tab, "runTransfer", Q_ARG(bool, move), Q_ARG(QString, targetName), Q_ARG(QString, conflict));
        }
    });
}

void AppController::previewFile(const QString& uri)
{
    if (uri.isEmpty())
        return;
    whenReadable({ uri }, [this, uri] { showInPreview(uri); });
}

void AppController::showInPreview(const QString& uri)
{

    // One preview tab, reused. Pressing F3 on twenty files should not leave
    // twenty tabs behind. Not openStandingTab(): a preview is not a standing
    // tool and has to be told which file it is about.
    const int existing = m_tabs->rowOfFeature(QStringLiteral("mole.preview"));
    if (existing >= 0) {
        if (QObject* controller = m_tabs->controllerAt(existing)) {
            QMetaObject::invokeMethod(controller, "open", Q_ARG(QString, uri));
            m_tabs->setCurrentIndex(existing);
            return;
        }
    }

    const int row = m_tabs->openTab(QStringLiteral("mole.preview"));
    if (row < 0)
        return;
    if (QObject* controller = m_tabs->controllerAt(row))
        QMetaObject::invokeMethod(controller, "open", Q_ARG(QString, uri));
}

QStringList AppController::currentTargets() const
{
    QObject* controller = m_tabs ? m_tabs->currentController() : nullptr;
    if (!controller)
        return {};

    // Asked for by name, not by type. Anything that can say what it is aimed at
    // -- a browser pane's selection, a set's members, whatever a plugin adds --
    // answers the same question, so an operation never learns what a set is.
    if (controller->metaObject()->indexOfMethod("targetUris()") >= 0) {
        QStringList uris;
        if (QMetaObject::invokeMethod(controller, "targetUris", Q_RETURN_ARG(QStringList, uris))
            && !uris.isEmpty()) {
            return uris;
        }
    }

    // The pane's own selection, for a tab that has a pane and did not answer
    // above. It is asked of the *current* controller, so a tab with no pane -- a
    // set, a duplicate scan, a list of results -- answers nothing here rather
    // than borrowing a browser's selection: currentTabProperty() reads the
    // property off the controller in front of the user, and a controller without
    // an activePane property gives an invalid QVariant. Written down because it
    // reads like a fallback to "whatever the file manager last had", and is not.
    // See ARCHITECTURE.md, "Acting on a list of things", and MOLE-408.
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    if (!pane)
        return {};
    QObject* files = pane->property("files").value<QObject*>();
    if (!files)
        return {};

    QStringList selected;
    QMetaObject::invokeMethod(files, "selectedUris", Q_RETURN_ARG(QStringList, selected));
    return selected;
}

QStringList AppController::currentTargetsOrCursor() const
{
    QStringList ticked = currentTargets();
    if (!ticked.isEmpty())
        return ticked;

    // Nothing ticked means "whatever the cursor is on", which is what every other
    // operation here does and what a commander-style manager has always done.
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    QObject* files = pane ? pane->property("files").value<QObject*>() : nullptr;
    if (!files)
        return {};

    const int row = pane->property("currentIndex").toInt();
    QString uri;
    QMetaObject::invokeMethod(files, "uriAt", Q_RETURN_ARG(QString, uri), Q_ARG(int, row));
    if (!uri.isEmpty())
        ticked.append(uri);
    return ticked;
}

QStringList AppController::selectedFolders() const
{
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    if (!pane)
        return {};

    QObject* files = pane->property("files").value<QObject*>();
    if (!files)
        return {};

    QStringList selected;
    QMetaObject::invokeMethod(files, "selectedUris", Q_RETURN_ARG(QStringList, selected));

    QStringList folders;
    for (const QString& uri : selected) {
        int row = -1;
        QMetaObject::invokeMethod(files, "rowOfUri", Q_RETURN_ARG(int, row), Q_ARG(QString, uri));
        bool isDir = false;
        QMetaObject::invokeMethod(files, "isDirAt", Q_RETURN_ARG(bool, isDir), Q_ARG(int, row));
        if (isDir)
            folders.append(uri);
    }
    return folders;
}

QString AppController::compressionSubject() const
{
    const QStringList targets = currentTargetsOrCursor();
    if (targets.isEmpty()) {
        const QString here = currentLocation();
        return here.isEmpty() ? QString()
                              : QStringLiteral("the folder %1").arg(VfsUri::fromString(here).fileName());
    }
    if (targets.size() == 1)
        return VfsUri::fromString(targets.first()).fileName();
    return QStringLiteral("%1 selected items").arg(targets.size());
}

QVariantList AppController::compressionTargets() const
{
    QStringList uris = currentTargetsOrCursor();
    // The folder in view is what gets packed when there is no row at all, and it is
    // as much a target as anything ticked -- so it is listed the same way.
    if (uris.isEmpty() && !currentLocation().isEmpty())
        uris.append(currentLocation());

    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    QObject* files = pane ? pane->property("files").value<QObject*>() : nullptr;

    QVariantList out;
    out.reserve(uris.size());
    for (const QString& uri : uris) {
        bool isDir = false;
        if (files) {
            int row = -1;
            QMetaObject::invokeMethod(files, "rowOfUri", Q_RETURN_ARG(int, row), Q_ARG(QString, uri));
            if (row >= 0)
                QMetaObject::invokeMethod(files, "isDirAt", Q_RETURN_ARG(bool, isDir), Q_ARG(int, row));
            else
                isDir = uri == currentLocation(); // the folder in view is not a row in it
        }
        out.append(QVariantMap { { QStringLiteral("name"), VfsUri::fromString(uri).fileName() },
            { QStringLiteral("isDir"), isDir } });
    }
    return out;
}

bool AppController::formatSupportsPassword(const QString& format) const
{
    // Asked of whatever writes that format rather than known here. Only zip
    // carries a password -- a tar has no notion of one and gzip and xz encrypt
    // nothing -- but which kinds those are is the archiver's fact, not the
    // shell's. See ADR-0101.
    return m_archives && m_archives->format(format).takesPassword;
}

bool AppController::canCompress() const
{
    // A runtime question now, and it used to be a compile-time one: `#ifdef
    // MOLE_HAVE_ARCHIVE`, decided by whether the library was there when mole_ui
    // was built. Nothing registered means nothing can pack, which is what a build
    // without libarchive produces -- its archive plugin is not built either.
    return m_archives && m_archives->canCompress();
}

QStringList AppController::compressionFormats() const
{
    QStringList names;
    if (!m_archives)
        return names;
    for (const IArchiver::Format& format : m_archives->formats())
        names.append(format.id);
    return names;
}

QString AppController::suggestedArchiveName(const QString& format) const
{
    if (!m_archives)
        return {};
    const IArchiver::Format kind = m_archives->format(format);
    if (kind.id.isEmpty())
        return {};

    // The base name is the shell's own business -- it is about what is selected
    // and where -- and only the suffix comes from whatever writes the format.
    const QStringList targets = currentTargetsOrCursor();
    const QString here = currentLocation();
    // One item takes its own name; several take the folder's, because "3 items.zip"
    // tells you nothing a month later.
    QString base;
    if (targets.size() == 1)
        base = VfsUri::fromString(targets.first()).fileName();
    else if (!here.isEmpty())
        base = VfsUri::fromString(here).fileName();
    if (base.isEmpty())
        base = QStringLiteral("archive");

    // A name like "notes.txt" becomes "notes.zip" rather than "notes.txt.zip".
    const int dot = base.lastIndexOf(QLatin1Char('.'));
    if (dot > 0)
        base = base.left(dot);
    return base + kind.suffix;
}

QString AppController::archiveNameForFormat(const QString& currentName, const QString& format) const
{
    if (!m_archives)
        return {};
    const IArchiver::Format kind = m_archives->format(format);
    if (kind.id.isEmpty())
        return {};

    // The base is kept -- including any dots in it -- because changing the kind
    // must not throw away a name somebody typed. Which suffixes are suffixes
    // rather than part of a name is read off what can be written, longest first
    // so `.tar.gz` is recognised before `.gz`.
    QString base = currentName.trimmed();
    if (base.isEmpty())
        return suggestedArchiveName(format);

    QStringList suffixes;
    for (const IArchiver::Format& known : m_archives->formats()) {
        if (!known.suffix.isEmpty())
            suffixes.append(known.suffix);
    }
    std::sort(suffixes.begin(), suffixes.end(),
        [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (const QString& suffix : std::as_const(suffixes)) {
        if (base.endsWith(suffix, Qt::CaseInsensitive)) {
            base.chop(suffix.size());
            break;
        }
    }
    if (base.isEmpty())
        return suggestedArchiveName(format);
    return base + kind.suffix;
}

bool AppController::formatTakesOneFileOnly(const QString& format) const
{
    return m_archives && m_archives->format(format).holdsOneFileOnly;
}

void AppController::compressSelection(
    const QString& archiveName, const QString& format, const QString& passphrase, bool removeSources)
{
    if (!m_archives || !m_archives->canCompress()) {
        // The same words as before, and they are still the reason: a build
        // without libarchive builds no archive plugin, so nothing registers an
        // archiver and there is nothing here that could pack anything.
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Cannot compress"),
            QStringLiteral("This build was made without libarchive"));
        return;
    }

    QStringList targets = currentTargetsOrCursor();
    const QString here = currentLocation();
    if (targets.isEmpty() && !here.isEmpty())
        targets.append(here);
    if (targets.isEmpty() || archiveName.trimmed().isEmpty())
        return;

    IArchiver::Request request;
    request.formatId = format;
    request.passphrase = passphrase;
    request.removeSourcesWhenDone = removeSources;
    for (const QString& uri : targets)
        request.sources.append(VfsUri::fromString(uri));

    // Beside what is being packed, which is where anyone would look for it.
    const VfsUri folder = here.isEmpty() ? request.sources.first().parent() : VfsUri::fromString(here);
    request.target = folder.child(archiveName.trimmed());

    if (!m_archives->compress(request)) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Cannot compress"),
            QStringLiteral("Nothing here can write a %1").arg(format));
    }
}

QStringList AppController::mountableSuffixes() const
{
    QStringList out;
    if (!m_vfs)
        return out;
    for (IFileSystemFactory* factory : m_vfs->factories())
        out += factory->mountableFileSuffixes();
    return out;
}

QStringList AppController::extractionTargets() const
{
    const QStringList targets = currentTargetsOrCursor();
    // Every one of them or none: an extraction of three archives and a text
    // file would have to decide what to do with the text file, and the honest
    // answer is that the action is not for that selection.
    for (const QString& uri : targets) {
        if (!isMountableArchive(uri) || VfsUri::fromString(uri).toLocalPath().isEmpty())
            return {};
    }
    return targets;
}

bool AppController::canExtract() const
{
    return !extractionTargets().isEmpty();
}

QVariantMap AppController::extractionPlan() const
{
    QVariantMap plan;
    const QStringList targets = extractionTargets();
    plan.insert(QStringLiteral("count"), static_cast<int>(targets.size()));
    if (targets.isEmpty())
        return plan;

    const VfsUri first = VfsUri::fromString(targets.first());
    const QString besideLocal = QFileInfo(first.toLocalPath()).absolutePath();
    plan.insert(QStringLiteral("besidePath"), QDir::toNativeSeparators(besideLocal));
    if (targets.size() == 1) {
        plan.insert(QStringLiteral("archiveName"), first.fileName());
        const QDir beside(besideLocal);
        plan.insert(QStringLiteral("folderName"),
            extraction::freeName(extraction::folderNameFor(first.fileName(), mountableSuffixes()),
                [&beside](const QString& name) { return QFileInfo::exists(beside.filePath(name)); }));
    }

    // The other pane, when there is one to unpack into and it can be written to.
    // A browser in single view has an other pane too; it is not on screen, so it
    // is not a choice anybody can see they are making.
    QObject* other = currentTabProperty("otherPane").value<QObject*>();
    if (other && currentTabProperty("splitEnabled").toBool()) {
        const VfsUri there = VfsUri::fromString(other->property("currentUri").toString());
        const FileSystemPtr fs = m_vfs ? m_vfs->resolve(there) : nullptr;
        if (fs && fs->capabilities().testFlag(VfsCapability::Write))
            plan.insert(QStringLiteral("otherPanePath"), other->property("displayPath").toString());
    }
    return plan;
}

void AppController::extractSelection(bool intoOtherPane, const QString& folderName, const QString& conflict)
{
    const QStringList targets = extractionTargets();
    if (targets.isEmpty())
        return;

    VfsUri into = VfsUri::fromString(targets.first()).parent();
    if (intoOtherPane) {
        QObject* other = currentTabProperty("otherPane").value<QObject*>();
        if (!other)
            return;
        into = VfsUri::fromString(other->property("currentUri").toString());
    }
    const TransferTask::Conflict onConflict = conflict == QLatin1String("overwrite")
        ? TransferTask::Conflict::Overwrite
        : conflict == QLatin1String("skip") ? TransferTask::Conflict::Skip
                                            : TransferTask::Conflict::Fail;
    extractArchives(targets, into, !intoOtherPane, folderName, onConflict);
}

void AppController::extractArchives(const QStringList& archiveUris, const VfsUri& into, bool freeNames,
    const QString& folderName, TransferTask::Conflict conflict, std::function<void(Task*)> submitted)
{
    const FileSystemPtr target = m_vfs ? m_vfs->resolve(into) : nullptr;
    if (!target || !target->capabilities().testFlag(VfsCapability::Write)) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Cannot extract"),
            QStringLiteral("%1 cannot be written to").arg(into.toString()));
        return;
    }

    // The mounts this extraction made for itself, taken away again when it is
    // over -- finished, or abandoned at the password. Internal ones: a mount is
    // how anything in Mole reads a file, and an extraction is somebody reading
    // a file, not a place in the sidebar or a tab. See Mount::internal and
    // MOLE-310.
    struct MountsMade
    {
        QPointer<VfsManager> vfs;
        QStringList ids;
        ~MountsMade()
        {
            if (vfs) {
                for (const QString& id : std::as_const(ids))
                    vfs->removeMount(id);
            }
        }
    };
    auto made = std::make_shared<MountsMade>();
    made->vfs = m_vfs;

    const QStringList suffixes = mountableSuffixes();
    const QString intoLocal = into.toLocalPath();
    QStringList namesSoFar;
    QList<extraction::Item> items;
    QStringList roots;
    for (const QString& uri : archiveUris) {
        const VfsUri archive = VfsUri::fromString(uri);
        const QString localPath = archive.toLocalPath();
        IFileSystemFactory* opener = nullptr;
        for (IFileSystemFactory* factory : m_vfs->factories()) {
            if (factory->mountableFileSuffixes().contains(archive.suffix())) {
                opener = factory;
                break;
            }
        }
        if (!opener || localPath.isEmpty())
            continue;

        extraction::Item item;
        item.root = opener->rootUriForFile(localPath);
        item.archiveName = archive.fileName();
        // An archive already open in a tab is read through that mount, which is
        // also where any password given for it is held.
        item.archive = m_vfs->resolve(item.root);
        if (!item.archive) {
            QString error;
            FileSystemPtr inside = opener->create(opener->configForFile(localPath), &error);
            if (!inside) {
                emit notification(static_cast<int>(EventBus::Severity::Warning),
                    QStringLiteral("Cannot extract %1").arg(archive.fileName()), error);
                continue;
            }
            Mount mount;
            mount.displayName = archive.fileName();
            mount.root = item.root;
            mount.fileSystem = std::move(inside);
            mount.internal = true;
            const QString id = m_vfs->addMount(std::move(mount));
            if (id.isEmpty())
                continue;
            made->ids.append(id);
            item.archive = m_vfs->mount(id).fileSystem;
        }

        QString name = archiveUris.size() == 1 && !folderName.trimmed().isEmpty()
            ? folderName.trimmed()
            : extraction::folderNameFor(archive.fileName(), suffixes);
        if (freeNames) {
            const QDir there(intoLocal);
            name = extraction::freeName(name, [&](const QString& candidate) {
                return namesSoFar.contains(candidate)
                    || (!intoLocal.isEmpty() && QFileInfo::exists(there.filePath(candidate)));
            });
        }
        namesSoFar.append(name);
        item.folderName = name;
        roots.append(item.root.toString());
        items.append(item);
    }
    if (items.isEmpty())
        return;

    // Read first, and off the thread that draws: listing a tar.gz is a pass over
    // the whole of it, and it is the listing that says whether any member is
    // encrypted. Only then can the password be asked for -- once, before the
    // copy, rather than once per file inside it.
    //
    // As a task, on the first archive's lane and with the task's own token, so
    // cancelling and the quit grace reach it. It went to QtConcurrent::run and
    // round the task manager before. See MOLE-535.
    auto* reading = new CallTask(QStringLiteral("Read %1").arg(items.first().archiveName),
        items.first().archive, [items](const CancelToken& cancel) {
            for (const extraction::Item& item : items) {
                if (cancel.isCancelled())
                    return;
                item.archive->list(item.root, cancel);
            }
        });
    // Single shot, so the handler -- and the mounts it keeps alive through
    // `made` -- goes as soon as it has run, rather than with the finished task,
    // which is kept for a while afterwards.
    connect(
        reading, &Task::finished, this,
        [this, reading, items, roots, target, into, conflict, made, submitted]() {
            // A listing that was stopped -- quitting, or Cancel all -- is not an
            // extraction anybody still wants.
            if (reading->state() == Task::State::Cancelled)
                return;
            whenReadable(roots, [this, items, target, into, conflict, made, submitted]() {
                TransferTask* task = extraction::makeTask({ items, target, into, conflict });
                if (!task)
                    return;
                // Its own copy, through an init-capture: copying `made` from the
                // enclosing lambda's members keeps their const on GCC 11, where
                // the AppImage is built, and reset() then does not compile. See
                // MOLE-549.
                connect(task, &Task::finished, this, [this, task, into, kept = made]() mutable {
                    if (!task->failures().isEmpty()) {
                        emit notification(static_cast<int>(EventBus::Severity::Warning),
                            QStringLiteral("Some files were not extracted"),
                            task->failures().mid(0, 5).join(QLatin1String("; ")));
                    }
                    m_events->postDirectoryChanged(into);
                    kept.reset();
                });
                if (submitted)
                    submitted(task);
                m_taskManager->submit(task);
            });
        },
        Qt::SingleShotConnection);
    m_taskManager->submit(reading);
}

void AppController::measureFolderSizes()
{
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    QObject* files = pane ? pane->property("files").value<QObject*>() : nullptr;
    if (!files)
        return;

    // Ticked folders if there are any; otherwise every folder in the listing,
    // because "which of these is the big one" is the question being asked.
    QStringList targets = selectedFolders();
    if (targets.isEmpty())
        QMetaObject::invokeMethod(files, "folderUris", Q_RETURN_ARG(QStringList, targets));
    if (targets.isEmpty()) {
        emit notification(static_cast<int>(EventBus::Severity::Info), QStringLiteral("Nothing to measure"),
            QStringLiteral("There are no folders in this listing"));
        return;
    }

    QList<VfsUri> folders;
    folders.reserve(targets.size());
    for (const QString& uri : targets)
        folders.append(VfsUri::fromString(uri));

    FileSystemPtr fs = m_vfs->resolve(folders.first());
    if (!fs) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Cannot measure"),
            QStringLiteral("No drive is mounted for %1").arg(folders.first().toString()));
        return;
    }

    auto* task = new FolderSizesTask(fs, folders);
    // Guarded by a QPointer: the answers arrive over seconds and the listing they
    // were asked about may be gone by then, which is not an error -- the user
    // navigated away, and the measurement simply has nowhere to land.
    QPointer<QObject> model(files);
    connect(task, &FolderSizesTask::folderSized, this, [model](const VfsUri& folder, qint64 bytes, qint64) {
        if (!model)
            return;
        QMetaObject::invokeMethod(
            model, "setMeasuredSize", Q_ARG(QString, folder.toString()), Q_ARG(qint64, bytes));
    });
    m_taskManager->submit(task);
}

void AppController::analyseSelection()
{
    QStringList targets = selectedFolders();
    // A tab that names its own targets -- a set, say -- is taken at its word,
    // because there is no pane behind it to fall back to.
    if (targets.isEmpty())
        targets = currentTargets();
    // Nothing ticked means "this folder", which is what the user is looking at.
    if (targets.isEmpty()) {
        const QString here = currentLocation();
        if (here.isEmpty())
            return;
        targets.append(here);
    }

    const int row = m_tabs->openTab(QStringLiteral("mole.analysis"));
    if (row < 0)
        return;
    if (QObject* controller = m_tabs->controllerAt(row))
        QMetaObject::invokeMethod(controller, "analyse", Q_ARG(QStringList, targets));
}

void AppController::openReportFor(const QString& uri)
{
    if (uri.isEmpty())
        return;

    // Reuses an analysis tab already showing this folder rather than opening a
    // second one on the same thing.
    //
    // Asked with invokeMethod, the way currentTargets() ten lines above does it.
    // This read `controller->property("targetUris")` and no controller has such a
    // property -- targetUris() is an invokable -- so the comparison was always
    // against an invalid QVariant, the loop never matched, and Analyse folder
    // opened a new tab every time. See MOLE-395.
    for (int row = 0; row < m_tabs->rowCount(); ++row) {
        QObject* controller = m_tabs->controllerAt(row);
        if (!controller || controller->metaObject()->indexOfMethod("setTargets(QStringList)") < 0)
            continue;
        if (controller->metaObject()->indexOfMethod("targetUris()") < 0)
            continue;
        QStringList targets;
        if (!QMetaObject::invokeMethod(controller, "targetUris", Q_RETURN_ARG(QStringList, targets)))
            continue;
        if (targets == QStringList { uri }) {
            m_tabs->setCurrentIndex(row);
            return;
        }
    }

    const int row = m_tabs->openTab(QStringLiteral("mole.analysis"));
    if (row < 0)
        return;
    if (QObject* controller = m_tabs->controllerAt(row))
        QMetaObject::invokeMethod(controller, "setTargets", Q_ARG(QStringList, QStringList { uri }));
}

int AppController::addToSet(const QString& setId, const QString& newSetName)
{
    if (!m_sets)
        return 0;

    const QStringList targets = currentTargets();
    if (targets.isEmpty())
        return 0;

    QString id = setId;
    if (id.isEmpty()) {
        const FileSet created = m_sets->create(
            newSetName.trimmed().isEmpty() ? QStringLiteral("New set") : newSetName, targets);
        return created.count();
    }
    return m_sets->addTo(id, targets);
}

QVariantList AppController::setChoices() const
{
    QVariantList out;
    if (!m_sets)
        return out;
    const QList<FileSet> sets = m_sets->sets();
    for (const FileSet& set : sets) {
        out.append(QVariantMap { { QStringLiteral("id"), set.id }, { QStringLiteral("name"), set.name },
            { QStringLiteral("count"), set.count() } });
    }
    return out;
}

QString AppController::currentSetId() const
{
    QObject* controller = m_tabs ? m_tabs->currentController() : nullptr;
    if (!controller)
        return {};
    // By property, not by type, the same way currentTargets() finds targetUris():
    // a controller with a non-empty currentSetId is a tab whose subject is a set,
    // and nothing here has to learn what a set is. See MOLE-209.
    return controller->property("currentSetId").toString();
}

void AppController::watchActivePane()
{
    // The tab first, because the pane the keyboard is in changes inside a tab as
    // well as between tabs. Asked by signature rather than by cast, so a tab kind
    // the shell has never heard of simply does not answer.
    if (QObject* tab = m_tabs ? m_tabs->currentController() : nullptr) {
        if (tab->metaObject()->indexOfSignal("activePaneChanged()") >= 0) {
            connect(tab, SIGNAL(activePaneChanged()), this, SLOT(watchActivePane()), Qt::UniqueConnection);
        }
    }

    if (QObject* pane = currentTabProperty("activePane").value<QObject*>()) {
        if (pane->metaObject()->indexOfSignal("driveActionsChanged()") >= 0) {
            connect(
                pane, SIGNAL(driveActionsChanged()), this, SLOT(refreshDriveActions()), Qt::UniqueConnection);
        }
    }

    refreshDriveActions();
}

void AppController::refreshDriveActions()
{
    if (!m_actions)
        return;

    // Rebuilt wholesale, like the bookmarks and for the same reason: it is a
    // handful of entries and correctness beats cleverness. What is on offer
    // changes with every step of the cursor.
    static const QString prefix = QStringLiteral("mole.drive.");
    m_actions->removeActionsStartingWith(prefix);

    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    if (!pane)
        return;

    // Read rather than asked for. The drive was asked on a worker when the
    // cursor landed here; this is on the thread that draws, and a menu opening
    // must never wait on storage.
    const QVariantList offered = pane->property("driveActions").toList();

    int order = 300;
    for (const QVariant& entry : offered) {
        const QVariantMap fields = entry.toMap();
        const QString id = fields.value(QStringLiteral("id")).toString();
        const QString title = fields.value(QStringLiteral("title")).toString();
        if (id.isEmpty() || title.isEmpty())
            continue;

        MenuAction action;
        action.id = prefix + id;
        action.icon = QStringLiteral("hard-drive");
        action.group = QStringLiteral("Drive");
        // Something done to the file in front of you, which leaves you where you
        // were. See MenuAction::Section and docs/adr/0003-menu-sections.md -- a
        // drive's action is not a different question from a plugin's.
        action.section = MenuAction::Section::Operations;
        // The drive's own words. Nothing here knows what the action does, and a
        // title invented at this layer would be a guess shown as a label.
        action.title = title;
        action.sortOrder = order;
        action.separatorBefore = order == 300;
        order += 1;

        const bool enabled = fields.value(QStringLiteral("enabled"), true).toBool();
        action.enabled = [enabled] { return enabled; };
        action.trigger = [this, id] {
            if (QObject* active = currentTabProperty("activePane").value<QObject*>())
                QMetaObject::invokeMethod(active, "invokeDriveAction", Q_ARG(QString, id));
        };
        m_actions->addAction(std::move(action));
    }
}

void AppController::refreshBookmarkActions()
{
    if (!m_actions || !m_bookmarks)
        return;

    // Rebuilt wholesale rather than kept in sync row by row: the list is a
    // handful of entries and correctness beats cleverness here. The two entries
    // that act on where you are are rebuilt too, because what they act on -- a
    // folder or a set -- depends on which tab is in front of you, and an entry
    // that says "folder" while about to bookmark a set is worse than no entry.
    static const QString prefix = QStringLiteral("mole.bookmarks.");
    m_actions->removeActionsStartingWith(prefix);

    const bool aboutASet = !currentSetId().isEmpty();
    {
        MenuAction action;
        action.id = QStringLiteral("mole.bookmarks.add");
        action.icon = QStringLiteral("bookmark-plus");
        action.group = QStringLiteral("Manage");
        action.section = MenuAction::Section::Bookmarks;
        action.title = aboutASet ? QStringLiteral("Add this set") : QStringLiteral("Add current folder");
        action.sortOrder = 10;
        // The predicates read the tab again rather than trusting the title: the
        // title is a label rebuilt on a tab change, and these decide what happens.
        action.enabled = [this] {
            const QString set = currentSetId();
            if (!set.isEmpty())
                return !m_bookmarks->containsSet(set);
            const QString here = currentLocation();
            return !here.isEmpty() && !m_bookmarks->contains(here);
        };
        action.trigger = [this] {
            const QString set = currentSetId();
            if (!set.isEmpty()) {
                m_bookmarks->addSet(set);
                return;
            }
            m_bookmarks->add(currentLocation());
        };
        m_actions->addAction(std::move(action));
    }
    {
        MenuAction action;
        action.id = QStringLiteral("mole.bookmarks.remove");
        action.icon = QStringLiteral("bookmark-minus");
        action.group = QStringLiteral("Manage");
        action.section = MenuAction::Section::Bookmarks;
        action.title
            = aboutASet ? QStringLiteral("Remove this set") : QStringLiteral("Remove current folder");
        action.sortOrder = 20;
        action.enabled = [this] {
            const QString set = currentSetId();
            return set.isEmpty() ? m_bookmarks->contains(currentLocation()) : m_bookmarks->containsSet(set);
        };
        action.trigger = [this] {
            const QString set = currentSetId();
            if (!set.isEmpty()) {
                m_bookmarks->removeSet(set);
                return;
            }
            m_bookmarks->removeUri(currentLocation());
        };
        m_actions->addAction(std::move(action));
    }

    static const QString goPrefix = QStringLiteral("mole.bookmarks.go.");

    int order = 100;
    for (int row = 0; row < m_bookmarks->rowCount(); ++row) {
        const QModelIndex at = m_bookmarks->index(row, 0);
        const QString kind = at.data(BookmarkModel::KindRole).toString();
        const QString target = at.data(BookmarkModel::TargetRole).toString();

        MenuAction action;
        // A folder keeps the id it has always had. A set's id is not a uri, so it
        // gets its own form rather than being concatenated into the same space:
        // one id per bookmark, whatever it points at.
        action.id
            = kind == QLatin1String("set") ? goPrefix + QStringLiteral("set.") + target : goPrefix + target;
        action.section = MenuAction::Section::Bookmarks;
        action.icon = kind == QLatin1String("set") ? QStringLiteral("layers") : QStringLiteral("bookmark");
        action.group = QStringLiteral("Places");
        // The set's current name, read from the store by the model.
        action.title = at.data(BookmarkModel::NameRole).toString();
        action.sortOrder = order;
        action.separatorBefore = order == 100;
        action.trigger = [this, kind, target] { openPlace(kind, target); };
        m_actions->addAction(std::move(action));
        order += 10;
    }
}

void AppController::setTheme(const QString& name)
{
    m_colour->setTheme(name);
    // What the palette settled on rather than what was asked for, so picking a
    // theme also repairs a preferences file that named one Mole does not have.
    if (m_preferences)
        m_preferences->setValue(QStringLiteral("ui.theme"), m_colour->theme());
}

void AppController::scheduleActionsRefresh()
{
    if (m_buildingMenu || m_actionsRefreshPending)
        return;
    m_actionsRefreshPending = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_actionsRefreshPending = false;
            // What to watch follows the same things: a new tab, a new pane.
            watchForActions();
            ++m_actionsRevision;
            emit actionsChanged();
        },
        Qt::QueuedConnection);
}

void AppController::connectEveryNotify(QObject* object)
{
    if (!object)
        return;
    static const int slot = staticMetaObject.indexOfSlot("scheduleActionsRefresh()");
    const QMetaMethod refresh = staticMetaObject.method(slot);
    const QMetaObject* meta = object->metaObject();
    for (int i = 0; i < meta->propertyCount(); ++i) {
        const QMetaProperty property = meta->property(i);
        if (property.hasNotifySignal())
            m_actionWatches.append(
                connect(object, property.notifySignal(), this, refresh, Qt::UniqueConnection));
    }
}

void AppController::watchForActions()
{
    for (const QMetaObject::Connection& connection : std::as_const(m_actionWatches))
        disconnect(connection);
    m_actionWatches.clear();

    QObject* tab = m_tabs ? m_tabs->currentController() : nullptr;
    connectEveryNotify(tab);
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    connectEveryNotify(pane);
    // Ticking rows is a change in the list's data rather than a property.
    if (auto* files = pane ? pane->property("files").value<QAbstractItemModel*>() : nullptr) {
        connectEveryNotify(files);
        m_actionWatches.append(
            connect(files, &QAbstractItemModel::dataChanged, this, &AppController::scheduleActionsRefresh));
        m_actionWatches.append(
            connect(files, &QAbstractItemModel::modelReset, this, &AppController::scheduleActionsRefresh));
        m_actionWatches.append(
            connect(files, &QAbstractItemModel::rowsInserted, this, &AppController::scheduleActionsRefresh));
        m_actionWatches.append(
            connect(files, &QAbstractItemModel::rowsRemoved, this, &AppController::scheduleActionsRefresh));
    }
}

bool AppController::ribbonShown() const
{
    return m_preferences && m_preferences->value(QStringLiteral("ui.ribbon"), false).toBool();
}

void AppController::setRibbonShown(bool shown)
{
    if (!m_preferences || ribbonShown() == shown)
        return;
    m_preferences->setValue(QStringLiteral("ui.ribbon"), shown);
    emit ribbonChanged();
    scheduleActionsRefresh();
}

bool AppController::ribbonCollapsed() const
{
    return m_preferences && m_preferences->value(QStringLiteral("ui.ribbonCollapsed"), false).toBool();
}

void AppController::setRibbonCollapsed(bool collapsed)
{
    if (!m_preferences || ribbonCollapsed() == collapsed)
        return;
    m_preferences->setValue(QStringLiteral("ui.ribbonCollapsed"), collapsed);
    emit ribbonChanged();
}

QVariantList AppController::buildMenu()
{
    // What a drive offers depends on the row the cursor is on, so the entries
    // are rebuilt as the menu is opened rather than kept in step with the
    // cursor. It is the same answer ActionRegistry gives about its predicates:
    // a menu is opened rarely and read once.
    m_buildingMenu = true;
    refreshDriveActions();
    m_buildingMenu = false;
    return m_actions ? m_actions->buildModel() : QVariantList {};
}

namespace {

    /// One entry of a Shortcut's `sequences`, as this platform spells it.
    ///
    /// A list holds either a string -- "Ctrl+Shift+T" -- or a StandardKey, and what
    /// the second means is Qt's answer and this machine's: `StandardKey.AddTab` is
    /// Ctrl+T here and ⌘T on a Mac. Empty for anything else, so a form nobody has
    /// used yet leaves the label empty rather than inventing one.
    QString keyTextOf(const QVariant& sequence)
    {
        if (sequence.canConvert<QKeySequence>() && sequence.metaType().id() != QMetaType::Int
            && sequence.metaType().id() != QMetaType::UInt) {
            return sequence.value<QKeySequence>().toString(QKeySequence::NativeText);
        }
        if (sequence.metaType().id() == QMetaType::QString)
            return QKeySequence(sequence.toString()).toString(QKeySequence::NativeText);

        bool isNumber = false;
        const int standard = sequence.toInt(&isNumber);
        if (!isNumber)
            return {};
        const QList<QKeySequence> bound
            = QKeySequence::keyBindings(static_cast<QKeySequence::StandardKey>(standard));
        return bound.isEmpty() ? QString() : bound.first().toString(QKeySequence::NativeText);
    }

} // namespace

void AppController::declareShortcut(const QString& target, QObject* shortcut)
{
    if (!m_actions || !shortcut)
        return;

    // `nativeText` is the answer where there is one. It is empty for a Shortcut
    // that used `sequences:` rather than `sequence:`, which is how the two keys
    // that come from StandardKey are written -- so the list is resolved here
    // instead, by the class that knows what a StandardKey means on this machine.
    QString text = shortcut->property("nativeText").toString();
    if (text.isEmpty()) {
        const QVariantList sequences = shortcut->property("sequences").toList();
        if (!sequences.isEmpty())
            text = keyTextOf(sequences.first());
    }
    m_actions->declareShortcut(target, text);
}

QString AppController::iconPath(const QString& name) const
{
    return IconSet::pathFor(name);
}

bool AppController::triggerAction(const QString& id)
{
    return m_actions && m_actions->trigger(id);
}

QString AppController::defaultLocation() const
{
    return VfsUri::fromLocalPath(QDir::homePath()).toString();
}

void AppController::openExternally(const QString& uri)
{
    // The launcher copies the file out before handing it over, so an encrypted
    // member needs its password first, as a preview does.
    whenReadable({ uri }, [this, uri] {
        if (m_launcher)
            m_launcher->open(VfsUri::fromString(uri));
    });
}

void AppController::startDrag(const QStringList& uris)
{
    if (!m_dragSource)
        return;

    QList<VfsUri> rows;
    rows.reserve(uris.size());
    for (const QString& uri : uris)
        rows.append(VfsUri::fromString(uri));

    // What the listing in front of the user says these rows are. The drag needs
    // it to tell a staged copy from a stale one, and taking it from the model
    // rather than asking the drive is what keeps a stat() off this thread -- a
    // drag of a row on a share that had stopped answering used to freeze the
    // window at the moment somebody picked the file up. See MOLE-360.
    QHash<QString, FileEntry> known;
    QObject* pane = currentTabProperty("activePane").value<QObject*>();
    if (auto* files
        = pane ? qobject_cast<FileListModel*>(pane->property("files").value<QObject*>()) : nullptr) {
        for (const QString& uri : uris) {
            const int row = files->rowOfUri(uri);
            if (row >= 0)
                known.insert(uri, files->entryAt(row));
        }
    }

    m_dragSource->start(rows, known);
}

void AppController::queueScan(const QString& uri, const QString& label)
{
    const VfsUri root = VfsUri::fromString(uri);
    FileSystemPtr fs = m_vfs->resolve(root);
    if (!fs) {
        emit notification(static_cast<int>(EventBus::Severity::Warning), QStringLiteral("Cannot scan"),
            QStringLiteral("No drive is mounted for %1").arg(uri));
        return;
    }

    auto* task = new ScanTask(fs, root, label.isEmpty() ? uri : label, m_index.get());
    // What the dialog opens on. Setting nothing meant every call walked the
    // whole tree and wrote rows that said nothing about the files.
    ScanOptions options;
    options.incremental = true;
    options.archives = true;
    applyScanOptions(*task, options, m_services, fs, root);
    connect(task, &Task::finished, this, [this, task] {
        if (task->state() == Task::State::Succeeded)
            m_events->postIndexUpdated(-1, task->filesIndexed());
    });
    m_taskManager->submit(task);
}

} // namespace mole
