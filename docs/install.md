# Installing and building Mole

Requires a C++20 compiler, CMake 3.24+ and Qt 6.4+.

On Ubuntu 24.04:

```sh
sudo apt install -y build-essential ninja-build ccache pkg-config git \
  qt6-base-dev qt6-base-dev-tools qt6-declarative-dev qt6-declarative-dev-tools \
  qt6-tools-dev qt6-tools-dev-tools qt6-svg-dev libqt6sql6-sqlite \
  qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-layouts \
  qml6-module-qtquick-templates qml6-module-qtquick-window \
  qml6-module-qtqml-workerscript qml6-module-qtquick-shapes \
  libarchive-dev libcurl4-openssl-dev libssl-dev

make build      # binary lands in build/debug/mole
make run
make test
```

Optional but recommended while developing:

```sh
sudo apt install -y clang-format clang-tidy cppcheck valgrind
```

`ccache` is optional too, and nothing asks for it: the build looks for it and uses
it when it is there. It used to be named in the base preset, which made a machine
without it fail to configure at all.

`libarchive-dev` is optional: without it the archive plugin is skipped and the
rest of the application builds normally. The same goes for `libcurl4-openssl-dev`
and `libssl-dev`, without which the network plugin is skipped and there are no
SFTP, FTP, S3 or WebDAV drives — configure says so, rather than offering drives
that cannot connect. `libsmbclient-dev` and `libnfs-dev` are optional in the same
way and one step finer: without either, the plugin still ships and only that drive
kind is missing, which configure names.

`make onnxruntime` fetches the runtime the vision module is built against:
Microsoft's prebuilt ONNX Runtime, pinned to one release and checked against its
SHA-256, into `build/onnxruntime`. It is about 13 MB to download, and it needs
nothing from the system but the C and C++ runtime libraries. Without it the module
is not built, and `mole --plugins` says that reading text in images and image
search are not available. With it, `make build` builds `mole-vision.so` with the
runtime beside it. Every artefact target fetches it by itself, and so does
`make test`, which carries on without it where there is no network: the cases that
need the module are then skipped, and say so. See
[ADR-0111](adr/0111-onnx-runtime-is-loaded-at-run-time-as-a-module-carrying-it.md).

## Getting a binary

`make build` already produces one at `build/debug/mole`, but it is a
debug build that only runs from the build tree. For anything else:

```sh
make optimised   # optimised, still run from build/release/
make install     # into /usr/local — override with PREFIX=~/.local
make bundle      # self-contained folder in dist/, runs without Qt installed
make packages    # a .deb, an .rpm and an AppImage, each for the family it installs on
```

| | Download | On disk | Needs Qt on the target | What it cannot do | Use it for |
|---|---|---|---|---|---|
| `make optimised` | — | 127 MB | yes | — | running on this machine |
| `make install` | — | 196 MB | yes | — | your own machine |
| `.deb` | 3.7 MB | 10 MB | yes, from the archive | no Parquet grid on Debian 13 and Ubuntu 24.04 | Debian 13, Ubuntu 24.04 and Ubuntu 26.04 |
| `.rpm` | 2.5 MB | 11 MB | yes, from the archive | will not install on any release but the one it was built on | the current Fedora |
| tarball (`make bundle`) | 79 MB | 209 MB | **no** | no Windows shares; video needs the host's ffmpeg | handing it to someone else |
| AppImage | 110 MB | 294 MB | **no** | no Parquet grid; no Windows shares; video needs the host's ffmpeg | any distribution from 2021 onwards — it **runs on glibc 2.34** and upwards |

**Where those figures come from, because a size is not a property of the program.**
Measured on 2026-09-01 from the artefacts the release workflow builds, against Qt
6.4 on Ubuntu 24.04 — except the `.rpm`, built in a Fedora container, and the
AppImage, built on AlmaLinux 9 for the glibc floor (see `TODO.md`). MB means 10⁶
bytes; *on disk* is the apparent size of the unpacked tree, which is what your
filesystem has to hold.
The tarball moved twice on 2026-09-01 and ended smaller than it started: up by
about 85 MB when it gained a media backend it had never had, then down by 80 when the
whole codec stack was left to the host for the licence reason under *Video previews*
below. The AppImage row is from a build of the same day; it was never carrying the
Ubuntu codec closure, so it did not shrink the same way.
**Every artefact grew on 2026-12-10, and the rows above are from before it.** Each now
carries ONNX Runtime for reading text in images and image search: 35 MB on disk,
and about 10.5 MB more to download in the `.deb` (3.7 MB became 14.4 MB in a local
build). The models themselves are not in any artefact; they are downloaded once,
on request. See ADR-0111.
A build finds what a machine has, so yours will differ: leaving Arrow out takes tens
of megabytes off, and the two figures for `make optimised` and `make install` are
large because neither strips debug information — the packages, the tarball and the
AppImage all do.

**The `.rpm` row carries the narrowest promise here, and it is not a choice.** An
`.rpm` records the sonames its binaries link, and those carry minor versions:
built where `libgit2.so.1.9` and `libarrow.so.2300` are what the distribution has,
it asks its installer for exactly those, and `dnf` on a release with 1.7 and 1500
answers *nothing provides libgit2.so.1.9* and installs nothing at all. So the
package is for the Fedora that was current when it was built — not for older
Fedoras, and not for RHEL, which is several years behind on both. Anywhere else,
the tarball is the artefact that works: it carries its own libraries and answers to
nobody's archive.

**The `.deb` is for exactly three releases: Debian 13, Ubuntu 24.04 and Ubuntu
26.04**, and every release installs it in a fresh container of each and checks that
it starts with its drives, its video decoders and git state. It is built on Ubuntu
24.04, the oldest of the three, and carries its own libgit2 — no libgit2 package
exists under one name on all three. Debian 12 and older Ubuntus are not promised:
the AppImage covers them, and anywhere else the tarball is the artefact that works.

The AppImage's row carries the one promise that is not about size: **it runs on
glibc 2.34** — Ubuntu 22.04, Debian 12, RHEL 9 and anything newer — because that is
what it was built on, and an AppImage cannot carry the C library it links. Built on
something newer it would refuse to start on everything older, with a `GLIBC_2.39 not
found` that reads like a corrupt download. `TODO.md` records why that floor and not
another, and the release checks both ends of it every time.

**What it cannot do** is the column to read before choosing — and the rule behind
that column is the same everywhere: **a preview whose library is missing falls back
to the file-information view.** You get what Mole can say about the file without
reading it — its size, type and dates — rather than an error, an empty pane or a
crash. `mole --plugins` says which libraries it found, so a preview that is not
what you expected has an answer rather than a guess.

Every artefact browses archives, opens the network drives, renders PDFs, shows git
state and keeps its credential store encrypted. The two differences worth knowing
about are below, and both are libraries you can install yourself.

## The Parquet grid

A `.parquet` file opens as a grid with filtering and copyable cells where Apache
Arrow is available, and as the file-information view where it is not.

**Ubuntu 26.04 is the first Debian-family release that packages Arrow**, and the
`.deb` uses it there. Parquet is read by a module, `mole-parquet.so`, which Mole
loads the first time it needs it rather than linking at start. The `.deb`
carries one built on 26.04 against the archive's Arrow 23, and **recommends** Arrow
rather than requiring it. So on Ubuntu 26.04 `apt install ./mole_<version>_amd64.deb`
installs `libarrow2300` and `libparquet2300` by itself and the grid works.

On **Debian 13 and Ubuntu 24.04**, which have no Arrow at all, apt skips the
recommendation and installs exactly as before. The module is present and cannot
load, and a `.parquet` file opens as file information. That holds even with
Apache's own Arrow packages added: the module was built for 26.04's newer C
library and Qt, so it refuses to load and Mole says so instead of crashing. The
AppImage has no grid either: its build host has only Arrow 9, and the code needs
newer. Fedora packages Arrow and Parquet, so the `.rpm` has the grid. The tarball
carries its own copy and answers to nobody's archive.

To get the grid on Debian 13 or Ubuntu 24.04, install Arrow from the project's own
packages — <https://arrow.apache.org/install/> — and use the tarball, the artefact
built against it.

`mole --plugins` has a `parquet:` line. It says whether the module loaded and with
which Arrow, or why it did not: no module, no Arrow, or a module built for a newer
system than this one.

## Video previews

A video shows a frame from it, and a folder of videos shows a tile for each, where
the host has the decoders. Where it has not, both fall back to the
file-information view, and `mole --plugins` says `backend found: none that will load`.

**The tarball and the AppImage deliberately do not carry ffmpeg.** A
distribution's ffmpeg is built against whatever that distribution is willing to
ship, and on Ubuntu that includes `libx264`, `libx265`, `libxvidcore` and `libzvbi`
— GPL-2+ every one — while the AlmaLinux build the AppImage comes from adds
`libfdk-aac`, which is not free software at all. Mole is Apache-2.0, so a
self-contained artefact carrying any of them would be one nobody could
redistribute. What Mole carries is decided here rather than by somebody's packaging
policy, so the whole codec stack is the host's.

**And they deliberately do not carry Windows shares, for the same reason.**
`libsmbclient` is Samba, which is GPL-3.0-or-later, and it is *linked* into the
network plugin rather than loaded by it — so leaving the library out of the bundle
would make the whole plugin unloadable and take SFTP, FTP, S3, WebDAV and NFS with
it. The tarball and the AppImage are therefore built without SMB
(`-DMOLE_WITH_SMB=OFF`) and `smb://` is not offered in them. The `.deb`, the
`.rpm` and anything you build yourself keep it, because there the library comes
from your distribution and nothing of Samba is being redistributed by this
project. See [ADR-0094](adr/0094-smb-in-the-self-contained-artefacts.md).

Qt's ffmpeg *plugin* is in both artefacts — it is LGPL, like the rest of Qt. It
loads where the host has the libraries and does not where it has not. On any desktop
that plays video they are already installed. Where they are not:

| | |
|---|---|
| Debian, Ubuntu | `sudo apt install libavcodec60 libavformat60 libswscale7` — or `ffmpeg`, which pulls all of them |
| Fedora | `sudo dnf install ffmpeg-libs` (RPM Fusion free) |
| Arch | `sudo pacman -S ffmpeg` |
| openSUSE | `sudo zypper install ffmpeg-4` |

The Debian sonames move between releases; `apt search libavcodec` names the one that
release has, and installing `ffmpeg` is the version-proof way. The `.deb` and `.rpm`
need none of this — they depend on the distribution's own ffmpeg, which arrives with
whatever it was built against.

`make install` lays out `<prefix>/bin/mole` and `<prefix>/<libdir>/mole/plugins`,
plus a desktop entry, an icon and the AppStream metainfo so the app shows up in
the launcher and in a software centre. `<libdir>` is `lib` on Debian and Ubuntu
and `lib64` on an RPM distribution — the binary finds its plugins relative to
itself, so any prefix works without rebuilding, and that difference is exactly
what once left an `.rpm` with no plugins at all.

`make bundle` additionally copies Qt, the platform plugin, the SQLite driver
and the QML modules into `dist/`, behind a launcher script that points Qt at
them. Ship the whole `dist/` folder; the entry point is `dist/mole`.

Check a packaged build without a display:

```sh
./dist/mole --plugins    # prints the search path, what loaded, and the media stack
./dist/mole --diagnostics  # the same thing, under the name the code calls it
```

## Make targets

| Target | Does |
|---|---|
| `make build` | configure (if needed) and compile |
| `make run` | build and launch |
| `make install` | install into `PREFIX` (default `/usr/local`) |
| `make uninstall` | remove an installed copy |
| `make bundle` | self-contained folder in `dist/` |
| `make test` | fetch the ONNX Runtime if it is not here yet, build and run the whole suite in parallel |
| `make asan` | build and test under AddressSanitizer + UBSan + leak detection |
| `make screenshots` | drive the real interface headlessly and photograph each verified state |
| `make guide-images` | the same, copied into the user guide |
| `make optimised` | optimised build with debug info |
| `make test-baseline` | the whole suite on the Qt the release is built with, in an Ubuntu container (needs docker) |
| `make release` | cut a release: checks docker, the testbed and the room for the heavy tier first; the suite and the suite on the baseline Qt; every artefact built, installed and started as the release workflow will; all three test tiers; then version, changelog marker, commit, tag, push |
| `make format` | apply `.clang-format` across the tree |
| `make tidy` | run `clang-tidy` over the compilation database |
| `make help` | list all targets |

### Without `make`

The `Makefile` is a thin wrapper over CMake presets, and it is GNU make with shell
recipes — which is not the way in on Windows. Nothing needs porting, because the
presets are the real build configuration and CMake drives them directly:

```sh
scripts/fetch-onnxruntime.sh build/onnxruntime   # optional, Linux only: the vision module
cmake --preset debug          # make build, first half
cmake --build build/debug     # make build, second half
ctest --test-dir build/debug --output-on-failure   # make test
```

`base` fixes the generator to Ninja, which exists on all three systems. On Windows
that means running these from a developer command prompt, where the MSVC
environment has already been set — Ninja finds no compiler otherwise.
