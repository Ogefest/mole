#pragma once

#include "core/search/SearchQuery.h"
#include "core/vfs/FileEntry.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>
#include <QSet>

namespace mole {

/// Presents a list of FileEntry to QML. Deliberately passive: it does no I/O
/// and knows nothing about navigation, which keeps it trivial to test and
/// lets browsing, live search and index search all reuse it.
class FileListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int selectionCount READ selectionCount NOTIFY selectionChanged)
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(SortKey sortKey READ sortKey WRITE setSortKey NOTIFY sortChanged)
    Q_PROPERTY(bool sortDescending READ sortDescending WRITE setSortDescending NOTIFY sortChanged)
    /// The order in use, as a column header names it: `relevance` while a
    /// search's own ranking orders the rows, otherwise `name`, `size`,
    /// `modified` or `type`.
    Q_PROPERTY(QString sortColumn READ sortColumn NOTIFY sortChanged)
    /// Whether there is a ranking to return to, in use or not.
    Q_PROPERTY(bool hasRanking READ hasRanking NOTIFY sortChanged)
    /// MatchSource bits whose rows are not shown: what the chips above the
    /// results switch off. A row is hidden only when every way it matched is
    /// switched off, and a row that matched in no particular way never is. See
    /// MOLE-493.
    Q_PROPERTY(int hiddenSources READ hiddenSources WRITE setHiddenSources NOTIFY facetsChanged)
    /// Bumped whenever a count a facet shows may have changed, so a binding can
    /// depend on it and ask again.
    Q_PROPERTY(int facetRevision READ facetRevision NOTIFY facetsChanged)
    /// The kinds of file shown: "image", "video", "audio", "document",
    /// "archive", "code", "folder", "other". Empty shows every kind. Judged by
    /// the name, because a facet narrows rows already here and must not open
    /// the files to do it. See MOLE-494.
    Q_PROPERTY(QStringList shownKinds READ shownKinds WRITE setShownKinds NOTIFY facetsChanged)
    /// Only rows changed within this many days; 0 shows any. 1 means since
    /// midnight, which is what "today" means to anybody.
    Q_PROPERTY(int modifiedWithinDays READ modifiedWithinDays WRITE setModifiedWithinDays NOTIFY facetsChanged)
    /// Only files at least this big; 0 shows any. Folders have no size worth
    /// the name here, so a size hides them.
    Q_PROPERTY(qint64 minSizeShown READ minSizeShown WRITE setMinSizeShown NOTIFY facetsChanged)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        UriRole,
        ParentUriRole,
        IsDirRole,
        IsHiddenRole,
        SizeRole,
        SizeTextRole,
        ModifiedRole,
        ModifiedTextRole,
        SuffixRole,
        IconTextRole,
        SelectedRole,
        /// A saved report exists for this folder.
        HasReportRole,
        /// An alert is watching this entry, and whether it has tripped.
        HasAlertRole,
        AlertTriggeredRole,
        /// Whether this row is what is on disk now or what a scan recorded.
        ProvenanceRole,
        /// When that scan ran. Invalid for a row seen now.
        IndexedAtRole,
        /// The same, as a person reads it: "2026-03-14 09:31". Empty for a row
        /// seen now. Here rather than formatted in QML, so there is one formatter.
        IndexedAtTextRole,
        /// The line a content search matched, trimmed; empty when the search
        /// asked nothing about what is inside the file.
        MatchLineRole,
        MatchLineNumberRole,
        /// Where the match starts in that line, and how long it is, so the row
        /// can mark it rather than leave somebody to find it again.
        MatchColumnRole,
        MatchLengthRole,
        /// The container this row lives inside, named rather than left as a
        /// uri nobody recognises. Empty for an ordinary file.
        ContainerNameRole,
        /// What git says about this row: a RepositoryFileState bitmask, nought for
        /// a row in no work tree or one nothing has happened to.
        GitStateRole,
        /// The single letter that stands for it -- `M`, `A`, `??`. Empty when
        /// there is nothing to mark, which is what leaves the column out.
        GitMarkRole,
        /// Whether the drive has something to offer for this row that another
        /// drive could not -- earlier versions of it, a link to it. What it is
        /// is the drive's business; a row only says there is something. Answered
        /// by one query per folder, never one per row. See ADR-0075.
        HasDriveActionRole,
        /// A symbolic link. Everything else about the row -- isDir, the icon, the
        /// size -- describes what it points at, so without this a link to a
        /// folder is a folder by construction. A Windows `.lnk` is an ordinary
        /// file and is not one. See MOLE-454.
        IsLinkRole,
        /// A symbolic link whose target is not there: opening it can only fail.
        IsBrokenLinkRole,
        /// Where plain words matched this row: MatchSource bits from
        /// core/index/IndexDatabase.h. Nought when the search asked nothing that
        /// could match in more than one way. See MOLE-493.
        MatchSourcesRole,
    };

    /// Where a row came from.
    ///
    /// A list that mixes what is on disk now with what a scan recorded is only
    /// an answer anybody can reason about if the row says which it is. The
    /// marking is not a decoration on the feature -- it is the feature.
    enum Provenance {
        SeenNow = 0, ///< a listing or a walk found it, just now
        FromIndex, ///< a previous scan recorded it, and nothing has checked since
    };
    Q_ENUM(Provenance)

    enum class SortKey { Name, Size, Modified, Type };
    Q_ENUM(SortKey)

    /// What is known about an entry beyond what the drive reported.
    enum Annotation {
        NoAnnotation = 0,
        ReportPresent = 1 << 0,
        AlertPresent = 1 << 1,
        AlertTriggered = 1 << 2,
        /// The drive said it has something for this entry.
        DriveActionPresent = 1 << 3,
        /// Where git's own states begin in the same word. The seven
        /// RepositoryFileState bits are carried up here shifted rather than
        /// re-listed, so "modified" has one definition in the code base and there
        /// is no table to keep in step with it.
        GitStateShift = 4,
    };

    explicit FileListModel(QObject* parent = nullptr);

    /// Marks entries with what the application knows about them, keyed by uri.
    /// Computed by the pane controller, which is the only layer with both the
    /// listing and the stores; the model just carries it to the delegate.
    void setAnnotations(QHash<QString, int> annotations);

    /// Everything the model holds, filter and sort ignored.
    ///
    /// What a re-annotation walks: git status arrives after the listing does, and
    /// marking the rows again must not depend on the listing being fetched twice.
    const FileEntryList& allEntries() const { return m_all; }

    /// Whether a new listing keeps the folder sizes measured in the one before.
    enum class Measurements {
        /// A listing of somewhere else: a measurement describes the tree it was
        /// taken in, so none of them carries over.
        Drop,
        /// A re-listing of the same folder -- F5, a write into it, the window
        /// coming back. A measurement stands for every entry still present, and
        /// one whose entry is gone goes with it. Whether a kept number is still
        /// accurate is deliberately not judged: the user measured, and measuring
        /// again is how it is refreshed. See MOLE-455.
        KeepWherePresent,
    };

    /// Replaces the contents.
    void setEntries(FileEntryList entries, Measurements measurements = Measurements::Drop);
    /// Appends without disturbing what is already shown -- used by searches
    /// that stream their results in.
    void appendEntries(const FileEntryList& entries);
    /// The same, except that a row already here for the same uri is replaced
    /// where it sits rather than added again.
    ///
    /// What a search does when it primed its list from an index and is now
    /// walking the same tree: the walk's answer supersedes the scan's, in
    /// place, so the row stops being marked as remembered and starts being
    /// what is there.
    void mergeEntries(const FileEntryList& entries);
    /// Withdraws rows by uri. What a search does when the walk reaches a
    /// directory and finds that something the index claimed is not there.
    void removeEntries(const QStringList& uris);

    /// Marks rows as recorded by a scan that ran at `scannedAt`. Anything not
    /// marked is what it always was: seen now.
    void markFromIndex(const QStringList& uris, const QDateTime& scannedAt);

    /// Records why a row is a hit: the line a content search found, where in it
    /// the match was, and which line it is.
    ///
    /// A content search that answers with a list of names makes somebody open
    /// every one of them to find out which it meant.
    void setContentMatch(const QString& uri, const ContentMatch& match);
    /// An order of the search's own, by uri, best first: what `text:` and
    /// `shows:` rank their rows by. Setting one puts it in use. Sorting by a
    /// column sets it aside rather than dropping it -- a column sort is another
    /// view of the same answer, and `sortByColumn("relevance")` brings the
    /// ranking back. Only clear(), which is a new answer, drops it. Folders
    /// still lead. See MOLE-480 and MOLE-485.
    void setRanking(QHash<QString, int> rankOfUri);
    /// Where each of these rows matched, ORed into what is already known: a walk
    /// can confirm by name a row the index found by its transcript. See
    /// MOLE-493.
    void addMatchSources(const QHash<QString, int>& sourcesOfUri);
    int hiddenSources() const { return m_hiddenSources; }
    void setHiddenSources(int sources);
    /// How many rows matched in this way, whether shown or not: the number on a
    /// chip has to stay put while the chip is switched off.
    Q_INVOKABLE int sourceCount(int source) const;
    int facetRevision() const { return m_facetRevision; }

    QStringList shownKinds() const { return m_shownKinds; }
    void setShownKinds(const QStringList& kinds);
    int modifiedWithinDays() const { return m_modifiedWithinDays; }
    void setModifiedWithinDays(int days);
    qint64 minSizeShown() const { return m_minSizeShown; }
    void setMinSizeShown(qint64 bytes);
    /// The kinds the rows here are, in the order a strip offers them, and how
    /// many of each -- counted over every row, so a count stays put while its
    /// chip is switched.
    Q_INVOKABLE QStringList kindsPresent() const;
    Q_INVOKABLE int kindCount(const QString& kind) const;
    Q_INVOKABLE int modifiedCount(int days) const;
    Q_INVOKABLE int sizeCount(qint64 bytes) const;
    /// Every facet back to showing everything.
    Q_INVOKABLE void clearFacets();
    /// Whether the ranking is what orders the rows now.
    bool isRanked() const { return m_rankingInUse && !m_ranking.isEmpty(); }
    bool hasRanking() const { return !m_ranking.isEmpty(); }
    /// How many rows are still only what a scan remembered.
    Q_INVOKABLE int fromIndexCount() const { return static_cast<int>(m_indexed.size()); }

    Q_INVOKABLE void clear();

    /// Directories first, then by the current sort key.
    bool showHidden() const { return m_showHidden; }
    void setShowHidden(bool show);

    /// Narrows the listing to names containing this text. Unlike a search it
    /// never leaves the current directory and never touches storage -- it only
    /// hides rows that are already loaded.
    QString filterText() const { return m_filterText; }
    void setFilterText(const QString& text);
    /// Rows before filtering, for "12 of 340" in the status line.
    int totalCount() const { return static_cast<int>(m_all.size() - m_withdrawn.size()); }
    SortKey sortKey() const { return m_sortKey; }
    void setSortKey(SortKey key);
    bool sortDescending() const { return m_sortDescending; }
    void setSortDescending(bool descending);
    QString sortColumn() const;
    /// What clicking a column header does. A column not in use starts in the
    /// direction somebody means by it -- names A to Z, the biggest first, the
    /// newest first -- and the column in use turns round. `relevance` returns
    /// to the ranking, when there is one. A word it does not know is ignored.
    Q_INVOKABLE void sortByColumn(const QString& column);

    // ---- measured folder sizes -------------------------------------------
    //
    // A directory's own `size` is the inode's, not what is inside it, so a
    // measured total is kept separately rather than written over the entry --
    // one field that is sometimes one thing and sometimes another is a field
    // nobody can trust. Keyed by uri, so sorting and refiltering cannot move a
    // number onto the wrong row.

    /// Fills in what a folder was measured to contain. Ignores a uri that is not
    /// in this listing, which happens when the answer arrives after the user has
    /// moved on.
    Q_INVOKABLE void setMeasuredSize(const QString& uri, qint64 bytes);
    /// -1 when this folder has not been measured.
    Q_INVOKABLE qint64 measuredSize(const QString& uri) const;
    /// Every folder in the listing, for "measure these" when nothing is picked.
    Q_INVOKABLE QStringList folderUris() const;

    Q_INVOKABLE QString uriAt(int row) const;
    Q_INVOKABLE QString nameAt(int row) const;
    Q_INVOKABLE bool isDirAt(int row) const;
    Q_INVOKABLE int rowOfUri(const QString& uri) const;
    /// What the listing says this row is.
    ///
    /// Public because a caller that has to know a file's size or date without
    /// asking the drive has nowhere else to get it: the rows in front of the
    /// user came from a listing, and a drag is not required to be more up to
    /// date than the folder it is dragging out of. See MOLE-360.
    const FileEntry& entryAt(int row) const { return m_all.at(m_visible.at(row)); }

    /// Where a tile asks for this row's picture, at `size` pixels on its longest
    /// edge. Empty for a directory and for a row that has no uri.
    ///
    /// Built from what this model already holds -- the uri and the modification
    /// time -- so keying a thumbnail costs no extra `stat()`. The date is in the
    /// url because it is what makes an edited file produce a new picture rather
    /// than the one from before. See ADR-0058.
    Q_INVOKABLE QString thumbnailUrl(int row, int size) const;

    // ---- selection -------------------------------------------------------
    //
    // Tracked by uri rather than by row, so re-sorting or refreshing a
    // directory does not silently move the selection onto other files.

    int selectionCount() const { return static_cast<int>(m_selected.size()); }
    Q_INVOKABLE bool isSelected(int row) const;
    Q_INVOKABLE void setSelected(int row, bool selected);
    Q_INVOKABLE void toggleSelected(int row);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void invertSelection();

    /// The selection, or the single row at `fallbackRow` when nothing is
    /// selected -- the way a commander-style pane behaves.
    QList<VfsUri> targets(int fallbackRow) const;
    /// The same rows, whole. What an operation is aimed at gets *shown* before it
    /// runs, and a list of bare uris cannot say whether something is a folder or
    /// how big it is -- so both come from here rather than the caller looking the
    /// rows up again and risking a different answer.
    FileEntryList targetEntries(int fallbackRow) const;
    Q_INVOKABLE QStringList selectedUris() const;
    /// Total bytes of the visible files, for the status line.
    Q_INVOKABLE qint64 totalSize() const;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void countChanged();
    void showHiddenChanged();
    void sortChanged();
    void selectionChanged();
    void facetsChanged();
    void filterChanged();

private:
    void rebuildVisible();
    /// These rows of m_all into the visible list, each where the order puts it,
    /// announced as insertions of runs rather than as a reset.
    void insertIntoVisible(QList<int> fresh);
    int annotationFor(const QString& uri) const { return m_annotations.value(uri, NoAnnotation); }
    /// Puts one visible row back where the sort order says it belongs, as a
    /// single move the view can follow. Returns the row it ended up at.
    ///
    /// For mergeEntries(): a superseded row whose size or date changed is the one
    /// element the list is no longer sorted by, and appendEntries() bisects on
    /// the premise that it is. See MOLE-394.
    int moveIntoPlace(int row);

    bool lessThan(const FileEntry& a, const FileEntry& b) const;
    /// Whether a row gets past what is narrowing the list: hidden files, the
    /// name filter, the facets. Withdrawn rows are judged by offset elsewhere.
    bool passesFilters(const FileEntry& entry) const;
    void facetsMoved();
    /// The facets changed what is shown: rebuild, and say so.
    void refilter();
    QString kindOf(const FileEntry& entry) const;
    /// The moment `days` reaches back to, as seconds since the epoch.
    static qint64 cutoffFor(int days);

    QHash<QString, int> m_annotations;

    struct IndexedRow
    {
        int offset = -1; ///< into m_all
        QDateTime scannedAt;
    };
    /// The rows a scan supplied, by uri. Only these can be superseded or
    /// withdrawn, so only these need an index into m_all -- keeping the map to
    /// the indexed half rather than to every row a long search finds.
    QHash<QString, IndexedRow> m_indexed;
    /// Why each row is a hit, by uri. Only a content search fills it.
    QHash<QString, ContentMatch> m_matches;
    QHash<QString, int> m_ranking;
    bool m_rankingInUse = false;
    QHash<QString, int> m_sources;
    int m_hiddenSources = 0;
    int m_facetRevision = 0;
    QStringList m_shownKinds;
    int m_modifiedWithinDays = 0;
    qint64 m_modifiedCutoff = 0;
    qint64 m_minSizeShown = 0;
    /// A row's kind, by uri, worked out once: the mime database is not free and
    /// a count asks for every row.
    mutable QHash<QString, QString> m_kindOf;

    /// Drops selected uris that are no longer present.
    void pruneSelection();

    FileEntryList m_all;
    /// The rows, as offsets into m_all rather than copies of what is in it.
    ///
    /// Copies were simpler, and were what this held, until streaming search
    /// results had to arrive as insertions rather than a reset. An insertion
    /// into the middle of a list shifts everything after it, and a batch of two
    /// hundred results scattered through forty thousand does that two hundred
    /// times -- so what gets shifted matters. An offset is four bytes moved by
    /// memmove; a FileEntry is a name, a URI and a date moved one at a time.
    /// Measured over the same forty thousand results in two hundred batches:
    /// 29 seconds holding copies, a fraction of a second holding offsets.
    ///
    /// Safe because m_all only ever grows or is replaced wholesale -- nothing
    /// removes a single entry from it, which is what would strand an offset.
    QList<int> m_visible;
    /// Offsets in m_all that have been taken back.
    ///
    /// Withdrawn rather than erased: m_visible holds offsets into m_all, so
    /// erasing one entry would strand every offset after it. Nothing else in
    /// this class removes a single entry, and this is why.
    QSet<int> m_withdrawn;
    QSet<QString> m_selected;
    /// Dropped whenever the listing is replaced: a measurement belongs to the
    /// tree as it was when it was taken.
    QHash<QString, qint64> m_measured;
    bool m_showHidden = false;
    QString m_filterText;
    /// Unicode-lowercased once, so filtering does not re-fold on every row.
    QString m_filterFolded;
    SortKey m_sortKey = SortKey::Name;
    bool m_sortDescending = false;
};

} // namespace mole
