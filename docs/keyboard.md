# Keyboard

| | |
|---|---|
| `Ctrl+T` / `Ctrl+Shift+T` | new browser tab / new dual-pane tab |
| `Ctrl+W`, `Ctrl+Tab`, `Ctrl+1…9` | close, cycle, jump to tab |
| `F4` | open the application menu (arrows and Enter from there) |
| *just start typing* | filter this folder |
| `F3` | preview the file under the cursor |
| `Ctrl+F` / `Ctrl+Shift+I` | search this folder / search everywhere indexed (new tab) |
| `Ctrl+V` | paste files, an image or text into this folder |
| `Ctrl+Shift+C` / `Ctrl+Shift+F` | copy this folder's path / the selected file's path |
| `Ctrl+D` | bookmark this folder — or, in the Sets tab, the set you are looking at |
| `Ctrl+G` or `Ctrl+L` | type a destination in the path bar |
| `Ctrl+←` / `Ctrl+→` / `Ctrl+↑` | back / forward / up |
| `↑ ↓ PgUp PgDn Home End` | move the cursor |
| `Enter` | open — folder, archive as a drive, or the default application |
| `Backspace` | go up one folder |
| `Tab` | switch pane (dual mode) |
| `Insert` or `Space` / `Ctrl+A` / `*` | tick and advance / select all / invert |
| `F2` `F5` `F6` `F7` `F8` | rename, copy, move, new folder, delete |

Every one of those operations, and select all and invert, is also in the **Operations**
section of the `F4` menu, in the palette (`Ctrl+R`) and on the [ribbon](guide/ribbon.md),
greyed out where it cannot run —
so a pointer reaches them as well as the keys, and the key printed beside each entry is
the key that runs it. Search everywhere indexed is in **File**, beside the search tab.

The `⌨` button in the toolbar shows the same list in the app.

In the **Sets** tab the same keys do the same kind of thing to a set's members: the
arrows walk them, `Enter` opens the member itself in a browser with the cursor already
on it, and `F3` previews it without leaving the set. A member whose file has gone says
so rather than opening the folder it used to be in.

The first block works wherever the keyboard is; so do `F3` and `Ctrl+←/→/↑`,
because what they act on is the pane in front of you rather than whatever holds
the keyboard. The rest need the listing focused — cursor keys, typing to filter
and ticking rows are about the thing you are looking at, and `F2` `F5` `F6` `F7`
`F8` need to know which pane they are working *from*. See
[ADR-0019](adr/0019-the-keys-that-belong-to-the-window.md).
