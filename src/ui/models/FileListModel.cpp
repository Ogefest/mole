#include "ui/models/FileListModel.h"

#include <climits>

#include "ui/ThumbnailSource.h"

#include "core/text/DateWords.h"
#include "core/text/SizeWords.h"
#include "core/vcs/Repository.h"
#include "core/vfs/PathWords.h"

#include <QCollator>
#include <QLocale>
#include <QMimeDatabase>
#include <QSet>
#include <QUrl>

#include <algorithm>

namespace mole {
namespace {

    /// Natural ordering, so "file10" sorts after "file9" the way a person
    /// expects rather than the way strcmp does.
    ///
    /// **In the reader's own locale, unless there is not one.** A process started
    /// with nothing said about language gets `QLocale::C`, and a C collator
    /// ignores numeric mode altogether -- so "file10" came before "file9" on
    /// every machine whose environment says nothing, which is the ordinary state
    /// of a container, a cron job and a service started at boot. Any real locale
    /// engages ICU's numeric collation; English is what to fall back on, because
    /// it is the language the rest of the interface is written in. Found by the
    /// second-family job in MOLE-297, where nothing sets LANG.
    const QCollator& nameCollator()
    {
        static const QCollator collator = [] {
            QCollator c(QLocale().language() == QLocale::C ? QLocale(QLocale::English, QLocale::UnitedStates)
                                                           : QLocale());
            c.setNumericMode(true);
            c.setCaseSensitivity(Qt::CaseInsensitive);
            return c;
        }();
        return collator;
    }

    QString iconFor(const FileEntry& entry)
    {
        if (entry.isDir)
            return QStringLiteral("\U0001F4C1");

        static const QHash<QString, QString> bySuffix {
            { QStringLiteral("pdf"), QStringLiteral("\U0001F4D5") },
            { QStringLiteral("txt"), QStringLiteral("\U0001F4C4") },
            { QStringLiteral("md"), QStringLiteral("\U0001F4C4") },
            { QStringLiteral("mp3"), QStringLiteral("\U0001F3B5") },
            { QStringLiteral("flac"), QStringLiteral("\U0001F3B5") },
            { QStringLiteral("wav"), QStringLiteral("\U0001F3B5") },
            { QStringLiteral("png"), QStringLiteral("\U0001F5BC") },
            { QStringLiteral("jpg"), QStringLiteral("\U0001F5BC") },
            { QStringLiteral("jpeg"), QStringLiteral("\U0001F5BC") },
            { QStringLiteral("svg"), QStringLiteral("\U0001F5BC") },
            { QStringLiteral("mp4"), QStringLiteral("\U0001F3AC") },
            { QStringLiteral("mkv"), QStringLiteral("\U0001F3AC") },
            { QStringLiteral("zip"), QStringLiteral("\U0001F5DC") },
            { QStringLiteral("gz"), QStringLiteral("\U0001F5DC") },
            { QStringLiteral("tar"), QStringLiteral("\U0001F5DC") },
            { QStringLiteral("sqlite"), QStringLiteral("\U0001F5C3") },
            { QStringLiteral("db"), QStringLiteral("\U0001F5C3") },
            { QStringLiteral("duckdb"), QStringLiteral("\U0001F5C3") },
            { QStringLiteral("parquet"), QStringLiteral("\U0001F4CA") },
            { QStringLiteral("csv"), QStringLiteral("\U0001F4CA") },
            { QStringLiteral("xlsx"), QStringLiteral("\U0001F4CA") },
        };

        return bySuffix.value(entry.uri.suffix(), QStringLiteral("\U0001F4C4"));
    }

} // namespace

FileListModel::FileListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

void FileListModel::setEntries(FileEntryList entries, Measurements measurements)
{
    beginResetModel();
    m_all = std::move(entries);
    // A measurement describes the tree as it was when it was taken, so a listing
    // of somewhere else starts without any. A re-listing of the same folder keeps
    // the ones whose entry is still here: losing them on every refresh threw away
    // minutes of measuring each time the window came back. See MOLE-455.
    if (measurements == Measurements::KeepWherePresent && !m_measured.isEmpty()) {
        QSet<QString> present;
        present.reserve(m_all.size());
        for (const FileEntry& entry : std::as_const(m_all))
            present.insert(entry.uri.toString());
        for (auto it = m_measured.begin(); it != m_measured.end();) {
            if (present.contains(it.key()))
                ++it;
            else
                it = m_measured.erase(it);
        }
    } else {
        m_measured.clear();
    }
    // Where rows came from belongs to the listing that produced them.
    m_indexed.clear();
    m_matches.clear();
    m_withdrawn.clear();
    const bool hadSources = !m_sources.isEmpty();
    m_sources.clear();
    m_kindOf.clear();
    rebuildVisible();
    pruneSelection();
    endResetModel();
    emit countChanged();
    emit selectionChanged();
    if (hadSources)
        facetsMoved();
}

void FileListModel::appendEntries(const FileEntryList& entries)
{
    if (entries.isEmpty())
        return;

    // What this must not be is a re-sort of everything found so far: doing that
    // on every batch is quadratic, on the thread that draws the window, and it
    // is what made a long search freeze the interface while a longer analysis --
    // which never touches a visible model -- stayed smooth. Measured at forty
    // thousand results in batches of two hundred: 9.7 seconds re-sorting, a
    // fraction of a second merging.
    const int base = static_cast<int>(m_all.size());
    m_all.append(entries);

    QList<int> fresh;
    fresh.reserve(entries.size());
    for (qsizetype offset = 0; offset < entries.size(); ++offset) {
        const FileEntry& entry = entries.at(offset);
        if (!passesFilters(entry))
            continue;
        fresh.append(base + static_cast<int>(offset));
    }

    if (fresh.isEmpty()) {
        // Nothing new to show, but "12 of 340" counts what was found, not what
        // got past the filter.
        emit countChanged();
        return;
    }

    insertIntoVisible(std::move(fresh));
    emit countChanged();
}

void FileListModel::insertIntoVisible(QList<int> fresh)
{
    if (fresh.isEmpty())
        return;
    const auto order = [this](int a, int b) { return lessThan(m_all.at(a), m_all.at(b)); };
    std::stable_sort(fresh.begin(), fresh.end(), order);

    // Sorting means a new batch lands all over the list rather than at the end,
    // which is why this used to be a reset. A reset throws away the view's
    // scroll position and the row under the cursor, so results that arrive
    // while somebody is reading them pull the page out from under them.
    //
    // Each stretch of new rows is announced as an insertion instead. Stretches
    // rather than single rows because a sorted batch mostly lands in runs, and
    // the signals are what the view pays for.
    //
    // Applied one stretch at a time, rather than built to one side and swapped
    // in at the end: between one beginInsertRows and the next, what the model
    // reports has to be what it actually holds, or the view is counting rows
    // nobody told it about.
    m_visible.reserve(m_visible.size() + fresh.size());

    qsizetype at = 0;
    qsizetype incoming = 0;
    while (incoming < fresh.size()) {
        // Where this one goes, found by bisection rather than by walking. A
        // merge walks because it is rewriting every row anyway; here almost
        // every row keeps its place, and comparing names means asking the
        // collator, which is the expensive part. Searching from `at` rather
        // than from the start keeps the whole batch to one pass of the list.
        //
        // upper_bound, not lower_bound: an equal name lands after the row
        // already on screen, which is what a stable sort of the two together
        // would do.
        at = std::upper_bound(m_visible.cbegin() + at, m_visible.cend(), fresh.at(incoming), order)
            - m_visible.cbegin();

        qsizetype count = 0;
        while (incoming + count < fresh.size()
            && (at == m_visible.size() || order(fresh.at(incoming + count), m_visible.at(at))))
            ++count;

        beginInsertRows(QModelIndex(), static_cast<int>(at), static_cast<int>(at + count - 1));
        m_visible.insert(at, count, 0);
        for (qsizetype k = 0; k < count; ++k)
            m_visible[at + k] = fresh.at(incoming + k);
        endInsertRows();

        incoming += count;
        at += count;
    }
}

void FileListModel::mergeEntries(const FileEntryList& entries)
{
    FileEntryList fresh;
    fresh.reserve(entries.size());

    for (const FileEntry& entry : entries) {
        const QString uri = entry.uri.toString();
        const auto known = m_indexed.constFind(uri);
        if (known == m_indexed.constEnd()) {
            fresh.append(entry);
            continue;
        }

        // The walk found what the scan remembered: the row stops being a memory,
        // because these are the facts on disk.
        const int offset = known->offset;
        m_indexed.erase(known);
        if (offset < 0 || offset >= m_all.size())
            continue;
        m_all[offset] = entry;

        const int row = static_cast<int>(m_visible.indexOf(offset));
        if (row < 0)
            continue;

        // **And it moves if its sort key changed.** This used to keep the row
        // where it sat, on the grounds that moving it would pull the list out
        // from under whoever is reading it -- but under a size or date sort the
        // replaced row is then in the wrong place, and appendEntries() bisects on
        // the premise that the visible list is ordered. The next batch of
        // streamed results was therefore inserted at positions computed from a
        // false premise: rows landing out of order, and an upper_bound that can
        // step past where it should have stopped. A mixed search (ADR-0038) is
        // exactly the path that merges and then goes on streaming. One row moving
        // is what the view is told about and can follow; an unordered list is
        // not. See MOLE-394.
        const int landed = moveIntoPlace(row);
        const QModelIndex changed = index(landed, 0);
        emit dataChanged(changed, changed);
    }

    appendEntries(fresh);
}

int FileListModel::moveIntoPlace(int row)
{
    if (row < 0 || row >= m_visible.size())
        return row;

    const int offset = m_visible.at(row);
    const auto order = [this](int a, int b) { return lessThan(m_all.at(a), m_all.at(b)); };

    // Where it belongs among the rows that are not it. Walked rather than
    // bisected, because this row is the one element the list is not sorted by --
    // which is the whole reason this function exists. Stable: it stops only at a
    // row it sorts strictly before, so an equal key keeps it after the rows
    // already on screen, the way appendEntries() places one.
    qsizetype at = 0;
    for (qsizetype i = 0; i < m_visible.size(); ++i) {
        if (i == row)
            continue;
        if (order(offset, m_visible.at(i)))
            break;
        ++at;
    }
    if (at == row)
        return row;

    // beginMoveRows() takes the destination in the coordinates *before* the
    // move, so a row going down the list is announced one past where it lands.
    const int destination = static_cast<int>(at > row ? at + 1 : at);
    if (!beginMoveRows(QModelIndex(), row, row, QModelIndex(), destination))
        return row;
    m_visible.removeAt(row);
    m_visible.insert(at, offset);
    endMoveRows();
    return static_cast<int>(at);
}

void FileListModel::removeEntries(const QStringList& uris)
{
    bool any = false;
    for (const QString& uri : uris) {
        const auto known = m_indexed.constFind(uri);
        if (known == m_indexed.constEnd())
            continue;
        const int offset = known->offset;
        m_indexed.erase(known);
        if (offset < 0 || offset >= m_all.size() || m_withdrawn.contains(offset))
            continue;

        m_withdrawn.insert(offset);
        any = true;
        const int row = static_cast<int>(m_visible.indexOf(offset));
        if (row < 0)
            continue;
        beginRemoveRows(QModelIndex(), row, row);
        m_visible.removeAt(row);
        endRemoveRows();
    }

    if (any)
        emit countChanged();
}

void FileListModel::setContentMatch(const QString& uri, const ContentMatch& match)
{
    // Recorded even when the row is not visible: a filter can be hiding it, and
    // clearing the filter should not lose a reason already paid for.
    m_matches.insert(uri, match);

    const int row = rowOfUri(uri);
    if (row < 0)
        return;
    const QModelIndex changed = index(row, 0);
    emit dataChanged(
        changed, changed, { MatchLineRole, MatchLineNumberRole, MatchColumnRole, MatchLengthRole });
}

void FileListModel::markFromIndex(const QStringList& uris, const QDateTime& scannedAt)
{
    if (uris.isEmpty() || m_all.isEmpty())
        return;

    // One pass over the rows rather than a lookup per uri: this is called once
    // per volume that contributed, which is a handful of times, and the rows
    // have no uri map of their own to spend memory on.
    const QSet<QString> wanted(uris.cbegin(), uris.cend());
    bool any = false;
    for (int offset = 0; offset < m_all.size(); ++offset) {
        const QString uri = m_all.at(offset).uri.toString();
        if (!wanted.contains(uri))
            continue;
        m_indexed.insert(uri, IndexedRow { offset, scannedAt });
        any = true;
    }

    if (any && !m_visible.isEmpty()) {
        emit dataChanged(index(0, 0), index(static_cast<int>(m_visible.size()) - 1, 0),
            { ProvenanceRole, IndexedAtRole, IndexedAtTextRole });
    }
}

void FileListModel::clear()
{
    if (m_all.isEmpty())
        return;
    beginResetModel();
    m_all.clear();
    m_visible.clear();
    m_selected.clear();
    const bool hadRanking = !m_ranking.isEmpty();
    m_ranking.clear();
    m_rankingInUse = false;
    // A new answer matches in its own ways, and starts with every one shown.
    const bool hadFacets = !m_sources.isEmpty() || m_hiddenSources != 0 || !m_shownKinds.isEmpty()
        || m_modifiedWithinDays != 0 || m_minSizeShown != 0;
    m_sources.clear();
    m_hiddenSources = 0;
    m_shownKinds.clear();
    m_modifiedWithinDays = 0;
    m_modifiedCutoff = 0;
    m_minSizeShown = 0;
    m_kindOf.clear();
    m_measured.clear();
    m_indexed.clear();
    m_matches.clear();
    m_withdrawn.clear();
    endResetModel();
    emit countChanged();
    emit selectionChanged();
    // A header offering Relevance has to hear that there is none any more.
    if (hadRanking)
        emit sortChanged();
    if (hadFacets)
        facetsMoved();
}

void FileListModel::setShowHidden(bool show)
{
    if (m_showHidden == show)
        return;
    m_showHidden = show;
    beginResetModel();
    rebuildVisible();
    endResetModel();
    emit showHiddenChanged();
    emit countChanged();
}

void FileListModel::setFilterText(const QString& text)
{
    if (m_filterText == text)
        return;
    m_filterText = text;
    // Folded with Qt rather than SQLite's ASCII-only rules, so "Łódź" matches
    // "łódź" here exactly as it does in the index.
    m_filterFolded = text.toLower();

    beginResetModel();
    rebuildVisible();
    endResetModel();

    emit filterChanged();
    emit countChanged();
    emit selectionChanged();
}

bool FileListModel::passesFilters(const FileEntry& entry) const
{
    if (entry.isHidden && !m_showHidden)
        return false;
    if (!m_filterFolded.isEmpty() && !entry.name.toLower().contains(m_filterFolded))
        return false;
    if (m_hiddenSources != 0) {
        const int sources = m_sources.value(entry.uri.toString());
        if (sources != 0 && (sources & ~m_hiddenSources) == 0)
            return false;
    }
    if (!m_shownKinds.isEmpty() && !m_shownKinds.contains(kindOf(entry)))
        return false;
    if (m_modifiedWithinDays > 0 && (!entry.modified.isValid() || entry.modified.toSecsSinceEpoch() < m_modifiedCutoff))
        return false;
    if (m_minSizeShown > 0 && (entry.isDir || entry.size < m_minSizeShown))
        return false;
    return true;
}

QString FileListModel::kindOf(const FileEntry& entry) const
{
    if (entry.isDir)
        return QStringLiteral("folder");
    const QString uri = entry.uri.toString();
    const auto known = m_kindOf.constFind(uri);
    if (known != m_kindOf.constEnd())
        return *known;
    static const QMimeDatabase mimes;
    QString kind = classOfMimeType(mimes.mimeTypeForFile(entry.name, QMimeDatabase::MatchExtension).name());
    if (kind.isEmpty())
        kind = QStringLiteral("other");
    m_kindOf.insert(uri, kind);
    return kind;
}

qint64 FileListModel::cutoffFor(int days)
{
    const QDateTime now = QDateTime::currentDateTime();
    if (days <= 1)
        return QDateTime(now.date(), QTime(0, 0)).toSecsSinceEpoch();
    return now.addDays(-days).toSecsSinceEpoch();
}

void FileListModel::refilter()
{
    beginResetModel();
    rebuildVisible();
    endResetModel();
    emit countChanged();
    facetsMoved();
}

void FileListModel::setShownKinds(const QStringList& kinds)
{
    if (m_shownKinds == kinds)
        return;
    m_shownKinds = kinds;
    refilter();
}

void FileListModel::setModifiedWithinDays(int days)
{
    days = std::max(0, days);
    if (m_modifiedWithinDays == days)
        return;
    m_modifiedWithinDays = days;
    m_modifiedCutoff = days > 0 ? cutoffFor(days) : 0;
    refilter();
}

void FileListModel::setMinSizeShown(qint64 bytes)
{
    bytes = std::max<qint64>(0, bytes);
    if (m_minSizeShown == bytes)
        return;
    m_minSizeShown = bytes;
    refilter();
}

void FileListModel::clearFacets()
{
    if (m_shownKinds.isEmpty() && m_modifiedWithinDays == 0 && m_minSizeShown == 0 && m_hiddenSources == 0)
        return;
    m_shownKinds.clear();
    m_modifiedWithinDays = 0;
    m_modifiedCutoff = 0;
    m_minSizeShown = 0;
    m_hiddenSources = 0;
    refilter();
}

QStringList FileListModel::kindsPresent() const
{
    QSet<QString> seen;
    for (qsizetype offset = 0; offset < m_all.size(); ++offset) {
        if (!m_withdrawn.contains(static_cast<int>(offset)))
            seen.insert(kindOf(m_all.at(offset)));
    }
    QStringList ordered;
    for (const QString& kind : knownTypeClasses() + QStringList { QStringLiteral("folder"), QStringLiteral("other") }) {
        if (seen.contains(kind) && !ordered.contains(kind))
            ordered.append(kind);
    }
    return ordered;
}

int FileListModel::kindCount(const QString& kind) const
{
    int count = 0;
    for (qsizetype offset = 0; offset < m_all.size(); ++offset) {
        if (!m_withdrawn.contains(static_cast<int>(offset)) && kindOf(m_all.at(offset)) == kind)
            ++count;
    }
    return count;
}

int FileListModel::modifiedCount(int days) const
{
    const qint64 cutoff = cutoffFor(days);
    int count = 0;
    for (qsizetype offset = 0; offset < m_all.size(); ++offset) {
        const FileEntry& entry = m_all.at(offset);
        if (!m_withdrawn.contains(static_cast<int>(offset)) && entry.modified.isValid()
            && entry.modified.toSecsSinceEpoch() >= cutoff)
            ++count;
    }
    return count;
}

int FileListModel::sizeCount(qint64 bytes) const
{
    int count = 0;
    for (qsizetype offset = 0; offset < m_all.size(); ++offset) {
        const FileEntry& entry = m_all.at(offset);
        if (!m_withdrawn.contains(static_cast<int>(offset)) && !entry.isDir && entry.size >= bytes)
            ++count;
    }
    return count;
}

void FileListModel::facetsMoved()
{
    ++m_facetRevision;
    emit facetsChanged();
}

void FileListModel::addMatchSources(const QHash<QString, int>& sourcesOfUri)
{
    if (sourcesOfUri.isEmpty())
        return;
    for (auto it = sourcesOfUri.cbegin(); it != sourcesOfUri.cend(); ++it)
        m_sources[it.key()] |= it.value();
    // A row whose ways of matching are all switched off has to go, and the
    // rows were added before anybody knew how they matched -- and one that now
    // matches a way that is shown comes back.
    //
    // Row by row rather than a reset. This runs after every batch a walk adds,
    // and a reset puts the view back at its first row: with a chip off, somebody
    // reading a long answer while the walk went on was thrown back to the top
    // each time. See MOLE-499.
    if (m_hiddenSources != 0) {
        for (qsizetype row = m_visible.size() - 1; row >= 0;) {
            if (passesFilters(m_all.at(m_visible.at(row)))) {
                --row;
                continue;
            }
            // A run of rows going together is one removal.
            qsizetype first = row;
            while (first > 0 && !passesFilters(m_all.at(m_visible.at(first - 1))))
                --first;
            beginRemoveRows(QModelIndex(), static_cast<int>(first), static_cast<int>(row));
            m_visible.remove(first, row - first + 1);
            endRemoveRows();
            row = first - 1;
        }
        const QSet<int> shown(m_visible.cbegin(), m_visible.cend());
        QList<int> back;
        for (qsizetype offset = 0; offset < m_all.size(); ++offset) {
            const int at = static_cast<int>(offset);
            if (!shown.contains(at) && !m_withdrawn.contains(at) && passesFilters(m_all.at(offset)))
                back.append(at);
        }
        insertIntoVisible(std::move(back));
        emit countChanged();
    } else if (!m_visible.isEmpty()) {
        emit dataChanged(index(0, 0), index(static_cast<int>(m_visible.size()) - 1, 0), { MatchSourcesRole });
    }
    facetsMoved();
}

void FileListModel::setHiddenSources(int sources)
{
    if (m_hiddenSources == sources)
        return;
    m_hiddenSources = sources;
    beginResetModel();
    rebuildVisible();
    endResetModel();
    emit countChanged();
    facetsMoved();
}

int FileListModel::sourceCount(int source) const
{
    int count = 0;
    for (qsizetype offset = 0; offset < m_all.size(); ++offset) {
        if (m_withdrawn.contains(static_cast<int>(offset)))
            continue;
        if (m_sources.value(m_all.at(offset).uri.toString()) & source)
            ++count;
    }
    return count;
}

void FileListModel::setRanking(QHash<QString, int> rankOfUri)
{
    if (m_ranking == rankOfUri && m_rankingInUse)
        return;
    m_ranking = std::move(rankOfUri);
    m_rankingInUse = true;
    beginResetModel();
    rebuildVisible();
    endResetModel();
    emit sortChanged();
}

void FileListModel::setSortKey(SortKey key)
{
    // Choosing a column is choosing an order, so a ranking steps aside even when
    // the column is the one already set.
    if (m_sortKey == key && !isRanked())
        return;
    m_rankingInUse = false;
    m_sortKey = key;
    beginResetModel();
    rebuildVisible();
    endResetModel();
    emit sortChanged();
}

void FileListModel::setSortDescending(bool descending)
{
    if (m_sortDescending == descending && !isRanked())
        return;
    m_rankingInUse = false;
    m_sortDescending = descending;
    beginResetModel();
    rebuildVisible();
    endResetModel();
    emit sortChanged();
}

namespace {

struct ColumnName
{
    FileListModel::SortKey key;
    QLatin1StringView name;
    /// Which way a column starts. Names read A to Z; a size or a date is
    /// looked at for the biggest or the newest.
    bool startsDescending;
};

constexpr ColumnName kColumns[] = {
    { FileListModel::SortKey::Name, QLatin1StringView("name"), false },
    { FileListModel::SortKey::Size, QLatin1StringView("size"), true },
    { FileListModel::SortKey::Modified, QLatin1StringView("modified"), true },
    { FileListModel::SortKey::Type, QLatin1StringView("type"), false },
};

} // namespace

QString FileListModel::sortColumn() const
{
    if (isRanked())
        return QStringLiteral("relevance");
    for (const ColumnName& column : kColumns) {
        if (column.key == m_sortKey)
            return column.name;
    }
    return {};
}

void FileListModel::sortByColumn(const QString& column)
{
    if (column == QLatin1StringView("relevance")) {
        if (m_ranking.isEmpty() || m_rankingInUse)
            return;
        m_rankingInUse = true;
        beginResetModel();
        rebuildVisible();
        endResetModel();
        emit sortChanged();
        return;
    }
    for (const ColumnName& named : kColumns) {
        if (named.name != column)
            continue;
        const bool turnRound = named.key == m_sortKey && !isRanked();
        m_rankingInUse = false;
        m_sortKey = named.key;
        m_sortDescending = turnRound ? !m_sortDescending : named.startsDescending;
        beginResetModel();
        rebuildVisible();
        endResetModel();
        emit sortChanged();
        return;
    }
}

bool FileListModel::lessThan(const FileEntry& a, const FileEntry& b) const
{
    // Directories always lead, regardless of sort direction. Flipping that
    // scatters folders through the list and nobody wants it.
    if (a.isDir != b.isDir)
        return a.isDir;

    if (isRanked()) {
        const int ra = m_ranking.value(a.uri.toString(), INT_MAX);
        const int rb = m_ranking.value(b.uri.toString(), INT_MAX);
        if (ra != rb)
            return ra < rb;
    }

    int comparison = 0;
    switch (m_sortKey) {
    case SortKey::Size:
        comparison = a.size < b.size ? -1 : (a.size > b.size ? 1 : 0);
        break;
    case SortKey::Modified:
        comparison = a.modified < b.modified ? -1 : (a.modified > b.modified ? 1 : 0);
        break;
    case SortKey::Type:
        comparison = nameCollator().compare(a.uri.suffix(), b.uri.suffix());
        break;
    case SortKey::Name:
        break;
    }

    if (comparison == 0)
        comparison = nameCollator().compare(a.name, b.name);

    return m_sortDescending ? comparison > 0 : comparison < 0;
}

void FileListModel::setAnnotations(QHash<QString, int> annotations)
{
    if (m_annotations == annotations)
        return;
    m_annotations = std::move(annotations);
    if (rowCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, 0),
            { HasReportRole, HasAlertRole, AlertTriggeredRole, GitStateRole, GitMarkRole,
                HasDriveActionRole });
    }
}

void FileListModel::rebuildVisible()
{
    m_visible.clear();
    m_visible.reserve(m_all.size());
    for (qsizetype row = 0; row < m_all.size(); ++row) {
        const FileEntry& entry = m_all.at(row);
        if (!passesFilters(entry))
            continue;
        if (m_withdrawn.contains(static_cast<int>(row)))
            continue;
        m_visible.append(static_cast<int>(row));
    }

    std::stable_sort(m_visible.begin(), m_visible.end(),
        [this](int a, int b) { return lessThan(m_all.at(a), m_all.at(b)); });
}

int FileListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_visible.size());
}

QVariant FileListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return {};

    const FileEntry& entry = entryAt(index.row());
    switch (role) {
    case NameRole:
    case Qt::DisplayRole:
        return entry.name;
    case UriRole:
        return entry.uri.toString();
    case ParentUriRole:
        return entry.uri.parent().toString();
    case ProvenanceRole:
        return m_indexed.contains(entry.uri.toString()) ? FromIndex : SeenNow;
    case IndexedAtRole:
        return m_indexed.value(entry.uri.toString()).scannedAt;
    case IndexedAtTextRole:
        return dateTimeInWords(m_indexed.value(entry.uri.toString()).scannedAt);
    case MatchLineRole:
        return m_matches.value(entry.uri.toString()).line;
    case MatchLineNumberRole:
        return m_matches.value(entry.uri.toString()).lineNumber;
    case MatchColumnRole:
        return m_matches.value(entry.uri.toString()).column;
    case MatchLengthRole:
        return m_matches.value(entry.uri.toString()).length;
    case MatchSourcesRole:
        return m_sources.value(entry.uri.toString());
    case ContainerNameRole: {
        // An archive addresses itself in the authority of its members' uris. A
        // result whose path is a uri nobody recognises is a puzzle rather than
        // an answer, so the row says which file it came out of.
        if (entry.uri.authority().isEmpty() || entry.uri.scheme() == QLatin1String("file"))
            return QString();
        const QString host = localPathFromAuthority(entry.uri.authority());
        return host.contains(QLatin1Char('/')) ? host.section(QLatin1Char('/'), -1) : QString();
    }
    case IsDirRole:
        return entry.isDir;
    case IsHiddenRole:
        return entry.isHidden;
    case SizeRole:
        // A measured folder sorts by what is inside it, which is the only number
        // anyone means when they sort a listing by size.
        if (entry.isDir) {
            const qint64 measured = measuredSize(entry.uri.toString());
            return measured >= 0 ? measured : entry.size;
        }
        return entry.size;
    case SizeTextRole: {
        if (!entry.isDir)
            return sizeInWords(entry.size);
        const qint64 measured = measuredSize(entry.uri.toString());
        return measured >= 0 ? sizeInWords(measured) : QString();
    }
    case ModifiedRole:
        return entry.modified;
    case ModifiedTextRole:
        return dateTimeInWords(entry.modified);
    case SuffixRole:
        return entry.uri.suffix();
    case IconTextRole:
        return iconFor(entry);
    case HasReportRole:
        return (annotationFor(entry.uri.toString()) & ReportPresent) != 0;
    case HasAlertRole:
        return (annotationFor(entry.uri.toString()) & AlertPresent) != 0;
    case AlertTriggeredRole:
        return (annotationFor(entry.uri.toString()) & AlertTriggered) != 0;
    case GitStateRole:
        return annotationFor(entry.uri.toString()) >> GitStateShift;
    case HasDriveActionRole:
        return (annotationFor(entry.uri.toString()) & DriveActionPresent) != 0;
    case GitMarkRole:
        return repositoryStateMark(annotationFor(entry.uri.toString()) >> GitStateShift);
    case SelectedRole:
        return m_selected.contains(entry.uri.toString());
    case IsLinkRole:
        return entry.isSymlink;
    case IsBrokenLinkRole:
        return entry.isSymlink && entry.special == SpecialKind::DanglingLink;
    default:
        return {};
    }
}

QHash<int, QByteArray> FileListModel::roleNames() const
{
    return {
        { NameRole, "name" },
        { UriRole, "uri" },
        { ParentUriRole, "parentUri" },
        { IsDirRole, "isDir" },
        { IsHiddenRole, "isHidden" },
        { SizeRole, "size" },
        { SizeTextRole, "sizeText" },
        { ModifiedRole, "modified" },
        { ModifiedTextRole, "modifiedText" },
        { SuffixRole, "suffix" },
        { IconTextRole, "iconText" },
        { SelectedRole, "selected" },
        { HasReportRole, "hasReport" },
        { HasAlertRole, "hasAlert" },
        { AlertTriggeredRole, "alertTriggered" },
        { GitStateRole, "gitState" },
        { GitMarkRole, "gitMark" },
        { HasDriveActionRole, "hasDriveAction" },
        { ProvenanceRole, "provenance" },
        { IndexedAtRole, "indexedAt" },
        { IndexedAtTextRole, "indexedAtText" },
        { MatchLineRole, "matchLine" },
        { MatchLineNumberRole, "matchLineNumber" },
        { MatchColumnRole, "matchColumn" },
        { MatchLengthRole, "matchLength" },
        { ContainerNameRole, "containerName" },
        { IsLinkRole, "isLink" },
        { IsBrokenLinkRole, "isBrokenLink" },
        { MatchSourcesRole, "matchSources" },
    };
}

QString FileListModel::uriAt(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return {};
    return entryAt(row).uri.toString();
}

QString FileListModel::nameAt(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return {};
    return entryAt(row).name;
}

QString FileListModel::thumbnailUrl(int row, int size) const
{
    if (row < 0 || row >= m_visible.size() || size <= 0)
        return {};
    const FileEntry& entry = entryAt(row);
    // A folder has no picture of its own, and asking for one would put a request
    // in the queue for every folder in a tree.
    if (entry.isDir || !entry.uri.isValid())
        return {};
    // The size goes too, as a hint: a thumbnailer deciding whether a file on a
    // drive where reading is downloading is worth fetching should not have to
    // stat() it per tile when the listing already knows.
    return ThumbnailKey::urlFor(
        entry.uri, size, entry.modified.isValid() ? entry.modified.toSecsSinceEpoch() : 0, entry.size);
}

int FileListModel::rowOfUri(const QString& uri) const
{
    for (int row = 0; row < m_visible.size(); ++row) {
        if (entryAt(row).uri.toString() == uri)
            return row;
    }
    return -1;
}

void FileListModel::setMeasuredSize(const QString& uri, qint64 bytes)
{
    // Recorded even when the row is not visible: a filter can be hiding it, and
    // clearing the filter should not lose a measurement already paid for.
    m_measured.insert(uri, bytes);

    const int row = rowOfUri(uri);
    if (row < 0)
        return;
    const QModelIndex changed = index(row, 0);
    emit dataChanged(changed, changed, { SizeRole, SizeTextRole });
}

qint64 FileListModel::measuredSize(const QString& uri) const
{
    return m_measured.value(uri, -1);
}

QStringList FileListModel::folderUris() const
{
    QStringList out;
    for (int row = 0; row < m_visible.size(); ++row) {
        const FileEntry& entry = entryAt(row);
        if (entry.isDir)
            out.append(entry.uri.toString());
    }
    return out;
}

void FileListModel::pruneSelection()
{
    if (m_selected.isEmpty())
        return;

    QSet<QString> present;
    present.reserve(m_all.size());
    for (const FileEntry& entry : std::as_const(m_all))
        present.insert(entry.uri.toString());

    m_selected.intersect(present);
}

bool FileListModel::isSelected(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return false;
    return m_selected.contains(entryAt(row).uri.toString());
}

void FileListModel::setSelected(int row, bool selected)
{
    if (row < 0 || row >= m_visible.size())
        return;

    const QString uri = entryAt(row).uri.toString();
    const bool changed = selected ? !m_selected.contains(uri) : m_selected.remove(uri);
    if (selected)
        m_selected.insert(uri);
    if (!changed)
        return;

    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, { SelectedRole });
    emit selectionChanged();
}

void FileListModel::toggleSelected(int row)
{
    setSelected(row, !isSelected(row));
}

void FileListModel::selectAll()
{
    if (m_visible.isEmpty())
        return;
    for (int row = 0; row < m_visible.size(); ++row)
        m_selected.insert(entryAt(row).uri.toString());

    emit dataChanged(index(0, 0), index(static_cast<int>(m_visible.size()) - 1, 0), { SelectedRole });
    emit selectionChanged();
}

void FileListModel::clearSelection()
{
    if (m_selected.isEmpty())
        return;
    m_selected.clear();

    if (!m_visible.isEmpty())
        emit dataChanged(index(0, 0), index(static_cast<int>(m_visible.size()) - 1, 0), { SelectedRole });
    emit selectionChanged();
}

void FileListModel::invertSelection()
{
    if (m_visible.isEmpty())
        return;
    for (int row = 0; row < m_visible.size(); ++row) {
        const QString uri = entryAt(row).uri.toString();
        if (!m_selected.remove(uri))
            m_selected.insert(uri);
    }

    emit dataChanged(index(0, 0), index(static_cast<int>(m_visible.size()) - 1, 0), { SelectedRole });
    emit selectionChanged();
}

QStringList FileListModel::selectedUris() const
{
    QStringList out;
    for (int row = 0; row < m_visible.size(); ++row) {
        const QString uri = entryAt(row).uri.toString();
        if (m_selected.contains(uri))
            out.append(uri);
    }
    return out;
}

QList<VfsUri> FileListModel::targets(int fallbackRow) const
{
    QList<VfsUri> out;
    for (const FileEntry& entry : targetEntries(fallbackRow))
        out.append(entry.uri);
    return out;
}

FileEntryList FileListModel::targetEntries(int fallbackRow) const
{
    FileEntryList out;
    for (int row = 0; row < m_visible.size(); ++row) {
        const FileEntry& entry = entryAt(row);
        if (m_selected.contains(entry.uri.toString()))
            out.append(entry);
    }

    // Nothing ticked means "act on whatever the cursor is on", which is what
    // every commander-style manager does.
    if (out.isEmpty() && fallbackRow >= 0 && fallbackRow < m_visible.size())
        out.append(entryAt(fallbackRow));

    return out;
}

bool FileListModel::isDirAt(int row) const
{
    if (row < 0 || row >= m_visible.size())
        return false;
    return entryAt(row).isDir;
}

qint64 FileListModel::totalSize() const
{
    qint64 total = 0;
    for (int row = 0; row < m_visible.size(); ++row) {
        const FileEntry& entry = entryAt(row);
        if (!entry.isDir)
            total += entry.size;
    }
    return total;
}

} // namespace mole
