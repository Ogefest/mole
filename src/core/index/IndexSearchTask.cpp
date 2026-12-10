#include "core/index/IndexSearchTask.h"

namespace mole {
namespace {

    /// Names the search after what was typed, when anything was.
    QString titleFor(const SearchQuery& query)
    {
        for (const SearchPredicate& predicate : query.predicates) {
            if (predicate.field == SearchPredicate::Field::Name && !predicate.text.isEmpty())
                return QStringLiteral("Search index for \"%1\"").arg(predicate.text);
        }
        return QStringLiteral("Search the index");
    }

} // namespace

IndexSearchTask::IndexSearchTask(IndexDatabase* index, SearchQuery query, QObject* parent)
    : Task(titleFor(query), parent)
    , m_index(index)
    , m_query(std::move(query))
{
}

void IndexSearchTask::setSearchIo(SearchIo io)
{
    m_io = std::move(io);
}

void IndexSearchTask::setImageLike(TextEmbedder embed, QString revision, float threshold)
{
    m_embed = std::move(embed);
    m_revision = std::move(revision);
    m_threshold = threshold;
}

void IndexSearchTask::run()
{
    if (!m_index) {
        fail(VfsError::make(VfsError::NotSupported, QStringLiteral("No index available")));
        return;
    }

    // The token reaches the reads as well as the loop. A `content:` term over a
    // volume of ten thousand rows is ten thousand file reads, and this had no way
    // at all to notice a cancel: a search whose tab had been closed went on
    // opening files until it ran out of them. ADR-0096 is the same rule one layer
    // down. See MOLE-376.
    m_io.cancelled = [this] { return isCancelRequested(); };

    // `shows:`: the description embedded once, here rather than on the thread
    // that draws, since a model takes tens of milliseconds to answer.
    std::optional<ImageLikeScoring> scoring;
    const SearchPredicate* words = nullptr;
    for (const SearchPredicate& predicate : m_query.predicates) {
        if (predicate.field == SearchPredicate::Field::Anything && !words)
            words = &predicate;
        if (predicate.field != SearchPredicate::Field::ImageLike || scoring)
            continue;
        if (!m_embed) {
            fail(VfsError::make(VfsError::NotSupported,
                QStringLiteral("Searching by what an image shows needs the image-search model")));
            return;
        }
        scoring.emplace();
        QString why;
        if (!m_embed(predicate.text, &scoring->vector, &why) || scoring->vector.isEmpty()) {
            fail(VfsError::make(VfsError::IoError, QStringLiteral("Could not read the description: %1").arg(why)));
            return;
        }
        scoring->revision = m_revision;
        scoring->threshold = m_threshold;
        scoring->cancelled = [this] { return isCancelRequested(); };
    }

    Result<QList<IndexSearchHit>> hits = m_index->search(m_query, scoring ? &*scoring : nullptr);
    if (scoring) {
        m_vectorsRead = scoring->vectorsRead;
        m_otherRevision = scoring->otherRevision;
        if (scoring->wasCancelled)
            return;
    }
    if (!hits.ok()) {
        fail(hits.error());
        return;
    }

    // Index hits become ordinary FileEntry values, so the same list model and
    // the same context menu work whether results came from disk or the index.
    //
    // And everything SQL could not state is applied here, to the entry, by the
    // evaluator the walk uses -- so a criterion the database cannot express
    // narrows the answer rather than being lost on the way out of it.
    const SearchPlan plan = planSearch(m_query, SearchSource::Index);
    QStringList rankedUris;
    QStringList snippets;
    QList<float> similarities;
    QList<int> sources;
    QHash<QString, qsizetype> rankedAt;
    FileEntryList entries;
    entries.reserve(hits.value().size());
    const auto entryOf = [](const IndexSearchHit& hit) {
        FileEntry entry;
        entry.name = hit.name;
        entry.uri = VfsUri::fromString(hit.uri);
        entry.isDir = hit.isDir;
        entry.size = hit.size;
        if (hit.modifiedEpoch > 0)
            entry.modified = QDateTime::fromSecsSinceEpoch(hit.modifiedEpoch);
        return entry;
    };
    for (const IndexSearchHit& hit : hits.value()) {
        // Between hits, because what follows may open the file: a `content:`
        // term over a volume of ten thousand rows is ten thousand reads, and a
        // search whose tab has been closed used to do all of them. See MOLE-376.
        if (isCancelRequested())
            return;
        const FileEntry entry = entryOf(hit);
        if (!plan.matches(entry, m_io))
            continue;
        entries.append(entry);
        if (words || scoring || !hit.snippet.isEmpty() || hit.rank != 0) {
            rankedAt.insert(hit.uri, rankedUris.size());
            rankedUris.append(hit.uri);
            snippets.append(hit.snippet);
            similarities.append(scoring ? hit.similarity : 0.0f);
            sources.append(hit.sources);
        }
    }

    // Plain words, and a model to compare them with: the images that look like
    // the words, after everything that matched them. A row already here gains
    // the mark; a new one is added. Nothing is said when the words cannot be
    // embedded -- plain words asked for names and text, and those are answered.
    if (words && m_embed && !scoring) {
        ImageLikeScoring like;
        QString why;
        if (m_embed(words->text, &like.vector, &why) && !like.vector.isEmpty()) {
            like.revision = m_revision;
            like.threshold = m_threshold;
            like.keep = kLooksLikeKeep;
            like.cancelled = [this] { return isCancelRequested(); };
            SearchQuery looks = m_query;
            looks.predicates.removeIf(
                [](const SearchPredicate& p) { return p.field == SearchPredicate::Field::Anything; });
            looks.add(SearchPredicate::imageLike(words->text));
            const Result<QList<IndexSearchHit>> alike = m_index->search(looks, &like);
            if (like.wasCancelled)
                return;
            m_vectorsRead = like.vectorsRead;
            m_otherRevision = like.otherRevision;
            if (alike.ok()) {
                for (const IndexSearchHit& hit : alike.value()) {
                    const auto known = rankedAt.constFind(hit.uri);
                    if (known != rankedAt.constEnd()) {
                        sources[*known] |= MatchedLooksLike;
                        continue;
                    }
                    const FileEntry entry = entryOf(hit);
                    if (!plan.matches(entry, m_io))
                        continue;
                    entries.append(entry);
                    rankedAt.insert(hit.uri, rankedUris.size());
                    rankedUris.append(hit.uri);
                    snippets.append(QString());
                    similarities.append(hit.similarity);
                    sources.append(MatchedLooksLike);
                }
            }
        } else {
            qWarning("Plain words could not be compared with images: %s", qPrintable(why));
        }
    }
    if (!scoring && !words) {
        // Only text: rows carry a ranking without similarities; keep the old shape.
        similarities.clear();
    }

    // As many rows as the query was allowed means the volume had more to say,
    // whatever the evaluator then rejected: the rows the database chose are the
    // alphabetically first, and the rest were never looked at. Read from the
    // rows and not from the entries, because the criteria applied above are
    // exactly what makes the two counts differ.
    const int allowed = m_query.effectiveLimit();
    m_truncated = scoring ? hits.value().size() >= scoring->keep : hits.value().size() >= allowed;

    m_hitCount = static_cast<int>(entries.size());
    emit resultsReady(entries);
    if (!rankedUris.isEmpty())
        emit rankingReady(rankedUris, snippets, similarities, sources);

    setProgress(100);
    setStatusText(m_truncated
            ? QStringLiteral("Stopped at %1 rows from the index (limit reached)").arg(allowed)
            : QStringLiteral("%1 matches from the index").arg(m_hitCount));
}

} // namespace mole
