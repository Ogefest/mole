#include "OcrText.h"

#include <QList>

namespace mole::vision {

QStringList parseDictionary(const QByteArray& yml, QString* errorOut)
{
    const auto failWith = [errorOut](const QString& why) {
        if (errorOut)
            *errorOut = why;
        return QStringList {};
    };

    QStringList out;
    bool inside = false;
    for (const QByteArray& raw : yml.split('\n')) {
        QString line = QString::fromUtf8(raw);
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        if (!inside) {
            inside = line.trimmed() == QLatin1String("character_dict:");
            continue;
        }
        if (!line.startsWith(QLatin1String("  - ")))
            break;
        QString entry = line.mid(4);
        if (entry.size() >= 2 && entry.startsWith(QLatin1Char('\'')) && entry.endsWith(QLatin1Char('\'')))
            entry = entry.mid(1, entry.size() - 2).replace(QStringLiteral("''"), QStringLiteral("'"));
        if (entry.toUcs4().size() != 1)
            return failWith(QStringLiteral("the dictionary has an entry that is not one character: %1").arg(entry));
        out.append(entry);
    }
    if (out.isEmpty())
        return failWith(QStringLiteral("the file has no character_dict list"));
    return out;
}

Decoded ctcDecode(const float* probabilities, int steps, int classes, const QStringList& dictionary)
{
    Decoded out;
    double sum = 0;
    int kept = 0;
    int previous = -1;
    for (int t = 0; t < steps; ++t) {
        const float* row = probabilities + size_t(t) * classes;
        int best = 0;
        for (int k = 1; k < classes; ++k) {
            if (row[k] > row[best])
                best = k;
        }
        if (best != previous && best != 0) {
            if (best <= dictionary.size())
                out.text += dictionary.at(best - 1);
            else
                out.text += QLatin1Char(' ');
            sum += row[best];
            ++kept;
        }
        previous = best;
    }
    out.confidence = kept > 0 ? float(sum / kept) : 0.0f;
    return out;
}

} // namespace mole::vision
