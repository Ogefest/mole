#pragma once

#include "core/data/SqliteConnection.h"
#include "core/index/ScanOptions.h"
#include "core/search/SearchQuery.h"
#include "core/vfs/VfsTypes.h"
#include "core/vfs/VfsUri.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QSqlDatabase>

class QSqlQuery;
#include <QString>

#include <atomic>
#include <functional>
#include <optional>

class QThread;

namespace mole {

/// One row of the file index.
struct IndexedFile
{
    QString name;
    QString path; ///< absolute path inside the volume, uri-normalised

    /// The whole uri, when this row is not addressed the way its volume is.
    ///
    /// Empty for almost everything: a row's uri is the volume's scheme and
    /// authority with `path` on the end, which is true of every file in a
    /// walked tree. It is not true of a file inside an archive, which lives on
    /// an `archive://` authority naming the container -- and rebuilding that
    /// row's uri from the volume's scheme is how a member came back addressed
    /// as if it sat loose on the disk.
    QString uri;
    QString parentPath;
    QString extension; ///< lowercased, no dot
    bool isDir = false;
    qint64 size = 0;
    qint64 modifiedEpoch = 0; ///< seconds since epoch, 0 when unknown

    /// What the file says about itself, from the readers that fill the details
    /// panel. Only the facts carrying a key ever get here; see ADR-0039.
    ///
    /// Metadata is the one thing worth indexing precisely because the contents
    /// are not: a camera, a lens and a date taken are a few dozen bytes where
    /// the photograph is eight megabytes. That asymmetry is the whole argument.
    QList<SearchFact> facts;
};

/// A previously scanned root, e.g. "the /a/b/c tree on the NAS".
struct IndexVolume
{
    qint64 id = -1;
    QString rootUri;
    QString label;
    QDateTime lastScan;
    qint64 fileCount = 0;

    /// What the scan that built this volume was asked for, or nothing when the
    /// volume was written before the index recorded it.
    ///
    /// Nothing means **not known**, which is a different answer from "no
    /// metadata": a list that says a tree indexed with metadata last week has
    /// none is worse than one saying it cannot tell yet, and one rescan replaces
    /// the unknown with the truth. See
    /// docs/adr/0057-a-volume-records-the-scan-that-built-it.md.
    std::optional<ScanOptions> scan;

    /// Whether `scan` says anything about reading images -- `imageText` and
    /// `imageSearch` -- or only about what a scan could be asked before they
    /// existed.
    ///
    /// False for a volume last scanned before schema 7: its scan was never asked
    /// about images, which is "not known" rather than "no", the same distinction
    /// `scan` itself draws. Either way nothing was read, so a search treats it as
    /// not covered. See ADR-0109.
    bool imageOptionsKnown = false;
    /// Asked for and not done: the scan was asked to read images and had no
    /// model, no module, or no full-text search to do it with. `scan` says false
    /// for these, because nothing was recorded; this is how the indexes tab says
    /// why, and how a rescan knows to ask again. See MOLE-479.
    bool imageTextSkipped = false;
    bool imageSearchSkipped = false;

    /// Files the current scan holds that are images by their suffix -- what the
    /// scan dialog says a rescan would read. Counted by name, so a screenshot
    /// saved without one is not among them.
    qint64 images = 0;
    /// Files of the current scan with a current transcript, and with a current
    /// vector of any model.
    qint64 transcripts = 0;
    qint64 descriptions = 0;
};

/// Where a row matched plain words: bits of IndexSearchHit::sources, and of
/// FileListModel's MatchSourcesRole. See SearchPredicate::Field::Anything and
/// MOLE-493.
enum MatchSource : int {
    MatchedName = 1 << 0,
    MatchedImageText = 1 << 1,
    MatchedMetadata = 1 << 2,
    MatchedLooksLike = 1 << 3,
    /// Inside the file, found by a walk that read it. Never from the index,
    /// which holds no file's contents. See MOLE-497.
    MatchedInside = 1 << 4,
};

struct IndexSearchHit
{
    QString name;
    QString uri;
    QString parentPath;
    bool isDir = false;
    qint64 size = 0;
    qint64 modifiedEpoch = 0;
    QString volumeLabel;
    /// For a search asking `text:`: the part of the transcript that matched, on
    /// one line, with the matched words between IndexDatabase::kMatchOpen and
    /// kMatchClose, and FTS5's bm25() -- lower is a better match. Empty and 0
    /// otherwise. See MOLE-480 and MOLE-492.
    QString snippet;
    double rank = 0;
    /// For a search asking `shows:`: the cosine similarity of the image to the
    /// description, between -1 and 1. 0 otherwise. See MOLE-481.
    float similarity = 0;
    /// For plain words: which of MatchSource found this row. Nought for any other
    /// search, whose rows all matched the same way.
    int sources = 0;
};

/// What `shows:` needs from whoever asks the index, and what the index says back.
///
/// **Brute force, on purpose.** Every candidate's vector -- after every other
/// criterion has narrowed them in SQL -- is read and scored by dot product. No
/// vector index, because at the sizes Mole indexes this is fast enough and needs
/// nothing new; the measured cost is written in IndexDatabase::search(), and the
/// number that would change the decision is in ADR-0108. See MOLE-481.
struct ImageLikeScoring
{
    /// The description, embedded by the model `revision` names, at unit length.
    QList<float> vector;
    QString revision;
    /// Below this nothing is an answer: the model's own threshold from its
    /// manifest parameters, calibrated in ADR-0108.
    float threshold = 0;
    /// The most kept, best first.
    int keep = 500;
    /// Asked between chunks of rows. Null never cancels.
    std::function<bool()> cancelled;

    /// Answers. Vectors read at all, which is what "other criteria narrow first"
    /// is measured by; of those, ones another model made, which were skipped;
    /// and whether the read stopped because it was cancelled.
    qint64 vectorsRead = 0;
    qint64 otherRevision = 0;
    bool wasCancelled = false;
};

/// What a scan derived from a file's contents: the text read out of an image,
/// or a vector describing what it shows. See ADR-0109.
enum class DerivedKind
{
    Text,
    Vector,
};

/// One derived result, keyed by the file's identity on its volume rather than by
/// a row of `files`.
///
/// The key is the volume, the path, the size and the modification time. A
/// result is answered for as long as all four still match the volume's current
/// scan, and it survives a rescan, a cancelled scan and a crash without being
/// copied anywhere -- which is the point: a transcript cost a second of CPU, and
/// a scan that throws its rows away when it is abandoned must not throw these
/// away with them.
struct DerivedResult
{
    qint64 volumeId = -1;
    QString path;
    qint64 size = 0;
    qint64 modifiedEpoch = 0;
    DerivedKind kind = DerivedKind::Text;
    /// The model revision that produced it. A result of another revision is not
    /// this model's answer, and a scan asks again.
    QString revision;
    /// The transcript, for DerivedKind::Text. Empty is a result: the image was
    /// read and had no text, and it is not read again.
    QString text;
    /// The description, for DerivedKind::Vector. Stored at unit length in half
    /// precision whatever length it arrives at.
    QList<float> vector;
};

/// Size and modification time of a file as a derived result recorded them.
struct DerivedStamp
{
    qint64 size = 0;
    qint64 modifiedEpoch = 0;
    friend bool operator==(const DerivedStamp&, const DerivedStamp&) = default;
};

/// A file whose transcript matched a full-text expression.
struct DerivedTextHit
{
    qint64 derivedId = -1;
    IndexSearchHit file;
    /// The part of the transcript around the match, with the matched words
    /// between the markers matchText() was given.
    QString snippet;
    /// FTS5's bm25(): lower is a better match.
    double rank = 0;
};

/// One stored description: its dimension and its half-precision bytes, as kept.
struct DerivedVector
{
    QString path;
    int dimension = 0;
    QByteArray halves; ///< little-endian IEEE half precision, dimension * 2 bytes

    /// The values as floats.
    QList<float> values() const;
};

/// SQLite-backed catalogue of previously scanned trees. Searching it is what
/// makes "find that file on the 4 TB NAS" instant instead of a network walk.
///
/// CONCURRENCY
/// -----------
/// A QSqlDatabase connection belongs to the thread that opened it and cannot
/// be used from any other -- Qt refuses the call outright. Since scans run on
/// pool threads while the UI searches, this class opens one connection per
/// calling thread on demand and lets SQLite's WAL mode handle the overlap.
///
/// There are two locks and readers take neither, which is ADR-0065:
///
/// - `m_connections` -- a sqlite::Connection, shared with the other two SQLite
///   users in the codebase -- takes a lock of its own for a hash lookup and a
///   connection setup, never across a query. Every method that touches the
///   database takes it, for microseconds, inside connectionForCurrentThread().
/// - `m_writers` serialises Mole's own writers against each other, exactly as
///   the single lock used to: open, close, applyMigrations, upsertVolume,
///   removeVolume, beginScan, carryForward, commitScan, abandonScan, insertBatch.
///   They stay serialised deliberately, because letting two of them race would
///   turn a slow write into a SQLITE_BUSY that commitScan()'s whole-generation
///   transaction has no caller written to handle.
/// - **The readers run their SQL under no lock of ours at all**: isOpen,
///   directoryTimes, volumes, search, factKeys, fileCount. WAL gives each one a
///   consistent snapshot without asking anybody's permission.
///
/// The one lock this replaced meant a scan's tens of thousands of short writes
/// starved the read the window was waiting for -- QMutex is not fair, so a
/// thread that releases and immediately reacquires can leave a waiter untouched.
/// Measured on an index of 723,405 files, the main thread sat at 0% CPU for
/// sixty seconds and the window never appeared.
///
/// Taken in that order when both are needed -- writers, then registry -- and
/// close() is the only place that needs both.
class IndexDatabase
{
public:
    /// What search() puts around the words of a transcript that matched.
    ///
    /// Two characters from Unicode's private use area, because no text read off
    /// an image holds them -- brackets, which this used to use, are in plenty of
    /// screenshots, and then the row cannot tell the match from the text. Whoever
    /// shows a snippet turns these into marking, after escaping the rest. See
    /// MOLE-492.
    static constexpr QChar kMatchOpen { 0xE000 };
    static constexpr QChar kMatchClose { 0xE001 };

    /// The schema this build understands.
    ///
    /// Public so a test can say "up to date" without typing the number, which is
    /// a number that changes with every migration and went stale the first time
    /// one was added. See applyMigrations().
    static constexpr int kSchemaVersion = 8;

    /// The longest transcript kept, in bytes of UTF-8. A longer one is cut at a
    /// character boundary. See ADR-0109 for why there is a bound at all.
    static constexpr int kMaxDerivedTextBytes = 32 * 1024;
    /// The most dimensions a stored vector may have. A longer one is refused.
    static constexpr int kMaxVectorDimensions = 2048;

    /// `filePath` is a real file; SQLite ":memory:" is not usable because the
    /// scanner and the UI share one connection by design.
    explicit IndexDatabase(QString filePath);
    ~IndexDatabase();

    IndexDatabase(const IndexDatabase&) = delete;
    IndexDatabase& operator=(const IndexDatabase&) = delete;

    /// The conventional location under the user's data directory.
    static QString defaultFilePath();

    [[nodiscard]] Result<void> open();
    void close();
    bool isOpen() const;

    /// Names the thread that draws the window, so that a query arriving from it
    /// says so instead of being noticed by somebody with a large index.
    ///
    /// The interface reads `IndexSummary` rather than this class -- see
    /// docs/adr/0066-the-interface-reads-the-index-from-a-snapshot.md -- and asks
    /// for a write through a task, the way `ForgetVolumeTask` does. A query from
    /// the drawing thread is a fault whatever it costs on the machine it was
    /// written on. It warns rather than refusing: the answer it would give is
    /// correct, and turning a slow interface into a broken one is not an
    /// improvement.
    ///
    /// **Reads and writes both**, since MOLE-274 moved the last write off that
    /// thread. `isOpen()` is not among them -- it reads an atomic and touches no
    /// database -- and `open()`, `close()` and `applyMigrations()` are outside it
    /// by construction, because they run on this very thread when the application
    /// starts and stops, which are the two moments that is correct. Pass nullptr
    /// to stop guarding.
    void doNotQueryFrom(QThread* thread);

    /// Replaces the question asked of SQLite at open() about whether it was
    /// built with FTS5. A seam for the tests: a distribution can build SQLite
    /// without it, and what the index does then has to be checked on a machine
    /// whose SQLite has it. Set before open().
    void setFullTextProbe(std::function<bool(const QSqlDatabase&)> probe);

    /// Whether text read from images can be stored and searched: the SQLite this
    /// build runs on has FTS5. Everything else, vectors included, works either
    /// way. Known once the index is open.
    bool fullTextAvailable() const { return m_fullText; }

    // ---- volumes ---------------------------------------------------------

    /// Creates the volume row or returns the existing one for this root.
    [[nodiscard]] Result<qint64> upsertVolume(const VfsUri& root, const QString& label);
    [[nodiscard]] Result<void> removeVolume(qint64 volumeId);
    [[nodiscard]] Result<QList<IndexVolume>> volumes() const;

    // ---- scanning --------------------------------------------------------
    //
    // A rescan builds the new contents beside the old ones and swaps them in
    // when it finishes. Every row carries the generation of the scan that
    // wrote it, a volume names the one generation that is its contents, and a
    // search reads the rows where the two agree -- so it sees the whole of the
    // previous scan or the whole of the new one, never the half that has been
    // re-walked so far.
    //
    // Emptying the volume first, which is what this used to do, meant a rescan
    // of a large tree answered every search with a fast, confident, short
    // answer for as long as it ran: no error, no warning, just fewer files
    // than there are. The window is hours on the sizes worth indexing.

    /// Opens a scan of `volumeId` and returns the generation its rows carry.
    /// Nothing written under it is visible to a search until commitScan().
    [[nodiscard]] Result<qint64> beginScan(qint64 volumeId);

    /// Inserts one batch inside a single transaction. Call repeatedly from a
    /// scan; keep batches around a couple of thousand rows.
    [[nodiscard]] Result<void> insertBatch(
        qint64 volumeId, qint64 generation, const QList<IndexedFile>& files);

    /// Makes `generation` the volume's contents and records the scan time,
    /// dropping what the previous one left. One transaction, so this instant
    /// is where a search stops seeing the old scan and starts seeing this one.
    /// `options` is what the scan was asked for, recorded on the volume so
    /// anything looking at a list of indexes can say what is in each. Written
    /// here and not at beginScan(), because only a finished scan's options
    /// describe what the volume holds -- an abandoned one leaves them alone the
    /// way it already leaves `last_scan` alone.
    ///
    /// `asked`, when given, is what the scan was asked for where that differs
    /// from what it did: an image option asked for and not done is recorded as
    /// skipped rather than as not asked.
    [[nodiscard]] Result<void> commitScan(qint64 volumeId, qint64 generation, const QDateTime& when,
        const ScanOptions& options, const std::optional<ScanOptions>& asked = std::nullopt);

    /// The suffixes counted as images for IndexVolume::images.
    static QStringList imageSuffixes();

    /// Every directory the volume's last finished scan recorded, by path,
    /// against the time it was last changed.
    ///
    /// A directory whose modification time has not moved has the same children,
    /// which is the cheap signal an incremental scan turns on. Loaded once at
    /// the start of a scan: a tree with a million files has thousands of
    /// directories, not millions.
    [[nodiscard]] Result<QHash<QString, qint64>> directoryTimes(qint64 volumeId) const;

    /// Copies the last finished scan's rows for `path` and everything under it
    /// into `generation`, facts included.
    ///
    /// What "keep what has not changed" means: a subtree the walk decided not
    /// to descend into is carried across rather than re-walked. Nothing is ever
    /// carried forward that the walk did not just see in a listing, which is
    /// what makes a deleted subtree disappear rather than linger.
    [[nodiscard]] Result<qint64> carryForward(qint64 volumeId, qint64 generation, const QString& path);

    /// The files -- not folders -- that `generation` holds under `path`.
    ///
    /// What a carried subtree brought across, for a scan that has to look at
    /// those files without walking them: one asked to read images has to find
    /// the ones no current result describes, and an unchanged folder is no proof
    /// that its images were ever read. See MOLE-478.
    ///
    /// **One row at a time**, handed to `visit` as it is read, on a forward-only
    /// query. It used to collect every row into a list -- and the driver kept its
    /// own copy of each as well -- so a nightly re-index of a disk whose
    /// top-level folder held a few million unchanged files materialised all of
    /// them at once, and threw most away as not images. `suffixes` narrows it in
    /// SQL: only rows whose extension, folded, is one of them -- or which have no
    /// extension, since that is decided by content -- leave SQLite. Empty means
    /// every file. See MOLE-538.
    [[nodiscard]] Result<void> forEachFileUnder(qint64 volumeId, qint64 generation, const QString& path,
        const QStringList& suffixes, const std::function<void(const IndexedFile&)>& visit) const;

    /// Throws away what a scan wrote without committing it. A cancelled or
    /// failed scan leaves the volume exactly as it was, `last_scan` included --
    /// and one killed with the process does too, because nothing it wrote was
    /// ever visible and the next beginScan() sweeps it out.
    [[nodiscard]] Result<void> abandonScan(qint64 volumeId, qint64 generation);

    // ---- what a scan derived from contents ----------------------------------
    //
    // Text read out of an image and vectors describing one, kept beside the
    // scan's rows rather than among them. See ADR-0109 and the note on
    // DerivedResult for why the key is the file's identity and not its row.

    /// Writes a batch of results in one transaction, each replacing whatever the
    /// same file had of the same kind. Refuses the whole batch, writing nothing,
    /// if any vector is empty, longer than kMaxVectorDimensions or of zero length,
    /// or if a transcript arrives while fullTextAvailable() is false. A
    /// transcript longer than kMaxDerivedTextBytes is cut, not refused.
    [[nodiscard]] Result<void> writeDerived(const QList<DerivedResult>& results);

    /// Every path of `volumeId` with a result of `kind` from `revision`, against
    /// the size and modification time it was recorded for.
    ///
    /// What a scan reads once before it starts, to tell which files already have
    /// an answer from this model: one whose stamp still matches costs nothing.
    [[nodiscard]] Result<QHash<QString, DerivedStamp>> derivedStamps(
        qint64 volumeId, DerivedKind kind, const QString& revision) const;

    /// The stored transcript of one file, whether or not it is still current, or
    /// nothing when there is none.
    [[nodiscard]] Result<std::optional<QString>> transcript(qint64 volumeId, const QString& path) const;

    /// Files whose current transcript matches `expression`, best first.
    ///
    /// `expression` is FTS5 query syntax and is passed through as it is: turning
    /// what somebody typed into one is the query language's business (MOLE-480).
    /// Only transcripts whose key still matches the volume's current scan are
    /// answered. `volumeIds` empty means every volume; `pathPrefix` empty means
    /// anywhere, otherwise the folder itself and what is under it.
    [[nodiscard]] Result<QList<DerivedTextHit>> matchText(const QString& expression,
        const QList<qint64>& volumeIds, const QString& pathPrefix, int limit,
        const QString& openMark = QStringLiteral("["), const QString& closeMark = QStringLiteral("]")) const;

    /// The current vectors of `revision` for these paths of `volumeId`, in no
    /// particular order. A path with no current vector of that revision is
    /// absent from the answer.
    [[nodiscard]] Result<QList<DerivedVector>> vectors(
        qint64 volumeId, const QStringList& paths, const QString& revision) const;

    // ---- reading ---------------------------------------------------------

    /// Answers the part of `query` that SQL can express.
    ///
    /// Only that part: what the planner could not push down is left to whoever
    /// has the entries, because a criterion the database cannot state is one it
    /// must not silently drop. See SearchPlan.
    ///
    /// A query asking `shows:` needs `scoring`, and is answered best first, at
    /// most `scoring->keep` rows, with nothing below the threshold.
    [[nodiscard]] Result<QList<IndexSearchHit>> search(
        const SearchQuery& query, ImageLikeScoring* scoring = nullptr) const;
    /// How many rows a search can currently reach. Rows an unfinished scan has
    /// written are not among them.
    [[nodiscard]] Result<qint64> fileCount(qint64 volumeId = -1) const;

    /// Which facts this volume's files were recorded as stating, or every
    /// volume's when -1.
    ///
    /// What a form offers has to follow this rather than a list written down in
    /// the form: a plugin that indexes a new fact should get a field without
    /// anybody editing the interface, and a key nothing in scope carries should
    /// not be offered at all.
    [[nodiscard]] Result<QStringList> factKeys(qint64 volumeId = -1) const;

    /// What `PRAGMA name` reads back as on *this thread's* connection, or an
    /// empty string when there is no answer.
    ///
    /// Here for the same reason DelimitedStore has one: the settings that let a
    /// scan write while the window reads are a property of a connection rather
    /// than of the index, so a claim about them has to be made from the thread
    /// that is being claimed about. A test that read them from whichever
    /// connection open() happened to make would be asserting nothing about the
    /// one a pool thread scans through.
    [[nodiscard]] QString pragmaValue(const QString& name) const;

private:
    /// Opens (or reuses) this thread's connection. Takes a lock of its own, so
    /// callers hold nothing of ours -- which is what lets a reader call it.
    QSqlDatabase connectionForCurrentThread() const { return m_connections.forCurrentThread(); }
    /// Warns when `what` is being asked from the thread that draws the window.
    void checkNotOnTheDrawingThread(const char* what) const;
    Result<void> applyMigrations();
    /// Creates the full-text table if this SQLite can, and clears rows of it
    /// that no longer belong to a derived result. Separate from the migrations
    /// because it follows the SQLite that is running rather than the schema: an
    /// index migrated where FTS5 was missing gets the table the first time it is
    /// opened where it is not.
    Result<void> ensureFullTextTable();
    /// The failure to report when this thread has no connection, carrying what
    /// the driver said about why -- which sqlError() cannot, having only an
    /// invalid QSqlDatabase to ask.
    Result<void> noConnection() const;
    /// A failure to report, from whichever of the two has it. A statement that
    /// failed carries its own error and the connection does not -- see the note on
    /// the query overload.
    static Result<void> sqlError(const QSqlQuery& query, const QString& context);
    static Result<void> sqlError(const QSqlDatabase& db, const QString& context);

    QString m_filePath;
    /// Serialises Mole's own writers. Readers never take it.
    mutable QMutex m_writers;
    /// Every thread's connection to the file, and the pragma block they are all
    /// held to. Takes a lock of its own for a hash lookup and never across a
    /// query, which is what lets a reader ask for one -- see ADR-0065.
    mutable sqlite::Connection m_connections;
    /// Atomic because a reader looks at it holding no lock.
    std::atomic<bool> m_open = false;
    /// The thread queries must not come from, or nullptr. Atomic for the same
    /// reason: it is read by a reader holding nothing.
    std::atomic<QThread*> m_noQueriesFrom = nullptr;
    /// Whether this SQLite has FTS5, decided at open(). Atomic for a reader.
    std::atomic<bool> m_fullText = false;
    std::function<bool(const QSqlDatabase&)> m_fullTextProbe;
};

} // namespace mole
