# ADR-0118: Actions have icons from a bundled set, and belong to named groups

- **Date:** 2026-12-19
- **Status:** Accepted

## Context

`MenuAction::iconText` is a string: an emoji for Compress…, a mathematical sign
for Folder sizes, nothing at all for most entries. It is drawn by whichever font
the machine happens to have, at whatever weight and colour that font chooses,
which is why the menu showed a picture beside six entries and a gap beside forty.
The author has asked for a ribbon (MOLE-546) as an alternative to the hamburger
menu, and a row of buttons cannot be built from that. Nor did an action say which
others it sits with: there was a section and a separator, and a ribbon lays a
section out as named groups.

`Main.qml` records, above `menuButton`, that a row of buttons in the title bar
was removed on purpose: "The buttons duplicated the sidebar and left nowhere to
put the features still to come." That is the objection a ribbon has to answer.

## Decision

**The icons are Lucide**, version 1.94.0, taken from the `lucide-static` package
and shipped as the set publishes them: one file per icon, outline SVG on a
24-unit grid with a two-unit stroke and no fill. Only the icons an action uses
are in the tree, in `src/ui/icons/`, listed one by one in `src/ui/CMakeLists.txt`
and compiled into the binary as resources. **No icon is drawn or edited by hand**;
an action with no fitting icon gets the nearest one the set has.

Lucide is under the ISC licence, and the icons it took from Feather are under
MIT. Both are permissive and both can travel with an Apache-2.0 artefact; the
text, both parts, is `licenses/Lucide.txt`, and the set has a row in
`THIRD-PARTY-NOTICES.md`. It is not a linked library, so it is listed under
*Bundled assets* rather than in the table `licence-check.sh` reads for libraries,
and the licence text ships with the rest of `licenses/`.

**An icon is stroked, not shown as a picture.** `IconSet` reads a file and
restates its elements -- path, circle, ellipse, line, polyline, rect -- as one
SVG path, and `ui/Icon.qml` strokes that path with a Qt Quick `Shape` in a colour
bound to a theme token: `accent` in the menu and the palette, `textFaint` for a
disabled entry. So one file is right in all four themes, and an icon follows the
theme the moment it changes. Joining the elements is the one subtle part: a
path that opens with a relative `m` is rewritten to open with an absolute `M`
and an explicit `l`, or it would be read relative to the previous element's end.

**Two fields on `MenuAction`**, and their companion on `IFeature`:

- `icon` -- the icon's file name in the set: `"pencil"`, `"trash-2"`.
  `iconText` stays as the fallback, shown when `icon` is empty or names an icon
  the set does not hold, so a plugin that names none still shows its glyph.
- `group` -- the title of the group within the section. The ribbon draws a
  section as its groups; the menu and the palette ignore it.
- `IFeature::icon()`, for the "New … tab" entries and the tab strip to come.

`kPluginApiVersion` goes from 13 to 14: a plugin passes `MenuAction` to the host
by value, so adding fields changes what the host reads, and `IFeature` gains a
virtual. ADR-0098 is clear that both need a bump.

**The groups**, chosen with every action laid out side by side:

| Section | Groups |
|---|---|
| File | New, Drives, Close |
| View | Layout, Show, Theme |
| Operations | Organise, Open, Archive, Select, Measure, Clipboard, Drive |
| Workflows | Analyse, Change, Watch |
| Bookmarks | Manage, Places |
| Help | Help, About |

*Organise* is rename, copy, move, delete and new folder; *Open* is preview and
terminal; *Measure* is folder sizes and indexing a folder; *Clipboard* is the
three copy-a-path entries; *Drive* is whatever the drive under the cursor offers.
*Analyse* is analysis, duplicates and saved reports; *Change* is bulk rename and
sync; *Watch* is indexes, alerts and scheduled jobs. A new group is a line added
here and to the test that holds the list, on purpose.

Icons that are the nearest rather than an exact fit: `ruler` for Folder sizes,
`scan` for Index this folder, `arrow-left-right` for Invert selection, `cloud` for
the Slate theme, `square` for Single pane and `clipboard-copy`, `file-text` and
`hard-drive` for the three copy-a-path entries.

**The ribbon is a third view of the registry**, beside the menu and the
palette: built from `ActionRegistry::buildModel()` and from nothing else, so a
plugin's action appears there without the plugin knowing a ribbon exists. That
is the answer to the comment above `menuButton`. The buttons it describes were a
second list -- declared in QML, duplicating the sidebar, with nowhere for the
next feature to go. A ribbon drawn from the registry is not a second list, has
room for the next feature by construction, and is off by default, so the window
the comment describes is still the window most people see.

## Reason

- **Draw our own icons.** Rejected by the author before it was considered: a
  hand-drawn set is inconsistent in weight and grid, and nobody here is an icon
  designer.
- **Tabler Icons** (MIT) and **Fluent UI System Icons** (MIT) both fit. Tabler is
  as consistent as Lucide and larger; Fluent is filled and outlined pairs drawn
  for Windows. Lucide was chosen for its 24-unit two-unit-stroke grid, which is
  the stroke the menu's 16-pixel column renders cleanly, and for a package that
  ships the plain SVG files with their licence beside them.
- **Load the SVG as an image** through Qt's image plugin and tint it with an
  effect. The tint needs `MultiEffect`, which is Qt 6.5, or Qt5Compat's
  `ColorOverlay`, a module the build does not carry; and an image is rasterised at
  one size and colour. Stroking a path needs Qt Quick Shapes, which the packages
  already depend on, and nothing else.
- **Edit each file to `stroke="#…"` per theme.** Four copies of every icon,
  edited by hand, which is the thing this record exists to avoid.
- **Keep emoji and only fill the gaps.** Still one picture per font, and still
  no way to show an entry as disabled except by fading it.

## Consequences

Every built-in action and every in-tree feature has an icon and a group;
`tst_AppIntegration::everyMenuEntryHasAnIconFromTheSetAndAGroup` fails for one
that has not, and for a group outside the table above. `tst_IconSet` holds the
conversion, and `tst_KeyboardNavigation` that a palette icon is drawn in the
theme's accent under a dark theme and a light one.

Every plugin has to be rebuilt for API 14, which is the point of a version.

The menu and the palette now draw icons where they drew glyphs, so the guide's
pictures that show either one move.
