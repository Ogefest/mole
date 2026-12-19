#include "core/index/IndexDatabase.h"

#include "core/data/SqliteError.h"
#include "core/search/TextQuery.h"
#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QFloat16>
#include <QMutexLocker>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <QVariant>
#include <QtEndian>

#include <cmath>
#include <cstring>

namespace mole {
namespace {

    /// How long a write waits for another connection before giving up. Named
    /// because the sentence a reader gets says how long that was -- see
    /// sqlite::describe().
    constexpr int kBusyTimeoutMs = 5000;

    /// Whether the SQLite behind this connection was built with FTS5. Debian's
    /// and Qt's own both are; a distribution is free to build either without it.
    bool sqliteHasFullText(const QSqlDatabase& db)
    {
        QSqlQuery probe(db);
        return probe.exec(QStringLiteral("SELECT sqlite_compileoption_used('ENABLE_FTS5')")) && probe.next()
            && probe.value(0).toInt() == 1;
    }

    QString kindName(DerivedKind kind)
    {
        return kind == DerivedKind::Text ? QStringLiteral("text") : QStringLiteral("vector");
    }

    /// `text` as UTF-8, no longer than `limit` bytes, cut where a character
    /// starts so the stored text is still text.
    QByteArray cutAtCharacter(const QString& text, int limit)
    {
        QByteArray bytes = text.toUtf8();
        if (bytes.size() <= limit)
            return bytes;
        int end = limit;
        // A continuation byte is 10xxxxxx: back up to the byte that starts the
        // character the limit fell inside.
        while (end > 0 && (static_cast<unsigned char>(bytes.at(end)) & 0xC0) == 0x80)
            --end;
        bytes.truncate(end);
        return bytes;
    }

    /// The vector at unit length as little-endian half precision, or nothing
    /// when it has no length to divide by.
    std::optional<QByteArray> toHalves(const QList<float>& vector)
    {
        double norm = 0;
        for (const float v : vector)
            norm += double(v) * double(v);
        norm = std::sqrt(norm);
        if (!(norm > 0) || !std::isfinite(norm))
            return std::nullopt;
        QByteArray out(vector.size() * 2, Qt::Uninitialized);
        for (qsizetype i = 0; i < vector.size(); ++i) {
            quint16 bits = 0;
            const qfloat16 half(float(vector[i] / norm));
            std::memcpy(&bits, static_cast<const void*>(&half), 2);
            qToLittleEndian(bits, out.data() + i * 2);
        }
        return out;
    }

    /// The `LIKE`-free test for "this folder or under it", the way search()
    /// writes it: `instr` rather than `LIKE`, so `_` and `%` in a name are
    /// characters and not patterns.
    QString underFolder(const QString& column)
    {
        return QStringLiteral("(%1 = ? OR instr(%1, ?) = 1)").arg(column);
    }

} // namespace

QList<float> DerivedVector::values() const
{
    QList<float> out;
    out.reserve(dimension);
    for (int i = 0; i < dimension && (i + 1) * 2 <= halves.size(); ++i) {
        const quint16 bits = qFromLittleEndian<quint16>(halves.constData() + i * 2);
        qfloat16 half;
        std::memcpy(static_cast<void*>(&half), &bits, 2);
        out.append(float(half));
    }
    return out;
}

IndexDatabase::IndexDatabase(QString filePath)
    : m_filePath(std::move(filePath))
    , m_connections(m_filePath,
          sqlite::Connection::Settings {
              .readOnly = false,
              // WAL is what lets a scan write while the interface reads, and it
              // is the whole of ADR-0065. An index parked on a filesystem that
              // will not have it -- MOLE_INDEX_PATH pointing at a network mount
              // -- used to run in rollback-journal mode with nothing said, so
              // readers queued behind writers again and the fault was back
              // invisibly. Now it refuses to open and says which filesystem.
              .requireWal = true,
              .busyTimeoutMs = kBusyTimeoutMs,
              .pragmas
              = { QStringLiteral("PRAGMA synchronous=NORMAL"), QStringLiteral("PRAGMA foreign_keys=ON") },
          })
{
}

IndexDatabase::~IndexDatabase()
{
    close();
}

QString IndexDatabase::defaultFilePath()
{
    // An explicit override keeps tests and throwaway sessions out of the real
    // profile, and gives users a way to park a large index on another disk.
    const QByteArray override = qgetenv("MOLE_INDEX_PATH");
    if (!override.isEmpty())
        return QString::fromLocal8Bit(override);

    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(dir).filePath(QStringLiteral("index.sqlite"));
}

Result<void> IndexDatabase::open()
{
    QMutexLocker lock(&m_writers);
    if (m_open)
        return {};

    const QFileInfo info(m_filePath);
    if (!info.dir().exists() && !QDir().mkpath(info.dir().absolutePath())) {
        return Result<void>::failure(VfsError::IoError,
            QStringLiteral("Cannot create index directory %1").arg(info.dir().absolutePath()));
    }

    m_open = true;
    if (!connectionForCurrentThread().isOpen()) {
        m_open = false;
        // With what the driver said, which used to be dropped on the floor --
        // "Cannot open index /..." and nothing about why. See MOLE-306 for the
        // shape of that complaint and MOLE-356 for the last of it.
        const QString why = m_connections.lastError();
        return Result<void>::failure(VfsError::IoError,
            why.isEmpty() ? QStringLiteral("Cannot open index %1").arg(m_filePath)
                          : QStringLiteral("Cannot open index %1: %2").arg(m_filePath, why));
    }
    lock.unlock();

    // Asked once, of this connection: every connection opens the same library.
    m_fullText = m_fullTextProbe ? m_fullTextProbe(connectionForCurrentThread())
                                 : sqliteHasFullText(connectionForCurrentThread());

    Result<void> migration = applyMigrations();
    if (migration.ok())
        migration = ensureFullTextTable();
    if (!migration.ok()) {
        close();
        return migration;
    }
    return {};
}

void IndexDatabase::setFullTextProbe(std::function<bool(const QSqlDatabase&)> probe)
{
    m_fullTextProbe = std::move(probe);
}

Result<void> IndexDatabase::ensureFullTextTable()
{
    if (!m_fullText)
        return {};
    QMutexLocker lock(&m_writers);
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();

    // `remove_diacritics 2` on purpose: OCR drops and invents diacritics, so
    // wynikow has to find wyników -- and `2` rather than `1` because 1 leaves a
    // letter alone when it carries more than one mark. Not contentless: a match
    // nobody can see the reason for is a match nobody trusts, and only a table
    // that keeps the text can give snippet() something to cut. See ADR-0109.
    QSqlQuery create(db);
    if (!create.exec(QStringLiteral("CREATE VIRTUAL TABLE IF NOT EXISTS derived_text USING "
                                    "fts5(body, tokenize = 'unicode61 remove_diacritics 2')")))
        return sqlError(create, QStringLiteral("Creating the table of text read from images"));

    // A transcript whose derived row went while FTS5 was missing -- a volume
    // forgotten, a file changed -- could not be deleted then, because nothing
    // could touch this table. It matches nothing a search will join, but it is
    // still bytes on the disk.
    QSqlQuery orphans(db);
    if (!orphans.exec(QStringLiteral("DELETE FROM derived_text WHERE rowid NOT IN (SELECT id FROM derived)")))
        return sqlError(orphans, QStringLiteral("Clearing text left behind by removed files"));
    return {};
}

void IndexDatabase::close()
{
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return;
    m_open = false;

    // Close every thread's connection. Safe only once no task can still be
    // using the index -- the application tears down its TaskManager first.
    // That contract is what makes this safe now that a reader holds no lock of
    // ours while its query runs: nothing here waits for one to finish.
    m_connections.closeAll();
}

void IndexDatabase::doNotQueryFrom(QThread* thread)
{
    m_noQueriesFrom = thread;
}

void IndexDatabase::checkNotOnTheDrawingThread(const char* what) const
{
    if (m_noQueriesFrom.load() != QThread::currentThread())
        return;
    // Not qCWarning: this is a programming fault rather than an operational
    // fact, and it should be visible without anybody turning a category on.
    qWarning("Index query on the thread that draws the window: %s. Read IndexSummary, "
             "or ask through a task -- see ADR-0066.",
        what);
}

bool IndexDatabase::isOpen() const
{
    // Not guarded: this reads an atomic and touches no database, so the
    // interface is welcome to ask it as often as it likes.
    return m_open;
}

Result<void> IndexDatabase::sqlError(const QSqlQuery& query, const QString& context)
{
    // The query's error and not the connection's, which is the difference between
    // an explanation and a colon with nothing after it. A statement that fails
    // records its error on itself: QSqlDatabase::lastError() is about opening,
    // transactions and commits, and for a failed INSERT it is empty -- so
    // "Inserting indexed file: " is what every write failure in this file used to
    // report. Found writing the case for MOLE-306, which was about the *wording*
    // of a locked database and could say nothing at all here until this was fixed.
    return Result<void>::failure(VfsError::IoError,
        QStringLiteral("%1: %2").arg(context, sqlite::describe(query.lastError(), kBusyTimeoutMs)));
}

Result<void> IndexDatabase::sqlError(const QSqlDatabase& db, const QString& context)
{
    // Every write failure in this file arrives here, and until MOLE-306 every one
    // of them arrived as the driver's own text: "database is locked Unable to
    // fetch row" behind whatever this was doing. A locked index is another
    // connection holding the file and waiting is the answer, which is worth
    // saying, and it is not what a full disk needs.
    return Result<void>::failure(VfsError::IoError,
        QStringLiteral("%1: %2").arg(context, sqlite::describe(db.lastError(), kBusyTimeoutMs)));
}

QString IndexDatabase::pragmaValue(const QString& name) const
{
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return {};
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("PRAGMA %1").arg(name)) || !query.next())
        return {};
    return query.value(0).toString();
}

Result<void> IndexDatabase::noConnection() const
{
    // sqlError(db, ...) cannot say anything here. The QSqlDatabase is the
    // invalid one forCurrentThread() hands back when it could not open, and an
    // invalid connection has no lastError -- which is how thirteen callers came
    // to report "No index connection for this thread: " with nothing after the
    // colon. The reason belongs to the thing that tried to open it.
    const QString why = m_connections.lastError();
    return Result<void>::failure(VfsError::IoError,
        why.isEmpty() ? QStringLiteral("No index connection for this thread")
                      : QStringLiteral("No index connection for this thread: %1").arg(why));
}

Result<void> IndexDatabase::applyMigrations()
{
    QMutexLocker lock(&m_writers);
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();

    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("PRAGMA user_version")))
        return sqlError(query, QStringLiteral("Reading schema version"));

    int version = 0;
    if (query.next())
        version = query.value(0).toInt();
    // Finished, so no statement of this connection is still reading when a
    // migration drops something: SQLite refuses a DROP while one is, and says
    // the database is locked. See MOLE-484, the first migration to drop.
    query.finish();

    if (version == kSchemaVersion)
        return {};

    // A file from the future. The credential store already refuses one and says
    // so; this accepted it without a word and then wrote to a schema it does not
    // understand, which is how an index gets corrupted by an older build that
    // was only trying to help. Refusing is the same answer for the same reason:
    // there is nothing safe to do with columns nobody here has heard of, and a
    // read-only opening would be a second mode to keep working for ever.
    // See ADR-0093.
    if (version > kSchemaVersion) {
        return Result<void>::failure(VfsError::NotSupported,
            QStringLiteral("This index was written by a newer version of Mole (schema %1, this build "
                           "understands %2)")
                .arg(version)
                .arg(kSchemaVersion));
    }

    // Each block runs on its own so a database part way up the sequence gets
    // only what it is missing, and each is one transaction -- *including the
    // line that records it happened*, which is the whole of MOLE-356's first
    // fault. The version used to be written once, after every block, so a
    // failure in block 3 left user_version at 0 with blocks 1 and 2 applied.
    // The next open re-ran block 2, `ALTER TABLE files ADD COLUMN generation`
    // failed with "duplicate column name", and every open from then on failed
    // the same way until the user deleted the file. Written inside the
    // transaction, a block either happened and is recorded or did neither.
    const auto apply = [&db](int number, const QStringList& statements) -> Result<void> {
        if (!db.transaction())
            return sqlError(db, QStringLiteral("Starting migration %1").arg(number));
        for (const QString& statement : statements) {
            if (statement.isEmpty())
                continue; // a column that is already there -- see addColumn() below
            QSqlQuery migration(db);
            if (!migration.exec(statement)) {
                db.rollback();
                return sqlError(migration, QStringLiteral("Applying migration %1").arg(number));
            }
        }
        // PRAGMA user_version is a header write and takes part in the
        // transaction like any other, which is what makes this one step.
        QSqlQuery bump(db);
        if (!bump.exec(QStringLiteral("PRAGMA user_version=%1").arg(number))) {
            db.rollback();
            return sqlError(bump, QStringLiteral("Recording migration %1").arg(number));
        }
        if (!db.commit())
            return sqlError(db, QStringLiteral("Committing migration %1").arg(number));
        return {};
    };

    // `ALTER TABLE ... ADD COLUMN`, unless the column is already there.
    //
    // SQLite has no IF NOT EXISTS for a column, and every other statement in
    // these blocks has one -- which is why re-running a block only ever failed
    // on an ALTER. An index that an older Mole left half migrated has the column
    // and no record of it, and the block's job is that the column exists rather
    // than that this particular statement ran. Nothing was lost by running the
    // statement blind while the version was written once at the end; with the
    // version written per block, this is what lets the wreckage of an
    // interrupted upgrade be finished rather than refused for ever.
    const auto addColumn
        = [&db](const QString& table, const QString& name, const QString& definition) -> QString {
        QSqlQuery info(db);
        if (info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
            while (info.next()) {
                if (info.value(1).toString().compare(name, Qt::CaseInsensitive) == 0)
                    return {};
            }
        }
        return QStringLiteral("ALTER TABLE %1 ADD COLUMN %2 %3").arg(table, name, definition);
    };

    // Migrations are append-only: add a new `if (version < N)` block and bump
    // kSchemaVersion. Never edit an existing block -- users have it applied.
    if (version < 1) {
        const QStringList statements = {
            QStringLiteral(R"(
                CREATE TABLE IF NOT EXISTS volumes (
                    id        INTEGER PRIMARY KEY AUTOINCREMENT,
                    root_uri  TEXT NOT NULL UNIQUE,
                    label     TEXT NOT NULL,
                    last_scan INTEGER,
                    file_count INTEGER NOT NULL DEFAULT 0
                ))"),
            QStringLiteral(R"(
                CREATE TABLE IF NOT EXISTS files (
                    id          INTEGER PRIMARY KEY AUTOINCREMENT,
                    volume_id   INTEGER NOT NULL REFERENCES volumes(id) ON DELETE CASCADE,
                    name        TEXT NOT NULL,
                    name_folded TEXT NOT NULL,
                    path        TEXT NOT NULL,
                    parent_path TEXT NOT NULL,
                    extension   TEXT,
                    is_dir      INTEGER NOT NULL DEFAULT 0,
                    size        INTEGER NOT NULL DEFAULT 0,
                    mtime       INTEGER NOT NULL DEFAULT 0
                ))"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_name ON files(name_folded)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_volume ON files(volume_id)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_ext ON files(extension)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_size ON files(size)"),
        };

        if (Result<void> applied = apply(1, statements); !applied.ok())
            return applied;
    }

    if (version < 2) {
        // A scan writes its rows beside the ones already there and swaps them
        // in when it finishes; see the scanning section of the header for what
        // the two generation columns mean to a search.
        //
        // Both default to nought, which is what every row and every volume
        // already in an index will read as -- so an index built before this
        // migration stays visible in full, and its next rescan is the first
        // one to hand out a generation.
        const QStringList statements = {
            addColumn(QStringLiteral("files"), QStringLiteral("generation"),
                QStringLiteral("INTEGER NOT NULL DEFAULT 0")),
            addColumn(QStringLiteral("volumes"), QStringLiteral("generation"),
                QStringLiteral("INTEGER NOT NULL DEFAULT 0")),
            addColumn(QStringLiteral("volumes"), QStringLiteral("next_generation"),
                QStringLiteral("INTEGER NOT NULL DEFAULT 0")),
            // Every search joins on this pair, and so does the sweep that ends
            // a scan; without it both are a scan of the volume's whole extent.
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_generation "
                           "ON files(volume_id, generation)"),
        };

        if (Result<void> applied = apply(2, statements); !applied.ok())
            return applied;
    }

    if (version < 3) {
        // What a file says about itself. Key and value rather than a column
        // apiece, because the fields come from readers that plugins may add and
        // a schema migration per new EXIF tag is not a design.
        //
        // Numbers go in their own column so a range is a range in SQL; text
        // goes in the other; a fact is written to whichever fits and to both
        // when it makes sense -- an exposure is text to read and a number to
        // compare.
        const QStringList statements = {
            QStringLiteral(R"(
                CREATE TABLE IF NOT EXISTS file_facts (
                    file_id   INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,
                    key       TEXT NOT NULL,
                    text      TEXT,
                    num       REAL
                ))"),
            // One index per way of asking: a camera by name, an ISO by range.
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_facts_key_text ON file_facts(key, text)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_facts_key_num ON file_facts(key, num)"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_facts_file ON file_facts(file_id)"),
        };

        if (Result<void> applied = apply(3, statements); !applied.ok())
            return applied;
    }

    if (version < 4) {
        // A row that is not addressed the way its volume is: a file inside an
        // archive. Null for everything else, which is almost every row, so the
        // column costs a byte apiece and answers a question nothing else can.
        const QStringList statements = {
            addColumn(QStringLiteral("files"), QStringLiteral("uri"), QStringLiteral("TEXT")),
        };
        if (Result<void> applied = apply(4, statements); !applied.ok())
            return applied;
    }

    if (version < 5) {
        // What the scan that built a volume was asked for, so a list of indexes
        // can say which of them can answer a question about a camera and which
        // cannot. Nullable on purpose: a volume written before this has no
        // recorded options, and "not known" is the honest answer for it rather
        // than "no metadata", which would be a lie about a tree indexed with it.
        const QStringList statements = {
            addColumn(
                QStringLiteral("volumes"), QStringLiteral("scan_incremental"), QStringLiteral("INTEGER")),
            addColumn(QStringLiteral("volumes"), QStringLiteral("scan_metadata"), QStringLiteral("INTEGER")),
            addColumn(QStringLiteral("volumes"), QStringLiteral("scan_archives"), QStringLiteral("INTEGER")),
        };
        if (Result<void> applied = apply(5, statements); !applied.ok())
            return applied;
    }

    if (version < 6) {
        // A folded copy of a fact's text, so the index folds a fact the way it
        // has always folded a name.
        //
        // Names are stored twice -- `name` and `name_folded` -- precisely because
        // SQLite's LIKE and NOCASE fold ASCII only. Facts were stored once and
        // folded at query time by SQLite's `lower()`, which is also ASCII-only in
        // Qt's bundled build, against a term folded by `foldForSearch()`
        // (QString::toLower(), which is not). So `doc.author:lukasz` with the
        // Polish l matched a stored name in the walk and matched nothing in the
        // index -- the exact disagreement ADR-0036 exists to prevent.
        // See MOLE-372.
        //
        // Filled from what is already there, so an index built before this keeps
        // answering without a rescan. It is folded here with SQL's own lower(),
        // which is the best this statement can do; a rescan writes the proper
        // fold, and until then a non-ASCII fact answers exactly as badly as it
        // did before rather than not at all.
        const QStringList statements = {
            addColumn(QStringLiteral("file_facts"), QStringLiteral("text_folded"), QStringLiteral("TEXT")),
            QStringLiteral("UPDATE file_facts SET text_folded = lower(text) WHERE text_folded IS NULL"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_facts_key_folded "
                           "ON file_facts(key, text_folded)"),
        };
        if (Result<void> applied = apply(6, statements); !applied.ok())
            return applied;
    }

    if (version < 7) {
        // What a scan derives from a file's contents: the text read out of an
        // image, and a vector describing what one shows. See ADR-0109, which is
        // where ADR-0039's line against indexing contents moved to.
        //
        // **Keyed by the file's identity on its volume, not by files.id.** A
        // scan writes a new generation and an abandoned one is thrown away
        // (ADR-0035). That is right for rows that cost microseconds and wrong for
        // a transcript that cost a second: a three-hour scan cancelled at two
        // would lose two hours. A result here belongs to a volume, a path, a size
        // and a modification time, is answered while all four still match the
        // current scan, and needs nothing copied for that to stay true.
        //
        // The text itself is in derived_text, an FTS5 table created outside this
        // list by ensureFullTextTable(), because whether it can exist depends on
        // the SQLite that is running rather than on the schema.
        const QStringList statements = {
            QStringLiteral(R"(
                CREATE TABLE IF NOT EXISTS derived (
                    id        INTEGER PRIMARY KEY,
                    volume_id INTEGER NOT NULL REFERENCES volumes(id) ON DELETE CASCADE,
                    path      TEXT    NOT NULL,
                    size      INTEGER NOT NULL,
                    modified  INTEGER NOT NULL,
                    kind      TEXT    NOT NULL,
                    revision  TEXT    NOT NULL,
                    written   INTEGER NOT NULL,
                    UNIQUE (volume_id, path, kind)
                ))"),
            QStringLiteral(R"(
                CREATE TABLE IF NOT EXISTS derived_vectors (
                    derived_id INTEGER PRIMARY KEY REFERENCES derived(id) ON DELETE CASCADE,
                    dim        INTEGER NOT NULL,
                    vec        BLOB    NOT NULL
                ))"),
            // Every way a derived result meets its file goes by path: a search
            // joining a transcript to the row it describes, and the sweep at the
            // end of a scan finding the results whose file has gone. Without this
            // both are a scan of the volume's rows per result.
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_volume_path ON files(volume_id, path)"),
            // Nullable, as the three before them were: a volume scanned before
            // this was never asked about images, which is "not known".
            addColumn(
                QStringLiteral("volumes"), QStringLiteral("scan_image_text"), QStringLiteral("INTEGER")),
            addColumn(
                QStringLiteral("volumes"), QStringLiteral("scan_image_search"), QStringLiteral("INTEGER")),
        };
        if (Result<void> applied = apply(7, statements); !applied.ok())
            return applied;
    }

    if (version < 8) {
        // Every query that meets a derived result with its file asks by the
        // volume, the path *and* the generation. With idx_files_generation on
        // (volume_id, generation) and idx_files_volume_path on (volume_id, path),
        // SQLite -- without statistics -- saw two indexes of two equal columns
        // and took the first: each transcript or vector walked every file of its
        // volume, 10,000 vectors scored in 10.5 s, and the sweep at the end of a
        // rescan grew with the square of the volume. An index on all three is the
        // one best answer, and a lookup by path alone still uses its prefix. See
        // MOLE-484.
        const QStringList statements = {
            QStringLiteral("DROP INDEX IF EXISTS idx_files_volume_path"),
            QStringLiteral("CREATE INDEX IF NOT EXISTS idx_files_volume_path_generation "
                           "ON files(volume_id, path, generation)"),
        };
        if (Result<void> applied = apply(8, statements); !applied.ok())
            return applied;
    }

    return {};
}

Result<qint64> IndexDatabase::upsertVolume(const VfsUri& root, const QString& label)
{
    checkNotOnTheDrawingThread("upsertVolume()");
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();
    const QString rootUri = root.toString();

    QSqlQuery select(db);
    select.prepare(QStringLiteral("SELECT id FROM volumes WHERE root_uri = ?"));
    select.addBindValue(rootUri);
    if (!select.exec())
        return sqlError(select, QStringLiteral("Looking up volume")).error();
    if (select.next())
        return select.value(0).toLongLong();

    QSqlQuery insert(db);
    insert.prepare(QStringLiteral("INSERT INTO volumes (root_uri, label) VALUES (?, ?)"));
    insert.addBindValue(rootUri);
    insert.addBindValue(label.isEmpty() ? rootUri : label);
    if (!insert.exec())
        return sqlError(insert, QStringLiteral("Creating volume")).error();

    return insert.lastInsertId().toLongLong();
}

Result<void> IndexDatabase::removeVolume(qint64 volumeId)
{
    checkNotOnTheDrawingThread("removeVolume()");
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();
    // One transaction, because half of it is worse than neither. The rows going
    // without the volume leaves an index that says a drive holds nothing; the
    // volume going without its rows leaves rows no search can reach and nothing
    // will ever clear, because the sweep that clears them is per volume.
    if (!db.transaction())
        return sqlError(db, QStringLiteral("Removing volume"));

    QSqlQuery files(db);
    files.prepare(QStringLiteral("DELETE FROM files WHERE volume_id = ?"));
    files.addBindValue(volumeId);
    if (!files.exec()) {
        db.rollback();
        return sqlError(files, QStringLiteral("Removing volume files"));
    }

    // What its scans derived goes with it. The derived rows and their vectors
    // follow the volume by cascade; the text is in a virtual table that no
    // foreign key reaches, so it is taken first, while the rows still say which.
    if (m_fullText) {
        QSqlQuery text(db);
        text.prepare(QStringLiteral(
            "DELETE FROM derived_text WHERE rowid IN (SELECT id FROM derived WHERE volume_id = ?)"));
        text.addBindValue(volumeId);
        if (!text.exec()) {
            db.rollback();
            return sqlError(text, QStringLiteral("Removing the text read from a volume's images"));
        }
    }

    QSqlQuery volume(db);
    volume.prepare(QStringLiteral("DELETE FROM volumes WHERE id = ?"));
    volume.addBindValue(volumeId);
    if (!volume.exec()) {
        db.rollback();
        return sqlError(volume, QStringLiteral("Removing volume"));
    }

    if (!db.commit()) {
        db.rollback();
        return sqlError(db, QStringLiteral("Removing volume"));
    }
    return {};
}

Result<qint64> IndexDatabase::beginScan(qint64 volumeId)
{
    checkNotOnTheDrawingThread("beginScan()");
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();
    if (!db.transaction())
        return sqlError(db, QStringLiteral("Opening a scan")).error();

    QSqlQuery take(db);
    take.prepare(QStringLiteral("UPDATE volumes SET next_generation = next_generation + 1 WHERE id = ?"));
    take.addBindValue(volumeId);
    if (!take.exec()) {
        db.rollback();
        return sqlError(take, QStringLiteral("Taking a scan generation")).error();
    }

    QSqlQuery read(db);
    read.prepare(QStringLiteral("SELECT generation, next_generation FROM volumes WHERE id = ?"));
    read.addBindValue(volumeId);
    // A statement that failed and a statement that found nothing were the same
    // answer here, so a locked index reported "No indexed volume 3" -- a fact
    // about the database being busy, told as a fact about the drive not being
    // in it. Whoever read that went looking for a volume that was there.
    if (!read.exec()) {
        db.rollback();
        return sqlError(read, QStringLiteral("Opening a scan")).error();
    }
    if (!read.next()) {
        db.rollback();
        return VfsError::make(VfsError::NotFound, QStringLiteral("No indexed volume %1").arg(volumeId));
    }
    const qint64 visible = read.value(0).toLongLong();
    const qint64 generation = read.value(1).toLongLong();

    // Rows from a scan that never finished: one killed with the process leaves
    // them behind, because nothing ran afterwards to drop them. No search can
    // reach them and no commit will ever claim them, so this is where they go
    // -- otherwise a database grows by a dead scan every time one is killed.
    QSqlQuery sweep(db);
    sweep.prepare(QStringLiteral("DELETE FROM files WHERE volume_id = ? AND generation <> ?"));
    sweep.addBindValue(volumeId);
    sweep.addBindValue(visible);
    if (!sweep.exec()) {
        db.rollback();
        return sqlError(sweep, QStringLiteral("Clearing an abandoned scan")).error();
    }

    if (!db.commit()) {
        db.rollback();
        return sqlError(db, QStringLiteral("Opening a scan")).error();
    }
    return generation;
}

Result<QHash<QString, qint64>> IndexDatabase::directoryTimes(qint64 volumeId) const
{
    checkNotOnTheDrawingThread("directoryTimes()");
    // No lock. WAL gives this read its own snapshot, which is the whole
    // reason it is turned on -- see ADR-0065. A locker added back here is
    // a scan starving the window again.
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    QSqlQuery query(db);
    // Only folders that were already settled when the last scan ran.
    //
    // A folder changed in the same second the scan read it has the scan's own
    // timestamp and would look unchanged for ever after. Requiring it to be
    // strictly older costs one clause and closes a window that is small,
    // permanent, and impossible to notice from the outside.
    query.prepare(QStringLiteral("SELECT f.path, f.mtime FROM files f "
                                 "JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation "
                                 "WHERE f.volume_id = ? AND f.is_dir = 1 "
                                 "AND v.last_scan IS NOT NULL AND f.mtime < v.last_scan"));
    query.addBindValue(volumeId);
    if (!query.exec())
        return sqlError(query, QStringLiteral("Reading the last scan's folders")).error();

    QHash<QString, qint64> times;
    while (query.next())
        times.insert(query.value(0).toString(), query.value(1).toLongLong());
    return times;
}

Result<qint64> IndexDatabase::carryForward(qint64 volumeId, qint64 generation, const QString& path)
{
    checkNotOnTheDrawingThread("carryForward()");
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();
    if (!db.transaction())
        return sqlError(db, QStringLiteral("Carrying a subtree forward")).error();

    // The rows first, then their facts against the copies -- a fact belongs to
    // a row and the copy is a different row.
    QSqlQuery rows(db);
    rows.prepare(QStringLiteral(
        "INSERT INTO files (volume_id, generation, name, name_folded, path, parent_path, extension, "
        "is_dir, size, mtime, uri) "
        "SELECT f.volume_id, ?, f.name, f.name_folded, f.path, f.parent_path, f.extension, "
        "f.is_dir, f.size, f.mtime, f.uri "
        "FROM files f JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation "
        // Under it, not it: the walk saw the folder itself and has already
        // written its own row, which is the only reason it knows to carry the
        // rest across.
        "WHERE f.volume_id = ? AND f.path LIKE ? ESCAPE '\\'"));
    rows.addBindValue(generation);
    rows.addBindValue(volumeId);
    QString prefix = path;
    prefix.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
        .replace(QLatin1Char('%'), QStringLiteral("\\%"))
        .replace(QLatin1Char('_'), QStringLiteral("\\_"));
    rows.addBindValue(prefix + QStringLiteral("/%"));
    if (!rows.exec()) {
        db.rollback();
        return sqlError(rows, QStringLiteral("Carrying rows forward")).error();
    }
    const qint64 carried = rows.numRowsAffected();

    QSqlQuery facts(db);
    facts.prepare(QStringLiteral("INSERT INTO file_facts (file_id, key, text, text_folded, num) "
                                 "SELECT copy.id, m.key, m.text, m.text_folded, m.num FROM file_facts m "
                                 "JOIN files old ON old.id = m.file_id "
                                 "JOIN volumes v ON v.id = old.volume_id AND v.generation = old.generation "
                                 "JOIN files copy ON copy.volume_id = old.volume_id AND copy.generation = ? "
                                 "AND copy.path = old.path "
                                 "WHERE old.volume_id = ? AND old.path LIKE ? ESCAPE '\\'"));
    facts.addBindValue(generation);
    facts.addBindValue(volumeId);
    facts.addBindValue(prefix + QStringLiteral("/%"));
    if (!facts.exec()) {
        db.rollback();
        return sqlError(facts, QStringLiteral("Carrying a subtree's facts forward")).error();
    }

    if (!db.commit()) {
        db.rollback();
        return sqlError(db, QStringLiteral("Carrying a subtree forward")).error();
    }
    return carried;
}

QStringList IndexDatabase::imageSuffixes()
{
    return { QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"),
        QStringLiteral("bmp"), QStringLiteral("webp"), QStringLiteral("tif"), QStringLiteral("tiff"),
        QStringLiteral("heic"), QStringLiteral("heif"), QStringLiteral("avif"), QStringLiteral("jxl") };
}

Result<void> IndexDatabase::commitScan(qint64 volumeId, qint64 generation, const QDateTime& when,
    const ScanOptions& options, const std::optional<ScanOptions>& asked)
{
    checkNotOnTheDrawingThread("commitScan()");
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();
    // One transaction for the whole swap. A search runs either before it or
    // after it; there is no moment at which the volume holds some of each, and
    // a process that dies part way through leaves the previous scan intact.
    if (!db.transaction())
        return sqlError(db, QStringLiteral("Committing a scan"));

    QSqlQuery previous(db);
    previous.prepare(QStringLiteral("DELETE FROM files WHERE volume_id = ? AND generation <> ?"));
    previous.addBindValue(volumeId);
    previous.addBindValue(generation);
    if (!previous.exec()) {
        db.rollback();
        return sqlError(previous, QStringLiteral("Dropping the previous scan"));
    }

    // What was derived from a file that is not in this scan any more -- deleted,
    // or changed, which is the same thing to its transcript -- goes in the same
    // transaction, so a stale result is never left for a later search to find.
    // A file the scan saw unchanged keeps its results, whether or not this scan
    // was asked to read images: they are still true, and dropping them would
    // throw away an hour of OCR because somebody rescanned for the file list.
    const QString stale = QStringLiteral(
        "SELECT d.id FROM derived d WHERE d.volume_id = ? AND NOT EXISTS (SELECT 1 FROM files f "
        "WHERE f.volume_id = d.volume_id AND f.generation = ? AND f.path = d.path "
        "AND f.size = d.size AND f.mtime = d.modified)");
    QStringList sweeps;
    if (m_fullText)
        sweeps << QStringLiteral("DELETE FROM derived_text WHERE rowid IN (%1)").arg(stale);
    sweeps << QStringLiteral("DELETE FROM derived WHERE id IN (%1)").arg(stale);
    for (const QString& sweep : std::as_const(sweeps)) {
        QSqlQuery drop(db);
        drop.prepare(sweep);
        drop.addBindValue(volumeId);
        drop.addBindValue(generation);
        if (!drop.exec()) {
            db.rollback();
            return sqlError(drop, QStringLiteral("Dropping what was read from files that changed"));
        }
    }

    QSqlQuery swap(db);
    swap.prepare(QStringLiteral(
        "UPDATE volumes SET generation = ?, last_scan = ?, "
        "scan_incremental = ?, scan_metadata = ?, scan_archives = ?, "
        "scan_image_text = ?, scan_image_search = ?, "
        "file_count = (SELECT COUNT(*) FROM files WHERE volume_id = ? AND generation = ?) WHERE id = ?"));
    swap.addBindValue(generation);
    swap.addBindValue(when.toSecsSinceEpoch());
    swap.addBindValue(options.incremental ? 1 : 0);
    swap.addBindValue(options.metadata ? 1 : 0);
    swap.addBindValue(options.archives ? 1 : 0);
    // 1 done, 0 not asked, 2 asked for and skipped -- in the column that already
    // says which, so a volume needs no second pair to say why it holds nothing.
    const auto recorded = [](bool done, bool wanted) { return done ? 1 : (wanted ? 2 : 0); };
    swap.addBindValue(recorded(options.imageText, asked ? asked->imageText : options.imageText));
    swap.addBindValue(recorded(options.imageSearch, asked ? asked->imageSearch : options.imageSearch));
    swap.addBindValue(volumeId);
    swap.addBindValue(generation);
    swap.addBindValue(volumeId);
    if (!swap.exec()) {
        db.rollback();
        return sqlError(swap, QStringLiteral("Updating volume"));
    }

    if (!db.commit()) {
        db.rollback();
        return sqlError(db, QStringLiteral("Committing a scan"));
    }
    return {};
}

Result<void> IndexDatabase::forEachFileUnder(qint64 volumeId, qint64 generation, const QString& path,
    const QStringList& suffixes, const std::function<void(const IndexedFile&)>& visit) const
{
    checkNotOnTheDrawingThread("forEachFileUnder()");
    if (!m_open)
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Index is not open"));
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();

    // A range rather than LIKE, so it is answered from idx_files_volume_path:
    // every path under `path` sorts between "path/" and "path0", '0' being the
    // character after '/'.
    QString folder = path;
    while (folder.size() > 1 && folder.endsWith(QLatin1Char('/')))
        folder.chop(1);
    const QString from = folder == QLatin1String("/") ? folder : folder + QLatin1Char('/');
    const QString to = folder == QLatin1String("/") ? QStringLiteral("0") : folder + QLatin1Char('0');

    QString sql
        = QStringLiteral("SELECT name, path, parent_path, extension, size, mtime, uri FROM files "
                         "WHERE volume_id = ? AND generation = ? AND is_dir = 0 AND path >= ? AND path < ?");
    if (!suffixes.isEmpty()) {
        QStringList marks;
        marks.reserve(suffixes.size());
        for (qsizetype i = 0; i < suffixes.size(); ++i)
            marks.append(QStringLiteral("?"));
        sql += QStringLiteral(" AND (coalesce(extension, '') = '' OR lower(extension) IN (%1))")
                   .arg(marks.join(QLatin1Char(',')));
    }

    QSqlQuery query(db);
    // Forward-only, or the driver keeps a copy of every row it has handed over.
    query.setForwardOnly(true);
    query.prepare(sql);
    query.addBindValue(volumeId);
    query.addBindValue(generation);
    query.addBindValue(from);
    query.addBindValue(to);
    for (const QString& suffix : suffixes)
        query.addBindValue(suffix.toLower());
    if (!query.exec())
        return sqlError(query, QStringLiteral("Reading the files a scan carried across"));

    IndexedFile row;
    while (query.next()) {
        row.name = query.value(0).toString();
        row.path = query.value(1).toString();
        row.parentPath = query.value(2).toString();
        row.extension = query.value(3).toString();
        row.size = query.value(4).toLongLong();
        row.modifiedEpoch = query.value(5).toLongLong();
        row.uri = query.value(6).toString();
        visit(row);
    }
    if (query.lastError().isValid())
        return sqlError(query, QStringLiteral("Reading the files a scan carried across"));
    return {};
}

Result<void> IndexDatabase::abandonScan(qint64 volumeId, qint64 generation)
{
    checkNotOnTheDrawingThread("abandonScan()");
    QMutexLocker lock(&m_writers);
    if (!m_open)
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();
    QSqlQuery query(db);
    // Never the generation the volume is currently serving, whatever it is
    // handed. Abandoning a scan is a tidy-up, and a tidy-up that can empty a
    // 4 TB index is the fault this whole arrangement exists to remove.
    query.prepare(QStringLiteral("DELETE FROM files WHERE volume_id = ? AND generation = ? "
                                 "AND generation <> (SELECT generation FROM volumes WHERE id = ?)"));
    query.addBindValue(volumeId);
    query.addBindValue(generation);
    query.addBindValue(volumeId);
    if (!query.exec())
        return sqlError(query, QStringLiteral("Abandoning a scan"));
    return {};
}

Result<QList<IndexVolume>> IndexDatabase::volumes() const
{
    checkNotOnTheDrawingThread("volumes()");
    // No lock. WAL gives this read its own snapshot, which is the whole
    // reason it is turned on -- see ADR-0065. A locker added back here is
    // a scan starving the window again.
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();
    QSqlQuery query(db);
    // The counts beside the volume, in the same statement, because this is what
    // the snapshot reads on a pool thread (ADR-0066) and the indexes tab and the
    // scan dialog have no other way to ask. A transcript or a vector counts only
    // while its file is unchanged in the current scan, the same rule a search uses.
    QStringList suffixes;
    for (const QString& suffix : imageSuffixes())
        suffixes.append(QLatin1Char('\'') + suffix + QLatin1Char('\''));
    const QString current = QStringLiteral(
        "(SELECT COUNT(*) FROM derived d JOIN files f ON f.volume_id = d.volume_id AND f.path = d.path "
        "AND f.size = d.size AND f.mtime = d.modified AND f.generation = v.generation "
        "WHERE d.volume_id = v.id AND d.kind = '%1')");
    if (!query.exec(QStringLiteral("SELECT v.id, v.root_uri, v.label, v.last_scan, v.file_count, "
                                   "v.scan_incremental, v.scan_metadata, v.scan_archives, "
                                   "v.scan_image_text, v.scan_image_search, "
                                   "(SELECT COUNT(*) FROM files f WHERE f.volume_id = v.id AND f.generation = v.generation "
                                   "AND f.is_dir = 0 AND f.extension IN (%1)), %2, %3 "
                                   "FROM volumes v ORDER BY v.label")
                        .arg(suffixes.join(QLatin1Char(',')), current.arg(QStringLiteral("text")),
                            current.arg(QStringLiteral("vector")))))
        return sqlError(query, QStringLiteral("Listing volumes")).error();

    QList<IndexVolume> out;
    while (query.next()) {
        IndexVolume v;
        v.id = query.value(0).toLongLong();
        v.rootUri = query.value(1).toString();
        v.label = query.value(2).toString();
        const qint64 scan = query.value(3).toLongLong();
        if (scan > 0)
            v.lastScan = QDateTime::fromSecsSinceEpoch(scan);
        v.fileCount = query.value(4).toLongLong();
        // All three or none: they are written together by one finished scan, so
        // a volume either remembers what it was asked for or it does not.
        if (!query.value(5).isNull()) {
            ScanOptions asked;
            asked.incremental = query.value(5).toBool();
            asked.metadata = query.value(6).toBool();
            asked.archives = query.value(7).toBool();
            // Written by every scan since schema 7 and by none before it, so a
            // null here is a scan from before images could be asked about.
            v.imageOptionsKnown = !query.value(8).isNull();
            asked.imageText = query.value(8).toInt() == 1;
            asked.imageSearch = query.value(9).toInt() == 1;
            v.imageTextSkipped = query.value(8).toInt() == 2;
            v.imageSearchSkipped = query.value(9).toInt() == 2;
            v.scan = asked;
        }
        v.images = query.value(10).toLongLong();
        v.transcripts = query.value(11).toLongLong();
        v.descriptions = query.value(12).toLongLong();
        out.append(v);
    }
    return out;
}

Result<void> IndexDatabase::insertBatch(qint64 volumeId, qint64 generation, const QList<IndexedFile>& files)
{
    checkNotOnTheDrawingThread("insertBatch()");
    if (files.isEmpty())
        return {};

    QMutexLocker lock(&m_writers);
    if (!m_open)
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();
    if (!db.transaction())
        return sqlError(db, QStringLiteral("Starting insert batch"));

    QSqlQuery query(db);
    query.prepare(QStringLiteral("INSERT INTO files (volume_id, generation, name, name_folded, path, "
                                 "parent_path, extension, is_dir, size, mtime, uri) "
                                 "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    QSqlQuery fact(db);
    fact.prepare(QStringLiteral(
        "INSERT INTO file_facts (file_id, key, text, text_folded, num) VALUES (?, ?, ?, ?, ?)"));

    for (const IndexedFile& file : files) {
        query.addBindValue(volumeId);
        query.addBindValue(generation);
        query.addBindValue(file.name);
        query.addBindValue(foldForSearch(file.name));
        query.addBindValue(file.path);
        query.addBindValue(file.parentPath);
        query.addBindValue(file.extension);
        query.addBindValue(file.isDir ? 1 : 0);
        query.addBindValue(file.size);
        query.addBindValue(file.modifiedEpoch);
        query.addBindValue(file.uri.isEmpty() ? QVariant() : QVariant(file.uri));
        if (!query.exec()) {
            db.rollback();
            return sqlError(query, QStringLiteral("Inserting indexed file"));
        }

        if (file.facts.isEmpty())
            continue;
        const qint64 fileId = query.lastInsertId().toLongLong();
        for (const SearchFact& one : file.facts) {
            fact.addBindValue(fileId);
            fact.addBindValue(one.key);
            fact.addBindValue(one.text.isEmpty() ? QVariant() : QVariant(one.text));
            // Folded here, by the same function the search term goes through --
            // not by SQL's lower(), which folds ASCII only. See migration 6.
            fact.addBindValue(one.text.isEmpty() ? QVariant() : QVariant(foldForSearch(one.text)));
            fact.addBindValue(one.hasNumber ? QVariant(one.number) : QVariant());
            if (!fact.exec()) {
                db.rollback();
                return sqlError(fact, QStringLiteral("Inserting a file's own facts"));
            }
        }
    }

    if (!db.commit()) {
        db.rollback();
        return sqlError(db, QStringLiteral("Committing insert batch"));
    }
    return {};
}

Result<QList<IndexSearchHit>> IndexDatabase::search(const SearchQuery& query, ImageLikeScoring* scoring) const
{
    checkNotOnTheDrawingThread("search()");
    // No lock. WAL gives this read its own snapshot, which is the whole
    // reason it is turned on -- see ADR-0065. A locker added back here is
    // a scan starving the window again.
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    // Plain words: three questions, each answered by the query this function
    // already knows how to make, and the answers joined. One query with an OR
    // across them cannot be written, because FTS5's MATCH may not sit inside an
    // OR -- and three of them also say, for free, where each row matched. Name
    // first, then transcripts best first, then facts; a row found twice is kept
    // where it first came and gains the second source. See MOLE-493.
    {
        const SearchPlan words = planSearch(query, SearchSource::Index);
        const auto anything = std::find_if(words.pushedDown().cbegin(), words.pushedDown().cend(),
            [](const SearchPredicate& p) { return p.field == SearchPredicate::Field::Anything; });
        if (anything != words.pushedDown().cend()) {
            const SearchPredicate asked = *anything;
            SearchQuery base = query;
            base.predicates.removeIf([](const SearchPredicate& p) { return p.field == SearchPredicate::Field::Anything; });

            SearchPredicate anyFact;
            anyFact.field = SearchPredicate::Field::Metadata;
            anyFact.match = SearchPredicate::Match::Contains;
            anyFact.list = { QString() }; // any key: see the Metadata clause below
            anyFact.text = asked.text;
            anyFact.caseSensitive = asked.caseSensitive;
            anyFact.cost = PredicateCost::PushedDown;

            QList<std::pair<SearchPredicate, int>> askings {
                { SearchPredicate::name(asked.text, asked.caseSensitive), MatchedName } };
            if (m_fullText && !fullTextExpression(asked.text).isEmpty())
                askings.append({ SearchPredicate::imageText(asked.text), MatchedImageText });
            askings.append({ anyFact, MatchedMetadata });

            QList<IndexSearchHit> joined;
            QHash<QString, qsizetype> rowOf;
            const int limit = query.effectiveLimit();
            for (const auto& [predicate, source] : askings) {
                SearchQuery one = base;
                one.add(predicate);
                Result<QList<IndexSearchHit>> found = search(one, nullptr);
                if (!found.ok())
                    return found;
                for (IndexSearchHit& hit : found.value()) {
                    const auto known = rowOf.constFind(hit.uri);
                    if (known != rowOf.constEnd()) {
                        IndexSearchHit& kept = joined[*known];
                        kept.sources |= source;
                        if (kept.snippet.isEmpty())
                            kept.snippet = hit.snippet;
                        continue;
                    }
                    if (joined.size() >= limit)
                        continue;
                    hit.sources = source;
                    rowOf.insert(hit.uri, joined.size());
                    joined.append(std::move(hit));
                }
            }
            return joined;
        }
    }

    // The generations having to agree is what keeps a scan in progress out of
    // the answer: its rows are in the table and belong to no volume yet.
    QString sql = QStringLiteral(
        "SELECT f.name, v.root_uri, f.path, f.parent_path, f.is_dir, f.size, f.mtime, v.label, f.uri "
        "FROM files f JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation WHERE 1=1");
    // f.id is selected by nothing and needed by the fact subqueries below.
    QVariantList bindings;

    // Named rather than called inline. A range-for extends the lifetime of the range
    // expression's *result*, not of the temporaries that produced it -- and
    // pushedDown() hands back a reference into the plan, so a plan built on that line
    // is destroyed before the first iteration and the loop walks a QList whose
    // storage is gone. It reads as working, because the freed stack still holds the
    // old bytes; what it does instead is decided by whatever the compiler puts there
    // next. See MOLE-185.
    const SearchPlan plan = planSearch(query, SearchSource::Index);

    // `text:`, answered by a join to the transcripts rather than a subquery, so
    // each row can carry the words that matched and be ranked by how well. Every
    // `text:` in the query is ANDed into one expression. The transcript meets its
    // file on all four parts of its key, so a stale one is never an answer.
    QStringList textExpressions;
    for (const SearchPredicate& predicate : plan.pushedDown()) {
        if (predicate.field != SearchPredicate::Field::ImageText)
            continue;
        const QString expression = fullTextExpression(predicate.text);
        // Only punctuation was typed: no word, so no image has it.
        if (expression.isEmpty())
            return QList<IndexSearchHit>();
        textExpressions.append(QLatin1Char('(') + expression + QLatin1Char(')'));
    }
    const bool byText = !textExpressions.isEmpty();
    // `shows:`, answered by reading every candidate's vector and scoring it here
    // -- after every other criterion has narrowed the candidates in SQL. Joined
    // on the file's key like a transcript, and on any revision, so the vectors
    // another model made can be counted rather than silently missing. See
    // MOLE-481.
    bool byImage = false;
    for (const SearchPredicate& predicate : plan.pushedDown())
        byImage = byImage || predicate.field == SearchPredicate::Field::ImageLike;
    if (byImage && (!scoring || scoring->vector.isEmpty()))
        return VfsError::make(VfsError::NotSupported, QStringLiteral("Nothing to compare the images with"));
    if (byText && !m_fullText)
        return VfsError::make(VfsError::NotSupported, QStringLiteral("This build's SQLite cannot search text"));

    QString columns = QStringLiteral(
        "f.name, v.root_uri, f.path, f.parent_path, f.is_dir, f.size, f.mtime, v.label, f.uri");
    QString joins = QStringLiteral("FROM files f JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation");
    QString where = QStringLiteral("WHERE 1=1");
    if (byText) {
        columns += QStringLiteral(", snippet(derived_text, 0, ?, ?, '…', 12), bm25(derived_text)");
        joins += QStringLiteral(
            " JOIN derived d ON d.volume_id = f.volume_id AND d.path = f.path AND d.size = f.size "
            "AND d.modified = f.mtime AND d.kind = 'text' "
            "JOIN derived_text ON derived_text.rowid = d.id");
        where = QStringLiteral("WHERE derived_text MATCH ?");
        // The markers bind first: they are in the column list, ahead of the WHERE.
        bindings.append(QString(kMatchOpen));
        bindings.append(QString(kMatchClose));
        bindings.append(textExpressions.join(QStringLiteral(" AND ")));
    } else {
        columns += QStringLiteral(", NULL, NULL");
    }
    if (byImage) {
        columns += QStringLiteral(", dv.revision, x.dim, x.vec");
        joins += QStringLiteral(
            " JOIN derived dv ON dv.volume_id = f.volume_id AND dv.path = f.path AND dv.size = f.size "
            "AND dv.modified = f.mtime AND dv.kind = 'vector' "
            "JOIN derived_vectors x ON x.derived_id = dv.id");
    }
    sql = QStringLiteral("SELECT ") + columns + QLatin1Char(' ') + joins + QLatin1Char(' ') + where;

    for (const SearchPredicate& predicate : plan.pushedDown()) {
        switch (predicate.field) {
        case SearchPredicate::Field::Name:
            // instr() instead of LIKE: no wildcard escaping to get wrong, and
            // it lets the case-insensitive path use our Unicode-folded column.
            if (predicate.caseSensitive) {
                sql += QStringLiteral(" AND instr(f.name, ?) > 0");
                bindings.append(predicate.text);
            } else {
                sql += QStringLiteral(" AND instr(f.name_folded, ?) > 0");
                bindings.append(foldForSearch(predicate.text));
            }
            break;
        case SearchPredicate::Field::Extension: {
            // A list, so a search for photographs can say jpg, jpeg and heic
            // and mean one question. (`slots` would be a Qt macro.)
            QStringList placeholders;
            for (const QString& one : predicate.list) {
                placeholders.append(QStringLiteral("?"));
                bindings.append(one);
            }
            // An empty list never reaches here -- indexCanExpress() refuses it,
            // because `extension IN ()` is false in SQLite and matches nothing
            // where the walk's `list.isEmpty() || …` matches everything. Asserted
            // rather than assumed, since the clause below would be silent.
            Q_ASSERT(!placeholders.isEmpty());
            sql += QStringLiteral(" AND f.extension IN (%1)").arg(placeholders.join(QStringLiteral(", ")));
            break;
        }
        case SearchPredicate::Field::Size:
            sql += predicate.match == SearchPredicate::Match::AtMost ? QStringLiteral(" AND f.size <= ?")
                                                                     : QStringLiteral(" AND f.size >= ?");
            bindings.append(predicate.number);
            break;
        case SearchPredicate::Field::Kind:
            sql += QStringLiteral(" AND f.is_dir = ?");
            bindings.append(predicate.flag ? 1 : 0);
            break;
        case SearchPredicate::Field::Metadata: {
            // An EXISTS over the fact table rather than a join, so a file with
            // two cameras named in it comes back once. Both indexes are on
            // (key, …), so the key narrows first whichever way it is asked.
            //
            // NOT EXISTS for a negated one. The clause used to read only the
            // key, the match and the value, while indexCanExpress() said yes
            // whatever the flags -- so a negated predicate was pushed down and
            // evaluated as if it were not, and the index returned the inverse of
            // the walk. See MOLE-372.
            const QString key = predicate.list.value(0);
            const QString exists
                = predicate.negate ? QStringLiteral(" AND NOT EXISTS") : QStringLiteral(" AND EXISTS");
            // No key: any fact at all, which is what plain words ask of one. One
            // pass over the table rather than a subquery per file, since no index
            // starts with the text. See MOLE-493.
            if (key.isEmpty()) {
                sql += (predicate.negate ? QStringLiteral(" AND f.id NOT IN") : QStringLiteral(" AND f.id IN"))
                    + (predicate.caseSensitive
                            ? QStringLiteral(" (SELECT m.file_id FROM file_facts m WHERE instr(m.text, ?) > 0)")
                            : QStringLiteral(" (SELECT m.file_id FROM file_facts m WHERE instr(m.text_folded, ?) > 0)"));
                bindings.append(predicate.caseSensitive ? predicate.text : foldForSearch(predicate.text));
                break;
            }
            if (predicate.match == SearchPredicate::Match::AtLeast
                || predicate.match == SearchPredicate::Match::AtMost) {
                sql += exists
                    + QStringLiteral(" (SELECT 1 FROM file_facts m WHERE m.file_id = f.id "
                                     "AND m.key = ? AND m.num %1 ?)")
                          .arg(predicate.match == SearchPredicate::Match::AtMost ? QStringLiteral("<=")
                                                                                 : QStringLiteral(">="));
                bindings.append(key);
                bindings.append(predicate.numberValue);
            } else if (predicate.caseSensitive) {
                sql += exists
                    + QStringLiteral(" (SELECT 1 FROM file_facts m WHERE m.file_id = f.id "
                                     "AND m.key = ? AND instr(m.text, ?) > 0)");
                bindings.append(key);
                bindings.append(predicate.text);
            } else {
                // The folded column, not lower(m.text): SQLite's lower() folds
                // ASCII only, and the term arrives folded by foldForSearch(),
                // which does not. See migration 6 and MOLE-372.
                sql += exists
                    + QStringLiteral(" (SELECT 1 FROM file_facts m WHERE m.file_id = f.id "
                                     "AND m.key = ? AND instr(m.text_folded, ?) > 0)");
                bindings.append(key);
                bindings.append(foldForSearch(predicate.text));
            }
            break;
        }
        case SearchPredicate::Field::Modified:
            // The column the scan has been filling in since there was a scan.
            // Seconds since the epoch on both sides, and a row that has no date
            // -- mtime defaults to nought -- answers "before" and not "after",
            // which is what the walk does with an invalid QDateTime. See
            // MOLE-371.
            sql += predicate.match == SearchPredicate::Match::AtMost
                ? QStringLiteral(" AND f.mtime > 0 AND f.mtime <= ?")
                : QStringLiteral(" AND f.mtime >= ?");
            bindings.append(predicate.number);
            break;
        case SearchPredicate::Field::Created:
        case SearchPredicate::Field::Accessed:
        case SearchPredicate::Field::Hidden:
        case SearchPredicate::Field::TypeClass:
        case SearchPredicate::Field::Under: {
            // Answered on f.path, which holds where a row sits within its
            // volume -- including a member of an archive, whose path is written
            // under its container as <container>!<inside>. The uri column cannot
            // answer it: a member's uri is on the archive's own authority.
            //
            // instr(x, y) = 1 rather than LIKE, for the same reason the name
            // clause uses it: no wildcard escaping to get wrong. The volume is
            // asked as well, because two drives can hold the same path and a
            // uri names one of them.
            //
            // Two arms, because a folder and a volume can contain each other
            // either way round. A volume that *is* the folder or sits inside it
            // -- somebody scanned one subtree and is searching the tree above it
            // -- answers with all of its rows and no path test at all. A volume
            // that contains the folder answers with the rows whose path is
            // under it.
            //
            // A folder written with a separator at the end -- and the top of a
            // drive, file:///, always is -- is read without it, except the one
            // separator that is the root itself. Appending a second made
            // `file:////`, which no volume's root begins with, so a search from
            // the top of a drive answered nothing from the volumes inside it.
            // See MOLE-495.
            QString bare = predicate.text;
            while (bare.endsWith(QLatin1Char('/')) && !bare.endsWith(QLatin1String(":///")))
                bare.chop(1);
            const QString within = bare.endsWith(QLatin1Char('/')) ? bare : bare + QLatin1Char('/');
            const QString folder = VfsUri::fromString(bare).path();
            const QString folderWithin = folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/');
            sql += QStringLiteral(" AND ((v.root_uri = ? OR instr(v.root_uri, ?) = 1)"
                                  " OR (instr(?, v.root_uri) = 1"
                                  " AND (f.path = ? OR instr(f.path, ?) = 1 OR instr(f.path, ?) = 1)))");
            bindings.append(bare);
            bindings.append(within);
            bindings.append(bare);
            bindings.append(folder);
            bindings.append(folderWithin);
            // A folder-scoped search whose folder *is* an archive: its members
            // are under it by the same reading, spelled with the separator that
            // says "inside this container".
            bindings.append(folder + QLatin1Char('!'));
            break;
        }
        case SearchPredicate::Field::Path:
        case SearchPredicate::Field::Content:
            // Never pushed down; the planner does not hand these over.
            break;
        case SearchPredicate::Field::ImageText:
        case SearchPredicate::Field::ImageLike:
            // Joined above, before this loop.
            break;
        case SearchPredicate::Field::Anything:
            // Answered by the three queries at the top, and never reaches here.
            break;
        }
    }

    if (query.volumeId >= 0) {
        sql += QStringLiteral(" AND f.volume_id = ?");
        bindings.append(query.volumeId);
    }

    // Best match first when the words on an image were asked for: that is the
    // ranking the person asked for most plainly. Every candidate when what an
    // image shows was asked for, since the order is decided by the scoring below
    // and a limit here would be a limit on which images are looked at.
    if (byImage) {
        // Nothing to add: no order, no limit.
    } else {
        sql += byText ? QStringLiteral(" ORDER BY bm25(derived_text) LIMIT ?")
                      : QStringLiteral(" ORDER BY f.is_dir DESC, f.name COLLATE NOCASE LIMIT ?");
        bindings.append(query.effectiveLimit());
    }

    QSqlQuery statement(db);
    statement.prepare(sql);
    for (const QVariant& value : bindings)
        statement.addBindValue(value);

    if (!statement.exec())
        return sqlError(statement, QStringLiteral("Searching index")).error();

    // The scored ones, kept as a bounded heap whose top is the weakest kept, so
    // a hundred thousand candidates cost a hundred thousand comparisons and no
    // more memory than the answer.
    //
    // **Measured, 2026-12-10:** 100,000 vectors of 768 dimensions read and
    // scored in 0.49 s on one core of an i7-12700K, release build
    // (tst_ImageLike, MOLE_MEASURE_IMAGE_SEARCH=1). Two seconds is where a
    // vector index would start to earn its keep -- see ADR-0108 -- so this is
    // brute force on purpose until volumes are four times that.
    using Scored = std::pair<float, IndexSearchHit>;
    const auto weaker = [](const Scored& a, const Scored& b) { return a.first > b.first; };
    std::vector<Scored> best;
    std::vector<float> values;
    std::vector<qfloat16> halves;
    const int keep = scoring ? std::max(1, scoring->keep) : 0;
    if (scoring) {
        scoring->vectorsRead = 0;
        scoring->otherRevision = 0;
        scoring->wasCancelled = false;
    }

    QList<IndexSearchHit> hits;
    qint64 row = 0;
    while (statement.next()) {
        float similarity = 0;
        if (byImage) {
            // Between chunks of rows, so a cancel is answered within a moment
            // however large the volume.
            if ((++row % 1024) == 0 && scoring->cancelled && scoring->cancelled()) {
                scoring->wasCancelled = true;
                return QList<IndexSearchHit>();
            }
            ++scoring->vectorsRead;
            const int dimension = statement.value(12).toInt();
            // Another model's vector lives in another space: a score across the
            // two is a number with no meaning, so it is counted and skipped.
            if (statement.value(11).toString() != scoring->revision
                || dimension != static_cast<int>(scoring->vector.size())) {
                ++scoring->otherRevision;
                continue;
            }
            const QByteArray blob = statement.value(13).toByteArray();
            if (blob.size() < dimension * 2) {
                ++scoring->otherRevision;
                continue;
            }
            halves.resize(dimension);
            for (int i = 0; i < dimension; ++i) {
                const quint16 bits = qFromLittleEndian<quint16>(blob.constData() + i * 2);
                std::memcpy(static_cast<void*>(&halves[i]), &bits, 2);
            }
            values.resize(dimension);
            qFloatFromFloat16(values.data(), halves.data(), dimension);
            // Unit vectors on both sides, so the dot product is the cosine.
            for (int i = 0; i < dimension; ++i)
                similarity += values[i] * scoring->vector.at(i);
            if (similarity < scoring->threshold)
                continue;
        }

        IndexSearchHit hit;
        hit.name = statement.value(0).toString();
        const QString own = statement.value(8).toString();
        if (!own.isEmpty()) {
            hit.uri = own;
        } else {
            const VfsUri root = VfsUri::fromString(statement.value(1).toString());
            hit.uri = VfsUri(root.scheme(), root.authority(), statement.value(2).toString()).toString();
        }
        hit.parentPath = statement.value(3).toString();
        hit.isDir = statement.value(4).toInt() != 0;
        hit.size = statement.value(5).toLongLong();
        hit.modifiedEpoch = statement.value(6).toLongLong();
        hit.volumeLabel = statement.value(7).toString();
        if (byText) {
            // On one line: OCR writes a transcript in the lines it found, and a
            // row has room for one. See MOLE-492.
            hit.snippet = statement.value(9).toString().simplified();
            hit.rank = statement.value(10).toDouble();
        }
        if (!byImage) {
            hits.append(hit);
            continue;
        }
        hit.similarity = similarity;
        if (static_cast<int>(best.size()) < keep) {
            best.emplace_back(similarity, std::move(hit));
            std::push_heap(best.begin(), best.end(), weaker);
        } else if (similarity > best.front().first) {
            std::pop_heap(best.begin(), best.end(), weaker);
            best.back() = Scored(similarity, std::move(hit));
            std::push_heap(best.begin(), best.end(), weaker);
        }
    }
    if (byImage) {
        // Most alike first. A tie goes by name, so an answer does not reorder
        // itself between two runs of the same search.
        std::sort(best.begin(), best.end(), [](const Scored& a, const Scored& b) {
            if (a.first != b.first)
                return a.first > b.first;
            return a.second.name < b.second.name;
        });
        for (Scored& scored : best)
            hits.append(std::move(scored.second));
    }
    return hits;
}

Result<QStringList> IndexDatabase::factKeys(qint64 volumeId) const
{
    checkNotOnTheDrawingThread("factKeys()");
    // No lock. WAL gives this read its own snapshot, which is the whole
    // reason it is turned on -- see ADR-0065. A locker added back here is
    // a scan starving the window again.
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    // The same generation join a search makes, so a scan in progress cannot
    // offer a field for facts nothing can yet find.
    QString sql = QStringLiteral("SELECT DISTINCT m.key FROM file_facts m "
                                 "JOIN files f ON f.id = m.file_id "
                                 "JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation");
    QSqlQuery query(db);
    if (volumeId >= 0) {
        query.prepare(sql + QStringLiteral(" WHERE f.volume_id = ? ORDER BY m.key"));
        query.addBindValue(volumeId);
    } else {
        query.prepare(sql + QStringLiteral(" ORDER BY m.key"));
    }
    if (!query.exec())
        return sqlError(query, QStringLiteral("Listing the facts a volume holds")).error();

    QStringList keys;
    while (query.next())
        keys.append(query.value(0).toString());
    return keys;
}

Result<qint64> IndexDatabase::fileCount(qint64 volumeId) const
{
    checkNotOnTheDrawingThread("fileCount()");
    // No lock. WAL gives this read its own snapshot, which is the whole
    // reason it is turned on -- see ADR-0065. A locker added back here is
    // a scan starving the window again.
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));

    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();
    // What a search can reach, on the same join it uses, rather than every row
    // in the table -- a count that included a scan in progress would say the
    // index holds files nothing can find.
    const QString sql = QStringLiteral("SELECT COUNT(*) FROM files f JOIN volumes v "
                                       "ON v.id = f.volume_id AND v.generation = f.generation");
    QSqlQuery query(db);
    if (volumeId >= 0) {
        query.prepare(sql + QStringLiteral(" WHERE f.volume_id = ?"));
        query.addBindValue(volumeId);
    } else {
        query.prepare(sql);
    }
    if (!query.exec())
        return sqlError(query, QStringLiteral("Counting files")).error();
    if (!query.next())
        return qint64 { 0 };
    return query.value(0).toLongLong();
}

Result<void> IndexDatabase::writeDerived(const QList<DerivedResult>& results)
{
    checkNotOnTheDrawingThread("writeDerived()");
    if (results.isEmpty())
        return {};

    // Every result is checked before anything is written, so a batch is either
    // all in or not at all -- a scan that gets an error back knows that nothing
    // of what it sent is there, rather than an unknown part of it.
    QList<QByteArray> encoded;
    encoded.reserve(results.size());
    for (const DerivedResult& result : results) {
        if (result.kind == DerivedKind::Text) {
            if (!m_fullText) {
                return Result<void>::failure(
                    VfsError::NotSupported, QStringLiteral("This build's SQLite cannot search text"));
            }
            // Cut rather than refused: the first 32 KiB of a page of text is
            // still the page, and a transcript is bounded so that the index stays
            // the size of metadata rather than of the disk. See ADR-0109.
            encoded.append(cutAtCharacter(result.text, kMaxDerivedTextBytes));
            continue;
        }
        if (result.vector.isEmpty() || result.vector.size() > kMaxVectorDimensions) {
            return Result<void>::failure(VfsError::NotSupported,
                QStringLiteral("A vector of %1 dimensions cannot be stored; at most %2 can")
                    .arg(result.vector.size())
                    .arg(kMaxVectorDimensions));
        }
        std::optional<QByteArray> halves = toHalves(result.vector);
        if (!halves) {
            return Result<void>::failure(
                VfsError::NotSupported, QStringLiteral("A vector with no length cannot be stored"));
        }
        encoded.append(*halves);
    }

    QMutexLocker lock(&m_writers);
    if (!m_open)
        return Result<void>::failure(VfsError::IoError, QStringLiteral("Index is not open"));
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection();
    if (!db.transaction())
        return sqlError(db, QStringLiteral("Writing what was read from images"));

    // One row per file and kind: a new result replaces the old one in place,
    // keeping its id, so the text and the vector it owns are replaced rather
    // than left behind under an id nothing points at.
    QSqlQuery upsert(db);
    upsert.prepare(QStringLiteral(
        "INSERT INTO derived (volume_id, path, size, modified, kind, revision, written) "
        "VALUES (?, ?, ?, ?, ?, ?, ?) ON CONFLICT (volume_id, path, kind) DO UPDATE SET "
        "size = excluded.size, modified = excluded.modified, revision = excluded.revision, "
        "written = excluded.written"));
    QSqlQuery id(db);
    id.prepare(QStringLiteral("SELECT id FROM derived WHERE volume_id = ? AND path = ? AND kind = ?"));
    QSqlQuery dropText(db);
    QSqlQuery addText(db);
    if (m_fullText) {
        dropText.prepare(QStringLiteral("DELETE FROM derived_text WHERE rowid = ?"));
        addText.prepare(QStringLiteral("INSERT INTO derived_text (rowid, body) VALUES (?, ?)"));
    }
    QSqlQuery vector(db);
    vector.prepare(QStringLiteral("INSERT OR REPLACE INTO derived_vectors (derived_id, dim, vec) VALUES (?, ?, ?)"));

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (qsizetype i = 0; i < results.size(); ++i) {
        const DerivedResult& result = results.at(i);
        const QString kind = kindName(result.kind);
        upsert.addBindValue(result.volumeId);
        upsert.addBindValue(result.path);
        upsert.addBindValue(result.size);
        upsert.addBindValue(result.modifiedEpoch);
        upsert.addBindValue(kind);
        upsert.addBindValue(result.revision);
        upsert.addBindValue(now);
        if (!upsert.exec()) {
            db.rollback();
            return sqlError(upsert, QStringLiteral("Writing what was read from an image"));
        }

        id.addBindValue(result.volumeId);
        id.addBindValue(result.path);
        id.addBindValue(kind);
        if (!id.exec() || !id.next()) {
            db.rollback();
            return sqlError(id, QStringLiteral("Finding what was just written"));
        }
        const qint64 derivedId = id.value(0).toLongLong();
        id.finish();

        if (result.kind == DerivedKind::Text) {
            dropText.addBindValue(derivedId);
            if (!dropText.exec()) {
                db.rollback();
                return sqlError(dropText, QStringLiteral("Replacing the text read from an image"));
            }
            addText.addBindValue(derivedId);
            addText.addBindValue(QString::fromUtf8(encoded.at(i)));
            if (!addText.exec()) {
                db.rollback();
                return sqlError(addText, QStringLiteral("Writing the text read from an image"));
            }
        } else {
            vector.addBindValue(derivedId);
            vector.addBindValue(int(result.vector.size()));
            vector.addBindValue(encoded.at(i));
            if (!vector.exec()) {
                db.rollback();
                return sqlError(vector, QStringLiteral("Writing what an image shows"));
            }
        }
    }

    if (!db.commit()) {
        db.rollback();
        return sqlError(db, QStringLiteral("Writing what was read from images"));
    }
    return {};
}

Result<QHash<QString, DerivedStamp>> IndexDatabase::derivedStamps(
    qint64 volumeId, DerivedKind kind, const QString& revision) const
{
    checkNotOnTheDrawingThread("derivedStamps()");
    // No lock: a reader, as directoryTimes() is. See ADR-0065.
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT path, size, modified FROM derived WHERE volume_id = ? AND kind = ? AND revision = ?"));
    query.addBindValue(volumeId);
    query.addBindValue(kindName(kind));
    query.addBindValue(revision);
    if (!query.exec())
        return sqlError(query, QStringLiteral("Reading what has already been read from images")).error();

    QHash<QString, DerivedStamp> stamps;
    while (query.next())
        stamps.insert(query.value(0).toString(), DerivedStamp { query.value(1).toLongLong(), query.value(2).toLongLong() });
    return stamps;
}

Result<std::optional<QString>> IndexDatabase::transcript(qint64 volumeId, const QString& path) const
{
    checkNotOnTheDrawingThread("transcript()");
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));
    if (!m_fullText)
        return std::optional<QString>();
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT t.body FROM derived d JOIN derived_text t ON t.rowid = d.id "
                                 "WHERE d.volume_id = ? AND d.path = ? AND d.kind = 'text'"));
    query.addBindValue(volumeId);
    query.addBindValue(path);
    if (!query.exec())
        return sqlError(query, QStringLiteral("Reading the text read from an image")).error();
    if (!query.next())
        return std::optional<QString>();
    return std::optional<QString>(query.value(0).toString());
}

Result<QList<DerivedTextHit>> IndexDatabase::matchText(const QString& expression, const QList<qint64>& volumeIds,
    const QString& pathPrefix, int limit, const QString& openMark, const QString& closeMark) const
{
    checkNotOnTheDrawingThread("matchText()");
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));
    if (!m_fullText)
        return VfsError::make(VfsError::NotSupported, QStringLiteral("This build's SQLite cannot search text"));
    // Nothing to look for matches nothing, rather than being a syntax error.
    if (expression.trimmed().isEmpty())
        return QList<DerivedTextHit>();
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    // The transcript is joined to the volume's current rows on all four parts of
    // its key, so a transcript of a file that has since changed is not answered
    // even before the next commit sweeps it out.
    QString sql = QStringLiteral(
        "SELECT d.id, snippet(derived_text, 0, ?, ?, '…', 12), bm25(derived_text), "
        "f.name, v.root_uri, f.path, f.parent_path, f.is_dir, f.size, f.mtime, v.label, f.uri "
        "FROM derived_text "
        "JOIN derived d ON d.id = derived_text.rowid AND d.kind = 'text' "
        "JOIN files f ON f.volume_id = d.volume_id AND f.path = d.path AND f.size = d.size "
        "AND f.mtime = d.modified "
        "JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation "
        "WHERE derived_text MATCH ?");
    QVariantList bindings { openMark, closeMark, expression };
    if (!volumeIds.isEmpty()) {
        QStringList marks;
        for (const qint64 volume : volumeIds) {
            marks << QStringLiteral("?");
            bindings << volume;
        }
        sql += QStringLiteral(" AND d.volume_id IN (%1)").arg(marks.join(QStringLiteral(", ")));
    }
    if (!pathPrefix.isEmpty()) {
        QString folder = pathPrefix;
        while (folder.size() > 1 && folder.endsWith(QLatin1Char('/')))
            folder.chop(1);
        sql += QStringLiteral(" AND ") + underFolder(QStringLiteral("f.path"));
        bindings << folder << (folder == QStringLiteral("/") ? folder : folder + QLatin1Char('/'));
    }
    sql += QStringLiteral(" ORDER BY bm25(derived_text) LIMIT ?");
    bindings << qMax(1, limit);

    QSqlQuery query(db);
    query.prepare(sql);
    for (const QVariant& value : std::as_const(bindings))
        query.addBindValue(value);
    if (!query.exec())
        return sqlError(query, QStringLiteral("Searching the text read from images")).error();

    QList<DerivedTextHit> hits;
    while (query.next()) {
        DerivedTextHit hit;
        hit.derivedId = query.value(0).toLongLong();
        hit.snippet = query.value(1).toString().simplified();
        hit.rank = query.value(2).toDouble();
        hit.file.name = query.value(3).toString();
        const QString own = query.value(11).toString();
        if (!own.isEmpty()) {
            hit.file.uri = own;
        } else {
            const VfsUri root = VfsUri::fromString(query.value(4).toString());
            hit.file.uri = VfsUri(root.scheme(), root.authority(), query.value(5).toString()).toString();
        }
        hit.file.parentPath = query.value(6).toString();
        hit.file.isDir = query.value(7).toInt() != 0;
        hit.file.size = query.value(8).toLongLong();
        hit.file.modifiedEpoch = query.value(9).toLongLong();
        hit.file.volumeLabel = query.value(10).toString();
        hits.append(hit);
    }
    return hits;
}

Result<QList<DerivedVector>> IndexDatabase::vectors(
    qint64 volumeId, const QStringList& paths, const QString& revision) const
{
    checkNotOnTheDrawingThread("vectors()");
    if (!m_open)
        return VfsError::make(VfsError::IoError, QStringLiteral("Index is not open"));
    QSqlDatabase db = connectionForCurrentThread();
    if (!db.isOpen())
        return noConnection().error();

    QList<DerivedVector> out;
    // In chunks, so a candidate list of any length stays under SQLite's limit
    // on bound parameters.
    constexpr int kChunk = 500;
    for (qsizetype from = 0; from < paths.size(); from += kChunk) {
        const QStringList chunk = paths.mid(from, kChunk);
        QStringList marks;
        marks.fill(QStringLiteral("?"), chunk.size());
        QSqlQuery query(db);
        query.prepare(QStringLiteral(
            "SELECT d.path, x.dim, x.vec FROM derived d JOIN derived_vectors x ON x.derived_id = d.id "
            "JOIN files f ON f.volume_id = d.volume_id AND f.path = d.path AND f.size = d.size "
            "AND f.mtime = d.modified "
            "JOIN volumes v ON v.id = f.volume_id AND v.generation = f.generation "
            "WHERE d.volume_id = ? AND d.kind = 'vector' AND d.revision = ? AND d.path IN (%1)")
                          .arg(marks.join(QStringLiteral(", "))));
        query.addBindValue(volumeId);
        query.addBindValue(revision);
        for (const QString& path : chunk)
            query.addBindValue(path);
        if (!query.exec())
            return sqlError(query, QStringLiteral("Reading what images show")).error();
        while (query.next())
            out.append(DerivedVector { query.value(0).toString(), query.value(1).toInt(), query.value(2).toByteArray() });
    }
    return out;
}

} // namespace mole
