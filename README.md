# Mole

**An IDE, but for files.**

A code editor gives you one window to search a whole project, open many things at
once, run tools over them and see the results. Mole is that window for your files:
browse, look inside anything, find exactly what you are after, copy and sync between
any two places, and let the long jobs run in the background, all from one keyboard.

![Mole, two panes side by side](docs/guide/images/05-dual-pane.png)

## Why Mole

**See what is in a file without opening another application.** Press `F3` and it is
there: source code with colours for twenty-odd languages, Markdown rendered, PDFs,
images, a frame of a video, CSV and TSV, SQLite databases and Parquet files as a grid
you can filter. Anything else opens as bytes. Mole goes by what a file contains, not
by its name, so a `Dockerfile` opens as a Dockerfile. Even a file of many gigabytes
opens at once, because only the part on screen is read.

**Find exactly the file you mean.** One search, asked any way you like: a name or a
pattern, a size, dates the way people say them (`last 7 days`), what a file *is*, the
text inside it. Write it as a form or as one line: `report ext:pdf size>10M`. Index a
drive once and searching it is instant, without touching the disk or the network
again.

**Every place is the same place.** Your disk, a zip or a tarball, an SFTP server, an
S3 bucket, a Windows share, a WebDAV folder, NFS: each is a drive in the sidebar, and
everything Mole does works on all of them. Copy from a bucket into an archive's
folder on a server with `F5`, exactly as you would between two local folders.

**Native, fast, and yours.** A desktop application in C++ and Qt, not a web page in
a window. The interface never waits for a disk: listing, copying, scanning and
searching all run in the background, with progress and a cancel button. Passwords
are encrypted with a passphrase only you know. Mole asks the internet for two things
on its own, and [says exactly what they are](docs/network.md).

## A closer look

| | |
|---|---|
| ![A PDF previewed in place](docs/guide/images/03d-preview-pdf.png) | ![Source code, coloured](docs/guide/images/03g-preview-dockerfile.png) |
| **Documents** open where you are, page by page. | **Code** is coloured by what it is, whatever it is called. |
| ![A Parquet file as a grid](docs/guide/images/22-preview-parquet.png) | ![The search form](docs/guide/images/12-search-box.png) |
| **Data**: CSV, SQLite and Parquet as a grid you can filter and copy from. | **Search** by name, size, date, kind and content, as a form or one line. |
| ![A gallery of photographs](docs/guide/images/27-gallery.png) | ![Duplicates found](docs/guide/images/19-duplicates.png) |
| **A gallery** of thumbnails for a folder of photographs or videos. | **Duplicates**, compared cheaply first and byte for byte only where it matters. |

## And everything a day with files needs

- **Commander-style operations.** Copy and move between panes with `F5`/`F6`,
  across any two drives; rename, create and delete with `F2`/`F7`/`F8`.
- **Sync** two folders on any two drives, with a dry run that shows the real plan
  first.
- **Bulk rename** with a live preview. A rename that would collide is refused, never
  half-done.
- **Archives.** Open a zip, 7z or tarball as a folder, unpack it with
  *Extract…*, or pack files into one with *Compress…*, with a password if you like.
- **Directory reports** that say where the space went, and how that changed since
  the last time.
- **Jobs on a clock**: scans and reports that run by themselves and say when they
  fail.
- **Git state** for folders inside a repository, read-only.
- **A terminal** for the folder you are in, along the bottom of the window.
- **A command palette** (`Ctrl+R`) that finds any command, drive or bookmark by name.
- **A ribbon**, for anyone who would rather see every command than open a menu:
  View → Ribbon lays them out as buttons, and it is the menu's own list.
- **Plugins** for new kinds of drives, tabs, viewers and metadata.

The [full list of features](docs/features.md) has the details, and the
[user guide](docs/guide/README.md) shows each of them in use.

## Get Mole

Mole runs on Linux. There are packages for Debian and Ubuntu (`.deb`), Fedora
(`.rpm`), an AppImage for almost any distribution, and a self-contained tarball. Each
of them is described in [Installing and building](docs/install.md), along with how
to build Mole from source.

Mole is young: its foundations are in place and covered by tests, and features are
added on top of them release by release. Windows and macOS are the next platforms.

## Documentation

- [User guide](docs/guide/README.md): using Mole, with pictures
- [Keyboard](docs/keyboard.md)
- [Installing and building](docs/install.md)
- [Mole from a console](docs/console.md)
- [What Mole asks the network for](docs/network.md)
- [Developing Mole](docs/development.md), [architecture](ARCHITECTURE.md) and
  [writing plugins](docs/WRITING_PLUGINS.md)
- [Everything else](docs/README.md)

## Licence

Apache-2.0. Qt is used under the LGPL-3.0. See [LICENSE](LICENSE),
[docs/LICENSING.md](docs/LICENSING.md) and
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
