#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

/// The SigLIP 2 tokenizer, in tree: SentencePiece BPE read from `tokenizer.model`
/// alone, with no tokenizer library and no `tokenizer.json`. The algorithm is
/// ADR-0108's, and scripts/vision/check_gemma_tokenizer.py holds the same one
/// against Hugging Face's `tokenizers`.
namespace mole::vision {

class SentencePiece
{
public:
    /// Reads the pieces out of a `tokenizer.model` protobuf. False with a reason
    /// when it is not one, or lacks `<eos>` and `<pad>`.
    bool load(const QByteArray& model, QString* errorOut);

    /// `text` as `length` ids: lowercased, spaces as U+2581, merged by score,
    /// at most length - 1 of them, then `<eos>`, then `<pad>` to the length.
    QList<qint64> encode(const QString& text, int length) const;

    int size() const { return int(m_pieces.size()); }

private:
    enum class Type
    {
        Normal = 1,
        Unknown = 2,
        Control = 3,
        UserDefined = 4,
        Unused = 5,
        Byte = 6,
    };
    struct Piece
    {
        QString text;
        float score = 0;
        Type type = Type::Normal;
    };

    QList<Piece> m_pieces;
    /// Every piece by its text, the first id when two share one.
    QHash<QString, int> m_ids;
    /// The pieces merging may produce -- normal and user-defined -- and their
    /// scores.
    QHash<QString, float> m_scores;
    int m_eos = -1;
    int m_pad = -1;
};

} // namespace mole::vision
