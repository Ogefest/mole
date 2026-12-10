#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

/// Turning what a recognition model answers into text. See ADR-0108.
namespace mole::vision {

/// The `character_dict` list of a PaddleOCR `inference.yml`, read without a YAML
/// library by the rule ADR-0108 checked against a real parser:
///
/// - the line whose trimmed text is `character_dict:` starts it;
/// - every following line beginning with two spaces, a dash and a space is one
///   entry, and the first line that does not ends it;
/// - an entry wrapped in single quotes is unquoted, `''` standing for `'`.
///
/// Empty, with a reason, when there is no list or an entry is not exactly one
/// character -- a dictionary that maps a class to two letters is not one this
/// code was written for.
QStringList parseDictionary(const QByteArray& yml, QString* errorOut);

struct Decoded
{
    QString text;
    /// The mean of the kept steps' probabilities; 0 when nothing was kept.
    float confidence = 0;
};

/// Greedy CTC over `steps` rows of `classes` probabilities: the most probable
/// class per step, repeats collapsed, class 0 (blank) dropped. Class k for
/// 1 <= k <= dictionary.size() is the k-th entry, and the class after the last
/// entry is a space.
Decoded ctcDecode(const float* probabilities, int steps, int classes, const QStringList& dictionary);

} // namespace mole::vision
