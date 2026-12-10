#include "core/search/TextQuery.h"

#include <QStringList>

namespace mole {
namespace {

    /// A string FTS5 reads literally: wrapped in double quotes, with any double
    /// quote inside doubled.
    QString quoted(const QString& text)
    {
        QString escaped = text;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QLatin1Char('"') + escaped + QLatin1Char('"');
    }

    /// The letters, digits and marks of a text: what the tokenizer indexes.
    QString core(const QString& word)
    {
        QString out;
        for (const QChar c : word) {
            if (c.isLetterOrNumber() || c.isMark())
                out += c;
        }
        return out;
    }

    QString prefixOf(const QString& word)
    {
        const QString letters = core(word);
        if (letters.isEmpty())
            return {};
        const QList<uint> points = letters.toUcs4();
        // Six or more: the stem without its last two letters, which is where a
        // Polish ending lives -- prezentacja, prezentacji, prezentację.
        const qsizetype keep = points.size() >= 6 ? points.size() - 2 : points.size();
        const QString stem = QString::fromUcs4(reinterpret_cast<const char32_t*>(points.constData()), keep);
        return quoted(stem) + QLatin1Char('*');
    }

} // namespace

QString fullTextExpression(const QString& value)
{
    QStringList terms;
    QString word;
    const auto endWord = [&] {
        const QString prefix = prefixOf(word);
        if (!prefix.isEmpty())
            terms.append(prefix);
        word.clear();
    };

    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar c = value.at(i);
        if (c == QLatin1Char('"')) {
            endWord();
            // A phrase, to the closing quote or the end of what was typed.
            const qsizetype close = value.indexOf(QLatin1Char('"'), i + 1);
            const QString phrase = value.mid(i + 1, close < 0 ? -1 : close - i - 1).simplified();
            if (!core(phrase).isEmpty())
                terms.append(quoted(phrase));
            i = close < 0 ? value.size() : close;
            continue;
        }
        // Split where the table's tokenizer splits -- at anything that is not a
        // letter, a digit or a mark -- so "co-op" is two words, as it is in the
        // index, and a `*` or a `(` typed by somebody separates rather than
        // operates.
        if (!(c.isLetterOrNumber() || c.isMark())) {
            endWord();
            continue;
        }
        word += c;
    }
    endWord();
    // ANDed: every word has to be somewhere in the transcript.
    return terms.join(QStringLiteral(" AND "));
}

} // namespace mole
