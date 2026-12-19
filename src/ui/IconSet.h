#pragma once

#include <QString>
#include <QStringList>

namespace mole {

/// The icons the shell bundles, as path data a QML Shape can stroke.
///
/// The set is Lucide (ISC, see THIRD-PARTY-NOTICES.md and ADR-0118): outline
/// icons on a 24-unit grid, one colour, drawn with a two-unit stroke. The files
/// are shipped exactly as the set publishes them; nothing here edits a drawing.
/// What it does is restate each file's elements -- path, circle, ellipse, line,
/// polyline, rect -- as one SVG path string, so an icon can be stroked by a
/// PathSvg in whatever colour the theme says, without a second file per theme
/// and without a module this build does not already carry.
class IconSet
{
public:
    /// The whole icon as one path, in the 24-unit space of its viewBox. Empty
    /// for a name the set does not have, which a caller treats as "no icon" and
    /// falls back to the entry's glyph.
    static QString pathFor(const QString& name);
    static bool has(const QString& name) { return !pathFor(name).isEmpty(); }
    /// Every name the bundle holds, for a test.
    static QStringList names();

    /// The conversion on its own, for a test: the elements of one SVG document
    /// restated as one path. Exposed because the subtle part -- a path that
    /// starts with a relative move, joined after another -- is worth asserting.
    static QString pathFromSvg(const QByteArray& svg);
};

} // namespace mole
