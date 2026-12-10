#include "SentencePiece.h"

#include <QStringList>

#include <cstring>

namespace mole::vision {
namespace {

    /// A protobuf reader for the one message this needs. Every field is read --
    /// a varint's value kept, a length-delimited field's bytes kept, a fixed
    /// width's bytes kept -- so nothing is skipped by guessing its size.
    class Wire
    {
    public:
        explicit Wire(QByteArrayView data)
            : m_at(reinterpret_cast<const quint8*>(data.data()))
            , m_end(m_at + data.size())
        {
        }

        bool atEnd() const { return m_at >= m_end; }

        struct Field
        {
            quint32 number = 0;
            int wire = 0;
            quint64 varint = 0;
            QByteArrayView bytes;
        };

        bool next(Field* field)
        {
            quint64 key = 0;
            if (!varint(&key))
                return false;
            field->number = quint32(key >> 3);
            field->wire = int(key & 7);
            field->varint = 0;
            field->bytes = {};
            switch (field->wire) {
            case 0:
                return varint(&field->varint);
            case 1:
                return take(8, &field->bytes);
            case 2: {
                quint64 length = 0;
                return varint(&length) && take(length, &field->bytes);
            }
            case 5:
                return take(4, &field->bytes);
            default:
                return false;
            }
        }

    private:
        bool varint(quint64* value)
        {
            *value = 0;
            for (int shift = 0; shift < 64; shift += 7) {
                if (m_at >= m_end)
                    return false;
                const quint8 byte = *m_at++;
                *value |= quint64(byte & 0x7f) << shift;
                if (!(byte & 0x80))
                    return true;
            }
            return false;
        }

        bool take(quint64 length, QByteArrayView* bytes)
        {
            if (quint64(m_end - m_at) < length)
                return false;
            *bytes = QByteArrayView(m_at, qsizetype(length));
            m_at += length;
            return true;
        }

        const quint8* m_at;
        const quint8* m_end;
    };

    QString bytePiece(quint8 byte)
    {
        return QStringLiteral("<0x%1>").arg(QString::number(byte, 16).toUpper().rightJustified(2, QLatin1Char('0')));
    }

} // namespace

bool SentencePiece::load(const QByteArray& model, QString* errorOut)
{
    const auto failWith = [errorOut](const QString& why) {
        if (errorOut)
            *errorOut = why;
        return false;
    };

    m_pieces.clear();
    m_ids.clear();
    m_scores.clear();

    // ModelProto: field 1 repeats SentencePiece { 1: piece, 2: score, 3: type }.
    // The trainer and normaliser specs are other fields, and nothing here reads
    // them: what they say for this model is written into encode().
    Wire wire(model);
    Wire::Field field;
    while (!wire.atEnd()) {
        if (!wire.next(&field))
            return failWith(QStringLiteral("tokenizer.model is not a SentencePiece model"));
        if (field.number != 1 || field.wire != 2)
            continue;
        Piece piece;
        Wire inner(field.bytes);
        Wire::Field part;
        while (!inner.atEnd()) {
            if (!inner.next(&part))
                return failWith(QStringLiteral("tokenizer.model has a piece that cannot be read"));
            if (part.number == 1 && part.wire == 2) {
                piece.text = QString::fromUtf8(part.bytes);
            } else if (part.number == 2 && part.wire == 5) {
                float score = 0;
                std::memcpy(&score, part.bytes.data(), 4); // protobuf is little-endian
                piece.score = score;
            } else if (part.number == 3 && part.wire == 0) {
                piece.type = Type(int(part.varint));
            }
        }
        m_pieces.append(piece);
    }
    if (m_pieces.isEmpty())
        return failWith(QStringLiteral("tokenizer.model is not a SentencePiece model"));

    for (int id = 0; id < m_pieces.size(); ++id) {
        const Piece& piece = m_pieces.at(id);
        if (!m_ids.contains(piece.text))
            m_ids.insert(piece.text, id);
        if ((piece.type == Type::Normal || piece.type == Type::UserDefined) && !m_scores.contains(piece.text))
            m_scores.insert(piece.text, piece.score);
    }
    m_eos = m_ids.value(QStringLiteral("<eos>"), -1);
    m_pad = m_ids.value(QStringLiteral("<pad>"), -1);
    if (m_eos < 0 || m_pad < 0)
        return failWith(QStringLiteral("tokenizer.model has no <eos> or no <pad>"));
    return true;
}

QList<qint64> SentencePiece::encode(const QString& text, int length) const
{
    QList<qint64> ids;
    if (length <= 0 || m_pieces.isEmpty())
        return ids;

    // Lowercased, because SigLIP 2 was trained on lowercased text; spaces as the
    // SentencePiece meta-space; no prefix added.
    QString normalised = text.toLower();
    normalised.replace(QLatin1Char(' '), QChar(0x2581));

    // Code points, each a symbol. One that is not a mergeable piece becomes the
    // byte pieces of its UTF-8, which is what byte fallback means.
    QStringList symbols;
    for (const char32_t codePoint : normalised.toUcs4()) {
        const QString one = QString::fromUcs4(&codePoint, 1);
        if (m_scores.contains(one)) {
            symbols.append(one);
            continue;
        }
        for (const char byte : one.toUtf8())
            symbols.append(bytePiece(quint8(byte)));
    }

    // Merge the adjacent pair whose concatenation is the highest-scoring piece;
    // on a tie the leftmost. Quadratic, and a description is a few dozen symbols.
    while (symbols.size() > 1) {
        int where = -1;
        float best = 0;
        for (int i = 0; i + 1 < symbols.size(); ++i) {
            const auto found = m_scores.constFind(symbols.at(i) + symbols.at(i + 1));
            if (found != m_scores.constEnd() && (where < 0 || *found > best)) {
                best = *found;
                where = i;
            }
        }
        if (where < 0)
            break;
        symbols[where] += symbols.at(where + 1);
        symbols.removeAt(where + 1);
    }

    const int unknown = m_ids.value(QStringLiteral("<unk>"), 0);
    for (const QString& symbol : std::as_const(symbols)) {
        if (ids.size() >= length - 1)
            break;
        ids.append(m_ids.value(symbol, unknown));
    }
    ids.append(m_eos);
    while (ids.size() < length)
        ids.append(m_pad);
    return ids;
}

} // namespace mole::vision
