#pragma once

#include <functional>

#include "core/index/IndexDatabase.h"
#include "core/tasks/Task.h"
#include "core/vfs/FileEntry.h"

namespace mole {

/// Runs an index query off the UI thread.
///
/// Even a local SQLite scan can take long enough to drop frames once the
/// catalogue holds millions of rows, and the rule is that the UI thread never
/// waits on storage -- index included.
class IndexSearchTask final : public Task
{
    Q_OBJECT

public:
    /// `index` is borrowed and must outlive the task.
    IndexSearchTask(IndexDatabase* index, SearchQuery query, QObject* parent = nullptr);

    /// How to read a page of a hit, for the criteria a row cannot answer.
    ///
    /// A row records a name, a size and a date; what a file *is* comes from
    /// what is in it. Without this such a criterion matches nothing, which is
    /// the honest answer for a source that cannot look.
    void setSearchIo(SearchIo io);

    /// Turns a description into a unit vector in the space of the model that
    /// described the images: true with the vector, or false with a reason.
    using TextEmbedder = std::function<bool(const QString& text, QList<float>* vector, QString* errorOut)>;
    /// For `shows:`: how to embed the description, which model revision that is,
    /// and the model's threshold. Called on the task's own thread, once per run.
    /// Without it a query asking `shows:` fails with the reason. See MOLE-481.
    ///
    /// For plain words it is optional: given, the same words are also compared
    /// with the images' vectors and the closest are added after every other row,
    /// marked MatchedLooksLike; not given, plain words ask names, transcripts and
    /// facts only. See MOLE-493.
    void setImageLike(TextEmbedder embed, QString revision, float threshold);

    /// How many images plain words add by what they show, at most. Fewer than
    /// `shows:` keeps, because here they follow answers that matched the words
    /// themselves and are offered rather than asked for.
    static constexpr int kLooksLikeKeep = 100;

    /// For `shows:`, after a run: vectors read, and of those, ones made by
    /// another model and skipped.
    qint64 vectorsRead() const { return m_vectorsRead; }
    qint64 otherRevision() const { return m_otherRevision; }

    int hitCount() const { return m_hitCount; }
    /// Whether the query came back with as many rows as it was allowed.
    ///
    /// The database sorts by name and stops at the limit, and everything the SQL
    /// could not state is applied to those rows afterwards -- so a full answer
    /// means the volume has more to say and this list is a slice of it. The live
    /// search has always reported its own cap; this one said "%1 matches from the
    /// index" with nothing to distinguish a complete answer from a truncated one,
    /// which SearchQuery.h's own promise forbids. See MOLE-371.
    bool truncated() const { return m_truncated; }

signals:
    /// Delivered on the UI thread before finished().
    void resultsReady(const mole::FileEntryList& entries);
    /// For a search asking `text:`, `shows:` or plain words: the rows' uris best
    /// first, each with the words that matched and how alike the image is to the
    /// description (both may be empty), and for plain words where each matched
    /// (MatchSource bits; nought otherwise). Delivered after resultsReady(). See
    /// MOLE-480, MOLE-481 and MOLE-493.
    void rankingReady(const QStringList& uris, const QStringList& snippets, const QList<float>& similarities,
        const QList<int>& sources);

protected:
    void run() override;

private:
    IndexDatabase* m_index = nullptr;
    SearchQuery m_query;
    SearchIo m_io;
    TextEmbedder m_embed;
    QString m_revision;
    float m_threshold = 0;
    qint64 m_vectorsRead = 0;
    qint64 m_otherRevision = 0;
    int m_hitCount = 0;
    bool m_truncated = false;
};

} // namespace mole
