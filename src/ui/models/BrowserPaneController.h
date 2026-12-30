#pragma once

#include "sdk/PluginServices.h"
#include "ui/models/FileListModel.h"
#include "ui/models/RepositoryInfo.h"

#include "core/vfs/FileAction.h"
#include "core/vfs/VfsUri.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include <functional>
#include <memory>
#include <optional>

class QMimeData;
class QTemporaryDir;

namespace mole {

class ListDirectoryTask;
class QueryFileActionsTask;
class QueryFolderActionsTask;
class ReadRepositoryTask;
class ReadStatusTask;

/// One navigable pane: current location, history, and the listing shown in it.
///
/// A split view is two of these side by side; a single view is one. Nothing
/// here knows which, so adding a three-pane layout later is a QML change.
class BrowserPaneController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(mole::FileListModel* files READ files CONSTANT)
    /// What git says about the folder in view. Never null: it reports that there
    /// is nothing to say rather than being absent, so a binding never has to
    /// check.
    Q_PROPERTY(mole::RepositoryInfo* repository READ repository CONSTANT)
    Q_PROPERTY(QString currentUri READ currentUri NOTIFY locationChanged)
    Q_PROPERTY(QString displayPath READ displayPath NOTIFY locationChanged)
    Q_PROPERTY(QString locationName READ locationName NOTIFY locationChanged)
    /// The path broken into clickable pieces, each with the uri it leads to.
    /// Pressing Backspace three times to get up three levels is work the
    /// interface can do for the user.
    Q_PROPERTY(QVariantList pathSegments READ pathSegments NOTIFY locationChanged)
    Q_PROPERTY(bool loading READ isLoading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY historyChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY historyChanged)
    Q_PROPERTY(bool canGoUp READ canGoUp NOTIFY locationChanged)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged)
    Q_PROPERTY(QString currentName READ currentName NOTIFY currentIndexChanged)
    Q_PROPERTY(bool writable READ isWritable NOTIFY locationChanged)
    /// What the drive says it can do to the row under the cursor, as
    /// `[{ id, title, enabled }]`. Empty for every drive that contributes
    /// nothing, which is all of them until one does.
    ///
    /// Kept rather than asked for on demand: asking is a call into storage, and
    /// whatever reads this -- a menu being built, a row being drawn -- is on the
    /// thread that draws. See ADR-0075.
    Q_PROPERTY(QVariantList driveActions READ driveActions NOTIFY driveActionsChanged)

public:
    BrowserPaneController(PluginServices services, QObject* parent = nullptr);
    ~BrowserPaneController() override;

    FileListModel* files() const { return m_files; }
    RepositoryInfo* repository() const { return m_repository; }
    QString currentUri() const { return m_current.toString(); }
    QString displayPath() const;
    QString locationName() const;
    QVariantList pathSegments() const;
    bool isLoading() const { return m_loading; }
    QString errorText() const { return m_errorText; }
    bool canGoBack() const { return m_historyIndex > 0; }
    bool canGoForward() const { return m_historyIndex + 1 < m_history.size(); }
    bool canGoUp() const { return m_current.isValid() && !m_current.isRoot(); }

    int currentIndex() const { return m_currentIndex; }
    void setCurrentIndex(int index);
    QString currentName() const;
    /// False for read-only drives such as a mounted archive.
    bool isWritable() const;

    Q_INVOKABLE void navigateTo(const QString& uri);
    /// Navigates to the folder holding `fileUri` and puts the cursor on the file
    /// once the listing arrives. The end of most searches is "show me where this
    /// is", and arriving in the right folder with the cursor somewhere else is only
    /// half an answer.
    Q_INVOKABLE void revealFile(const QString& fileUri);
    /// Navigates to the folder that *held* `fileUri` and leaves the cursor on
    /// nothing.
    ///
    /// What "go to" means for a file that is not there -- a deletion git knows
    /// about and the disk does not. The folder is the true half of the answer and
    /// the cursor is the false half: dropping it on whatever happens to sort first
    /// would be pointing at a different file and looking exactly like success. See
    /// docs/adr/0042-a-deletion-is-reachable-from-the-band.md.
    Q_INVOKABLE void revealMissingFile(const QString& fileUri);
    /// Moves the cursor by `delta` rows, clamped to the listing.
    Q_INVOKABLE void moveCursor(int delta);
    Q_INVOKABLE void cursorToStart();
    Q_INVOKABLE void cursorToEnd();
    /// Ticks the row under the cursor and steps down, like Insert in a
    /// commander-style manager.
    Q_INVOKABLE void toggleSelectionAndAdvance();
    /// Asks the drive where the symbolic link at `uri` points, and answers with
    /// linkTargetRead().
    ///
    /// Asked when somebody hovers over a link and never while listing: a folder of
    /// five thousand links must not pay five thousand reads to draw itself. Off the
    /// thread that draws the window, because on a remote drive this is a round
    /// trip. See MOLE-454.
    Q_INVOKABLE void readLinkTarget(const QString& uri);

    // ---- operations on this pane ----------------------------------------
    //
    // Each queues a Task and announces the result on the event bus, so other
    // panes showing the same directory refresh themselves.

    Q_INVOKABLE void createDirectory(const QString& name);
    Q_INVOKABLE void renameCurrent(const QString& newName);
    /// Deletes exactly these uris, or the cursor's targets when none are given.
    ///
    /// The argument exists because the confirmation has to delete the rows it
    /// named: the model can reload while the dialog is up. See MOLE-339.
    Q_INVOKABLE void deleteTargets(const QStringList& uris = {});
    /// The selection, or the row under the cursor when nothing is ticked.
    QList<VfsUri> targets() const;
    /// What a drag that started on `row` carries: the ticked rows when `row` is
    /// one of them, and that row alone when it is not.
    ///
    /// The same selection targets() reads, so the two can never disagree about
    /// what is ticked; what differs is the fallback, and deliberately. F5 acts on
    /// the row under the *cursor*, a drag on the row under the *pointer* -- and
    /// dragging an unticked row must not quietly send a selection the user made
    /// somewhere else in the list.
    Q_INVOKABLE QStringList dragTargets(int row) const;
    Q_INVOKABLE int targetCount() const;
    Q_INVOKABLE QString targetSummary() const;
    /// Exactly what an operation would act on -- name, folder or not, and size --
    /// so a dialog can show it instead of a count. Same source as targets(), so
    /// what is listed is what would happen and not a second opinion about it.
    Q_INVOKABLE QVariantList targetDetails() const;
    // ---- what a drop means ----------------------------------------------
    //
    // A drop is a copy into the folder this pane is showing, and it is never a
    // move: Mole does not delete another application's file because something
    // was dragged out of it, whatever action the source offered.

    /// What a drop of `urls` would do here: `count`, `sizeText`, `targetPath`,
    /// `singleName`, `writable`, and the `collisions` -- names already taken in
    /// this folder.
    ///
    /// Answered from the listing this pane has already loaded and one stat per
    /// dropped file, so it costs nothing and can be shown while the pointer is
    /// still moving, which is the only moment it can change what somebody does.
    Q_INVOKABLE QVariantMap dropPlan(const QStringList& urls) const;
    /// Copies `urls` into the folder this pane is showing. `conflict` is "skip",
    /// "overwrite" or "stop", exactly as `runTransfer()` takes them; "stop" is
    /// the default and means nothing is overwritten without an answer.
    Q_INVOKABLE void dropHere(const QStringList& urls, const QString& conflict = QStringLiteral("stop"));
    /// Puts what `clipboard` holds into the folder this pane is showing.
    ///
    /// **A paste is a drop that did not come from the pointer.** What it makes of
    /// the clipboard is pastePlan()'s to say; from there the files go through the
    /// same plan, the same question about a name that is taken and the same copy
    /// as a drop, so any drive that takes one takes the other. A picture or a
    /// piece of text is not a file yet, so it is written to a scratch directory
    /// first and that file is what is copied. See MOLE-553.
    void pasteHere(const QMimeData& clipboard);

    /// Enters the row if it is a directory. Returns false for files, letting
    /// the caller decide what "open" means for them.
    QVariantList driveActions() const;
    /// Does one of them, on a worker, and answers with one of the two signals
    /// below. An id that is not on offer is ignored.
    Q_INVOKABLE void invokeDriveAction(const QString& id);
    /// Opens `uri` as an ordinary file, which is what an earlier version of one
    /// is. Same route as activating a row, so a version opens in whatever a file
    /// of that kind opens in.
    Q_INVOKABLE void openUri(const QString& uri);

    Q_INVOKABLE bool activate(int row);
    Q_INVOKABLE void goUp();
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void goForward();
    Q_INVOKABLE void refresh();

    /// Re-lists the folder in view if it has been long enough since the last
    /// listing for that to be worth what a listing of it costs, and says whether
    /// it did. Asked when the window becomes active again: anything Mole did to
    /// the folder it already announced, so this is for what everything else did
    /// -- a build, a download, another machine writing into the share.
    ///
    /// Never while a listing is in flight, never for a pane waiting on a drive
    /// (which has its own retry, ADR-0091), and never for a pane with no listing
    /// to be stale. See refreshAfterMs() and MOLE-437.
    Q_INVOKABLE bool refreshIfStale();

    /// How long a pane is left alone after a listing that took `costMs`, before
    /// coming back to the window re-lists it:
    ///
    ///     clamp(floor x (cost / knee)^1.5, floor, ceiling)
    ///
    /// The exponent is the point. A folder that takes twelve seconds is not
    /// twelve times a folder that takes one, to somebody who has to sit and
    /// watch it; it is the only one of the two whose re-reading would be
    /// noticed at all. So the wait grows faster than the cost: twice the cost is
    /// nearly three times the wait. 30 ms and 0.5 s wait the floor, 10 s; 1.5 s
    /// waits 52 s; 12 s about 20 min; from about 25 s on, the hour.
    static qint64 refreshAfterMs(qint64 costMs);

    /// Where the pane reads the time for the above, so a test can say how long
    /// the window was away without waiting for it. A monotonic clock by default.
    void setClock(std::function<qint64()> clock);

signals:
    /// A paste would land on names that are taken: the same question a drop asks,
    /// with the same two things in it. The answer comes back to dropHere().
    void pasteNeedsAnswer(const QStringList& urls, const QVariantMap& plan);
    void locationChanged();
    void currentIndexChanged();
    void operationFailed(const QString& message);
    void loadingChanged();
    void errorTextChanged();
    void historyChanged();
    /// A non-directory row was activated.
    void fileActivated(const QString& uri);
    void driveActionsChanged();
    /// Where the link at `uri` points, as the drive stores it. `target` is empty
    /// and `error` says why when the drive could not say.
    void linkTargetRead(const QString& uri, const QString& target, const QString& error);
    /// An action answered with something to read and copy. `validUntilText` is
    /// empty when the answer does not go stale, which is most of them.
    void driveActionText(const QString& title, const QString& text, const QString& validUntilText);
    /// An action answered with other uris for the same file. Each choice is
    /// `{ uri, label }`, and opening one is openUri().
    void driveActionUris(const QString& title, const QVariantList& choices);

private:
    /// What a paste adds to the copy it becomes: something to say afterwards, the
    /// cursor on what arrived, and a scratch directory to be rid of.
    struct Paste
    {
        /// "image" or "text" for a file made here; empty for files that existed.
        QString made;
        /// Addresses on the clipboard that were not files on this computer.
        int leftOut = 0;
        /// Holds the file that was made, until it has been copied.
        std::shared_ptr<QTemporaryDir> scratch;
    };
    /// The one line a paste ends with: "Pasted 2 files; 1 was not a local file".
    static QString pasteInWords(
        const Paste& paste, const QString& name, int count, bool allFiles, int skipped, int alreadyHere);
    /// The copy behind a drop and a paste both.
    void copyHere(const QStringList& urls, const QString& conflict, const std::optional<Paste>& paste);
    /// The addresses a paste asked about and has not been answered on, so the
    /// answer is still reported as the paste it was.
    struct AskedPaste
    {
        QStringList urls;
        Paste paste;
    };
    std::optional<AskedPaste> m_askedPaste;
    /// Names pasted under in this pane, landed or not. The folder on the screen
    /// does not know about a copy still running, and a second paste in the same
    /// second must not be given the first one's name.
    QSet<QString> m_pastedNames;

    /// The rows of a dropped payload this pane could actually take: the `file://`
    /// ones that are not already sitting in this folder. `alreadyHereOut` counts
    /// the ones left out for being here already, which is a different answer from
    /// a payload with no files in it and has to be told apart from it.
    QList<VfsUri> droppedRows(const QStringList& urls, int* alreadyHereOut = nullptr) const;

    void load(const VfsUri& uri, bool recordHistory);
    /// Tries the location again, if the pane is sitting on one no drive answered
    /// for and a drive now does.
    ///
    /// **This is what makes a tab restored before its drive was connected come
    /// back by itself.** Nothing navigates it: the pane kept where it meant to
    /// be, and the mount appearing -- from the sidebar, from an unlocked store,
    /// from another pane -- is the event that retries it. See MOLE-351.
    void retryIfADriveArrived();
    /// The drive under the location in view has been unmounted: the pane keeps
    /// its location and says the drive is not there, rather than showing an
    /// empty folder. See MOLE-431.
    void noteMountRemoved(const QString& mountId);
    /// Asks the drive what it can do to the row under the cursor, on a worker.
    /// Cheap to call: a drive that has nothing to offer answers with nothing,
    /// and an answer for a row the cursor has already left is dropped.
    void refreshDriveActions();
    /// Puts the cursor back on the row it was on after the list is rebuilt --
    /// filtered, re-sorted, refreshed. See MOLE-394.
    void reanchorCursor();
    /// Asks the drive, once for the folder in view, which of its entries it has
    /// something for. Nothing at all when the drive offers nothing.
    void refreshFolderMarks();
    /// Notes where the cursor is before leaving `from` for `to`, so coming back
    /// -- or stepping up out of a folder -- lands where the user was rather
    /// than at the top of the list.
    void rememberCursor(const VfsUri& from, const VfsUri& to);
    /// Marks rows that already have a report or an alert, so the listing shows
    /// it without the user opening anything.
    void annotateListing(const FileEntryList& entries);
    /// Asks git about the folder now in view, on a worker.
    ///
    /// Local drives only: libgit2 wants a real filesystem path, and pulling
    /// `.git` across SFTP to decorate a listing is the wrong trade -- the same
    /// reason the sidebar draws no capacity bar for a bucket. Anything that is not
    /// a `file://` uri leaves the pane with nothing to say, which is what makes
    /// the band absent there. See ADR-0041.
    void readRepository();
    /// Asks what has changed in the work tree at `root`, on a worker.
    ///
    /// Chained off the branch read rather than run beside it: the branch is a
    /// handful of reference reads and belongs on the band at once, and this stats
    /// every file git tracks. An answer already in RepositoryStatusCache is taken
    /// as it is, which is what makes moving between folders in one checkout free.
    void readStatus(const QString& root);
    /// Notices that something under `path` was written, and re-reads the work tree
    /// if that path is inside it.
    ///
    /// Every write Mole performs already announces itself on the EventBus, which is
    /// what this listens to -- a copy, a move, a delete, a rename, a new folder. The
    /// moment the task reports done, what git said about that tree is out of date,
    /// and a listing that calls a file unchanged after Mole itself wrote over it is
    /// the one failure mode this feature has.
    void noteWrittenInto(const VfsUri& path);
    /// Forgets the work tree's status and asks for it again, once the writing stops.
    void invalidateStatus();
    /// Points the watcher at the repository directory of the work tree in view, so a
    /// commit made outside Mole is noticed.
    void watchRepositoryDirectory(const QString& gitDir);
    /// The entry to select on arrival, or an empty string for "the first row".
    /// Set by revealFile(), consumed by the next listing that lands.
    QString m_pendingReveal;
    /// Whether the pending reveal is for something not expected to be there, so a
    /// listing that does not hold it leaves the cursor nowhere rather than falling
    /// back to the first row. Set by revealMissingFile().
    bool m_pendingRevealMissing = false;

    QString rememberedCursor(const VfsUri& folder) const;
    void setLoading(bool loading);

    /// Folder uri to the entry uri the cursor was on. Bounded: walking a large
    /// tree would otherwise accumulate an entry per folder visited, for a
    /// convenience nobody would miss beyond the last few hundred.
    static constexpr int kCursorMemoryLimit = 300;
    QHash<QString, QString> m_cursorMemory;
    QList<QString> m_cursorMemoryOrder;
    void setErrorText(const QString& text);

    /// How long the pane waits after a write before walking the tree again.
    ///
    /// Copying two hundred files into a checkout finishes two hundred tasks, and a
    /// walk per task would make this feature cost more than the copy it is
    /// describing. Four hundred milliseconds is longer than the gap between two
    /// files of an ordinary bulk copy, so a burst collapses into one walk, and short
    /// enough that a single F5 looks immediate. The timer is started rather than
    /// restarted on each event, so a copy that runs for minutes still refreshes as
    /// it goes instead of showing nothing until it finishes.
    static constexpr int kStatusFloorMs = 400;

    /// The re-listing curve, kept together so whoever disagrees with 1.5 has one
    /// place to argue with it. The floor is the curve's own value at the knee,
    /// not a clamp bolted underneath, so the two meet without a step. The
    /// ceiling is an hour rather than ten minutes: with ten, the curve stopped
    /// mattering at about eight seconds of cost and the clamp did the function's
    /// work. An hour is under one per cent of itself for a twenty-second folder,
    /// and it is what keeps the pathological case from being never. See MOLE-437.
    static constexpr qint64 kRefreshKneeMs = 500;
    static constexpr qint64 kRefreshFloorMs = 10'000;
    static constexpr qint64 kRefreshCeilingMs = 3'600'000;
    static constexpr double kRefreshExponent = 1.5;

    PluginServices m_services;
    FileListModel* m_files = nullptr;
    RepositoryInfo* m_repository = nullptr;
    VfsUri m_current;
    /// Where the pane is pointed but could not list, because nothing is mounted
    /// for it. Invalid whenever the location did resolve.
    VfsUri m_waitingForADrive;
    /// The mount the location in view is on, noted when it was listed, so the
    /// pane knows its drive has gone when that mount is removed. See MOLE-431.
    QString m_currentMountId;
    VfsUri m_currentMountRoot;
    QString m_currentMountName;
    /// The mount that went from under the pane, and where it was. A disk with a
    /// UUID comes back under the same mount id (MOLE-430), possibly somewhere
    /// else, and this is what lets the pane follow it there.
    QString m_lostMountId;
    VfsUri m_lostMountRoot;
    /// When the listing in view landed, and what it cost from submission to
    /// finish -- which measures a slow disk and a slow drive alike without
    /// telling them apart. -1 until a listing has landed.
    qint64 m_listedAtMs = -1;
    qint64 m_listingCostMs = 0;
    qint64 m_listingStartedMs = 0;
    /// The folder whose listing the model holds. A re-listing of the same one
    /// keeps the filter somebody typed; arriving somewhere new clears it.
    VfsUri m_listedFolder;
    std::function<qint64()> m_clock;
    QStringList m_history;
    int m_historyIndex = -1;
    int m_currentIndex = -1;
    /// The uri under the cursor when the list started being rebuilt, so the
    /// cursor can be put back on that row rather than on that row *number*.
    QString m_cursorWas;
    /// The uri under the cursor when the listing now in flight was asked for: a
    /// cursor on anything else by the time it lands has been moved since.
    QString m_cursorWhenAsked;
    /// Set while a whole new listing is being installed, which places the cursor
    /// itself from what was remembered for the folder.
    bool m_installingListing = false;
    bool m_loading = false;
    QString m_errorText;
    QPointer<ListDirectoryTask> m_pending;
    /// What the drive said about the row under the cursor, and which row that
    /// was. The uri is what makes an answer arriving after the cursor moved on
    /// something to drop rather than something to show.
    FileActionList m_driveActions;
    VfsUri m_driveActionsFor;
    QPointer<QueryFileActionsTask> m_driveActionsPending;
    /// The names in this folder the drive said it has something for, and which
    /// folder they belong to. One query for the folder; a row is marked by
    /// looking its name up here.
    QSet<QString> m_offeredHere;
    VfsUri m_offeredHereFor;
    QPointer<QueryFolderActionsTask> m_folderActionsPending;
    /// The git read in flight, so an answer about a folder somebody has already
    /// left cannot land in the band.
    QPointer<ReadRepositoryTask> m_repositoryPending;
    /// The work tree walk in flight, for the same reason.
    QPointer<ReadStatusTask> m_statusPending;
    /// Which work tree that walk is of, so navigating inside one checkout can tell
    /// itself apart from navigating out of it. The task cannot answer this until it
    /// has run, and the decision has to be made before then.
    QString m_statusWalkRoot;
    /// Collects a burst of writes into one walk. See kStatusFloorMs.
    QTimer* m_statusFloor = nullptr;
    /// Notices a commit, a checkout or a pull made outside Mole: what those change
    /// is the repository directory, which no operation of ours announces.
    QFileSystemWatcher* m_gitWatcher = nullptr;
};

} // namespace mole
