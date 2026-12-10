#pragma once

#include <QString>

namespace mole {

/// What somebody typed after `text:`, as an FTS5 MATCH expression over the
/// transcripts of images (ADR-0109, MOLE-480).
///
/// **The match rule, because FTS5 has no Polish stemmer.** A transcript says
/// *prezentacji wyników* where somebody types *prezentacja wyniki*. So:
///
/// - Each word is matched as a prefix.
/// - A word of six or more letters is matched by its first length − 2 letters
///   (*prezentacja* → `prezentac*`, *wyniki* → `wyni*`). A shorter word is
///   matched by itself as a prefix (*dom* → `dom*`).
/// - Words are ANDed.
/// - A part of the value in double quotes is an FTS5 phrase: its words must
///   come together and in order, and none of them is shortened.
/// - Diacritics are already folded by the table's tokenizer
///   (`remove_diacritics 2`), on both sides, so *wynikow* finds *wyników*.
///
/// This is a rule chosen for Polish, and good enough for most inflected
/// languages. It costs precision on short words: `dom*` finds *domena*. It is
/// written here, beside its reason, so that changing it later is a decision
/// rather than a drift.
///
/// **Nothing typed is interpreted as FTS5 syntax.** Every word and phrase goes
/// into the expression as a quoted string, so AND, OR, NOT, NEAR, `*`, `^`,
/// parentheses and colons are matched as the characters they are.
///
/// Answers an empty string when the value holds no word at all.
QString fullTextExpression(const QString& value);

} // namespace mole
