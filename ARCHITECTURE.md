# Architecture

Mole is built around nine extension points — seven on `PluginRegistry` and two
reached through `PluginServices`. Almost everything the application does is
reached through one of them, including the parts that ship in the box.

**The count was wrong in four documents at once**, each in its own way: this page
said three and listed four, `README.md` listed five, `PluginRegistry` had six,
and two headers each called themselves "the fifth extension point". A count is
the kind of fact that goes stale in silence, so the table below is the list and
the number is read off it.

| Extension point | Adds | Interface |
|---|---|---|
| Filesystem backend | a new kind of **drive** (SFTP, S3, a git forge, an archive) | `IFileSystemFactory` + `IFileSystem` |
| Feature | a new kind of **tab** (browse, search, duplicates, analytics) | `IFeature` + `FeatureController` |
| Preview provider | a new kind of **viewer** (text, PDF, SQLite, Parquet) | `IPreviewProvider` + `PreviewController` |
| Metadata reader | what a file **says about itself** (EXIF, tags, document authors) — every claimant contributes | `IMetadataReader` |
| Thumbnailer | a small **picture** of a file — one winner per file | `IThumbnailer` |
| Menu action | an entry under **File / View / Operations / Workflows / Bookmarks / Help** | `MenuAction` |
| Archiver | the ability to **pack files into one file**, and the kinds it can write | `IArchiver` |
| Chain step kind | an operation a **chain** can be built from, registered on `services().chains` | `ChainRegistry` |
| Scheduled job kind | work the host **repeats on a schedule**, registered on `services().scheduler` | `Scheduler` |

Every tab kind also decides what it wants remembered between runs, through
`FeatureController::saveState()` / `restoreState()`.

**A plugin is built inside this tree**, and the ABI is per build: `mole_sdk` and
`mole_core` are static libraries that are not installed, and every SDK header
needs core headers behind it. See
[ADR-0099](docs/adr/0099-a-plugin-is-built-in-tree-and-the-abi-is-per-build.md)
and [docs/WRITING_PLUGINS.md](docs/WRITING_PLUGINS.md).

## Layers

Strictly acyclic, each depending only on the ones above it:

```
core     VFS, tasks, event bus, index.  Links QtCore, QtSql, QtConcurrent.
  ↓
sdk      The published plugin API.  What third-party code is allowed to see.
  ↓
host     Registries plugins write into, plus the loader that finds them.
  ↓
ui       List models and controllers.  No QML, no type registration.
  ↓
builtin  The features that ship in the box, registered like any plugin.
  ↓
app      main() and the QML shell.
```

`core`, `sdk`, `host` and `ui` are all headless, which is why the whole suite
runs without a display. The seventy-five suites over those four layers finish in
about nine seconds together; `make test` runs all 143 of them — including the
interface tests, which build the real window offscreen and drive it with real
keystrokes — in about a minute and a half on an ordinary developer machine. The
figures are here to say what kind of number it is: a suite that runs on every
change rather than one that gets scheduled.

Those numbers stay what they are because **no test in the suite waits for a fixed
number of milliseconds.** A test waits for the condition it is about, and
`tests/scripts/tst_TestSuiteRules.sh` refuses a `qWait` or an `msleep` outside a
short allowlist that gives a reason for each one — the poll interval of a
condition wait, a filesystem mtime good to one second, the settles between two
frames of a screenshot.

## The threading rule

**The UI thread never touches storage.**

`IFileSystem` is deliberately synchronous and blocking. Every call is made from
a `TaskManager` worker thread; the UI submits a `Task` and waits for a signal.
That single rule is what keeps a stalled NFS mount from freezing the window,
and it means a new backend can be written in plain blocking style with no async
plumbing at all.

`Task` handles the awkward half: `run()` executes on a pool thread, while the
`Task` object itself lives on the UI thread and marshals progress back through
queued invocations. Subclasses touch only their own private data inside `run()`.

**One rule is not enough on its own, and that is the second half.** A call on a
mount that has stopped answering blocks in the kernel and the cooperative cancel
token cannot reach it, so with one unbounded pool a single dead drive in the
sidebar took every thread in under ten minutes — the window still painting and
nothing else able to run, which is the freeze moved rather than removed. So each
task declares the drive it runs on and `TaskManager` lets no drive hold more than
half the pool; a task past the limit queues in its lane rather than on a thread.
See [ADR-0095](docs/adr/0095-no-one-drive-may-hold-more-than-half-the-pool.md).

**And the rule is enforced rather than remembered.** `IFileSystem::doNotCallFrom()`
names the thread that draws, and a drive call arriving from it warns — the same
mechanism `IndexDatabase` has had since [ADR-0066](docs/adr/0066-the-interface-reads-the-index-from-a-snapshot.md),
and for the same reason: seven places were breaking this rule at once (MOLE-360),
none of them visible on a local disk, and a list somebody maintains is not a rule.
It warns rather than refusing, because the answer such a call gives is correct and
turning a slow window into a broken one is not an improvement.
`tests/app/tst_DrivesOffTheDrawingThread.cpp` walks the interface's routes and holds
them to silence — and measures the other half with a drive that takes its time,
because a gesture that costs a second on a drive that costs a second is a gesture
made on the wrong thread.

Two consequences worth remembering:

- `QSqlDatabase` connections belong to the thread that opened them, so
  `IndexDatabase` hands out one connection per calling thread and relies on
  SQLite's WAL mode for the overlap.
- Cancellation is cooperative. A long operation must poll its `CancelToken`,
  and every backend is held to that by the conformance suite.

## VFS

A `VfsUri` addresses any node anywhere: `scheme://authority/path`. A `Mount`
binds a configured backend to a root uri and a display name — the sidebar shows
local disks, network shares and opened archives as the same kind of row, on
purpose. `VfsManager::resolve()` picks the backend for a uri, longest matching
root first, so nesting one drive inside another works.

Backends never see each other. Anything shared — recursive traversal,
cancellation, unreadable directories — lives in `DirectoryWalker`.

### Mountable files

`IFileSystemFactory::mountableFileSuffixes()` is how activating a `.zip` in the
browser turns it into a drive. The host does not know what an archive is; it
asks the registered factories which suffixes they can mount. A future backend
that mounts `.iso` or opens a `.sqlite` as a table drive works the same way with
no change anywhere in the shell.

### Capacity

`IFileSystem::space()` is optional and defaults to `NotSupported`. Only backends
advertising `VfsCapability::ReportsSpace` are asked, and only the local disk does
today. A bucket has no capacity in any useful sense and an archive's "size" is
the file it came from, so the sidebar draws nothing for them rather than a bar
built on an invented number — a chart is read as a fact.

The query goes through `QuerySpaceTask` like everything else that touches
storage: `QStorageInfo` blocks on an unreachable NFS mount, and asking from the
UI thread would freeze the window. It is marked background so a refresh every
minute cannot bury the copies and scans the user actually started.

### What only one drive can do

Drives are not interchangeable, and two tiers of capability say so.
`VfsCapability` holds what the *core* has to understand by name — a copy branches
on `Write`, a preview on `RandomAccessRead` — so each member is an `if` somewhere
above the backend.

`IFileSystem::actionsFor()` holds the other kind: what only the *user* acts on.
A drive returns a list of `FileAction`s for a node — an id, a title, whether it is
enabled — and `invoke()` performs one. The answer is one of exactly two things:
a piece of text, or a list of alternate uris for the same file. Nothing between
the backend and the menu learns what the action was, which is what lets a drive
written next year offer something nobody has thought of yet. Both default to
offering nothing, so a backend that contributes none needs no code at all.

What a drive can offer is not a property of its class, because it depends on what
the drive was pointed at: the same local backend has earlier states of a file on
one filesystem and not on another. So it is discovered rather than compiled in —
`ProbeDriveTask` asks the drive once, when somebody first opens a folder on it,
and `IFileSystem::offers()` reports what came back. A drive nobody opens is never
asked. The answer has three states, because "nobody has asked yet" and "the drive
says no" must not read the same.

See [ADR-0075](docs/adr/0075-a-drive-offers-what-only-it-can-do.md) for the split
between the two tiers and why the set of outcomes is closed, and
[ADR-0076](docs/adr/0076-a-drive-is-asked-what-it-can-do-when-somebody-looks.md)
for when a drive is asked.

An earlier state of a file is addressed by an ordinary uri: `VfsUri` carries an
opaque version token, written as `?version=<token>`, so every viewer, the diff
and the transfer layer work on one with no change, and a bookmark or a restored
session can point at it. A drive that does not understand a version refuses it —
`withVersionGuard()` is on every mount, so no backend has to remember. See
[ADR-0077](docs/adr/0077-a-uri-can-name-which-state-of-a-file-is-meant.md).

## Tabs

`TabsModel` holds `(feature id, controller)` pairs. The shell renders whatever
`IFeature::viewSource()` points at and injects the controller as a `controller`
property. It never learns a browser from a duplicate finder.

A `FeatureController` owns its tab's label, so a browser tab renames itself to
the folder it is showing without the shell knowing what a folder is.

**A tab remembers the tab it was opened from**, and two behaviours rest on it.
Examining a search's results leaves *one* browser behind rather than one per
result, because `AppController::browserTabForCurrent()` reuses the browser this
tab has already opened — and the search tab itself is never navigated, so its
results and its scroll position are still there to come back to. Closing a tab
hands the user back to the tab they opened it from rather than to whichever tab
happens to sit next to it.

The relation is only ever "somebody opened this from that", so **a restored
session records none of it**: `restoreSession()` opens each saved tab from
nowhere. It used to open them through the ordinary path, which selects each tab
as it makes it, so tab N came back claiming it was opened from tab N-1 — a
lineage that never existed, and one that made every restored tab navigate its
neighbour (MOLE-393).

## The menu

One hamburger, four sections fixed by `MenuAction::Section`. Entries come from
the shell and from plugins through the same `PluginRegistry::addMenuAction()`,
and the "New … tab" entries are generated from the feature registry — so a
plugin that adds a tab kind appears in the menu without the shell being edited.

`ActionRegistry::buildModel()` rebuilds the whole thing on every open rather
than keeping it live. Menus are read rarely, re-evaluating a handful of
predicates costs nothing, and it removes a class of stale-tick-box bugs.

View entries reach the current tab through `QObject::property()` rather than a
cast, so they keep working for tab kinds the shell has never heard of: a tab
that does not answer simply greys the entry out.

## Sessions

Closing the application and reopening it puts the user back where they were.
`TabsModel::captureSession()` asks each open tab what it wants remembered;
`SessionStore` writes that to JSON. The shell never interprets the contents --
a tab's state map is entirely its own, so a plugin's tab persists without the
shell learning anything about it.

Three rules the format follows, because a session file is read at startup and
a bad one must never stop the application launching:

- Writes go through `QSaveFile`, so a crash mid-write leaves the previous
  session intact rather than a truncated file.
- A missing, corrupt or newer-versioned file yields an empty session and a
  normal fresh start.
- A tab whose feature is no longer registered -- an uninstalled plugin -- is
  skipped; the rest still come back.

Saving is debounced: navigation reports a state change constantly, and the file
is not worth rewriting per keystroke. The destructor flushes whatever the
debounce had pending.

## Previews

`F3` opens a tab that shows one file. The tab owns two things: which file is
current, and the list of its neighbours so the arrows can step through the
folder. Everything about *how* a file looks comes from an `IPreviewProvider`,
chosen by priority — a plugin adding a viewer touches nothing in the tab.

Ten ship in the box, in priority order: document (PDF), database (SQLite),
Parquet, table (CSV/TSV), records (JSON Lines), image, video, text (with JSON
and XML coloured), bytes (a hex view of anything), and a file-information
fallback that accepts everything at the lowest priority. That last one is why
"nothing happens" is never the answer to F3; an unrecognised file gets described
instead of ignored. Three of the ten need a library that may not be installed --
see [Optional dependencies](#optional-dependencies) -- and where it is missing
the provider declines and the file falls through, which is the same path an
unrecognised file takes.

Two rules the providers follow:

- `canPreview()` does no I/O. It sees a name, a suffix and a size, so choosing
  a viewer never blocks.
- A provider claims only what it can actually render. The image viewer asks
  `QImageReader` which formats this build supports rather than hard-coding a
  list, so an unsupported format falls through to something that can say
  something useful.

## Filtering versus searching

Two different things that look alike, kept apart on purpose:

- **Filter** (`FileListModel::setFilterText`) hides rows that are already
  loaded. No traversal, no I/O, no task — it cannot be slow, so it lives in a
  bar rather than a tab and answers as you type.
- **Search** walks a tree (or queries the index) on a worker thread, streams
  results in, and can be cancelled. It gets a tab because it takes time and
  produces its own list.

**`Ctrl+F` is the expensive one**, which is the opposite of what this paragraph
used to say. It opens a search of the folder in a new tab; filtering has no
shortcut at all, because the first printable key you type opens the bar and goes
into it -- there is nothing to remember and nothing to press first. Somebody
reading the old sentence would have "fixed" the binding to match it. See
`Main.qml`'s `StandardKey.Find` and `FilePane.qml`'s key handler.

## File operations

`TransferTask` copies and moves through `IFileSystem`, so local-to-local and
NAS-to-S3 are the same code path. Three rules it will not bend:

- A move within one backend is short-circuited to `rename()`. Never stream
  bytes when the filesystem can just relabel them — and where it cannot,
  because the two ends are on different mounts, the backend answers
  `NotSupported` and the guarded copy path takes the work back.
- A move deletes the source only when *every* entry arrived. Losing data to
  tidy up after a half-failed copy is not a trade worth making.
- An overwrite does not begin by deleting. The file being replaced stands
  until the replacement is whole, and `replace()` puts one over the other —
  in one step where the drive has one. See ADR-0021 and ADR-0087.

Directories are expanded through `DirectoryWalker` into a flat job list, parent
first, so children always have somewhere to land. An existing target directory
is a merge, not a conflict.

## Events

`EventBus` is the decoupling layer. A scan finishing announces
`indexUpdated`; every open indexed-search tab refreshes, not just the one that
started it. A created file announces `entryCreated` *and* `directoryChanged`,
so open panes reload without polling.

`post*()` is safe from any thread and always delivers on the bus's own thread —
same-thread posts are synchronous so the UI does not lag a frame behind itself.
Plugins get `postCustom(topic, payload)` with namespaced topics.

## Index

`IndexDatabase` is a SQLite catalogue of previously scanned trees. `ScanTask`
walks a root and records it; `IndexSearchTask` queries it. That is what makes
"find that file on the 4 TB NAS" instant rather than a network traversal, and
it is why live search and indexed search are separate tabs: one is always
current, the other is always fast.

Names are stored twice — as written and Unicode-lowercased — because SQLite's
own `LIKE` and `NOCASE` only fold ASCII, so "Łódź" would never match "łódź".

Schema changes are append-only migrations keyed off `PRAGMA user_version`.

## Testing

- Every backend must pass `runFileSystemConformance()`. When SFTP arrives, its
  test file is a few lines that build a context and call it. If it disagrees
  with the local disk about what `NotFound` means, that fails before any UI
  code sees it.
- `MemoryFileSystem` is both a real scratch drive and the main test double. Its
  `setFault()` and `setListDelayMs()` reproduce "the NAS went away mid-scan" and
  "this mount is slow" without needing a NAS.
- `make asan` runs everything under AddressSanitizer, UBSan and leak detection.
- **A suite has passed when it reached its last case, not when it exited with 0.**
  An application that ends its own process takes the test binary with it, and
  `ctest` alone calls that a pass. So every suite is started through
  `tests/support/run-suite.cmake`, which wants the exit status and QtTest's
  `Totals:` line both, wherever it is started from.
- **A small machine is a different machine, and this is how to be one:**

  ```sh
  taskset -c 0,1 ctest --test-dir build/debug --parallel 4 --label-exclude heavy
  ```

  Two cores is what the hosted runner effectively gives a suite, and it is
  slower in ways a workstation never shows. A red run on the runner and a green
  one at your desk is this, until measured otherwise.

  **One task per drive is a separate switch now.** Four suites once passed on
  every workstation and failed on every push for a day, on two races that only
  appear when a drive cannot run two things at once (MOLE-425). That was what a
  pool of two did on a four-core machine. The pool's floor is four since
  [ADR-0102](docs/adr/0102-the-pool-floor-is-four-so-a-drive-has-two-lanes.md),
  so `taskset` no longer produces it, and `MOLE_TASK_THREADS=2` does:

  ```sh
  MOLE_TASK_THREADS=2 taskset -c 0,1 ctest --test-dir build/debug --parallel 4 --label-exclude heavy
  ```

  The suites that found those races already run that way in the fast tier, as
  the `…OneLane` tests.
- `tst_AppIntegration` assembles the application the way `main()` does, minus
  the QML engine, and opens every registered feature.

### Testing the interface

`QmlAppHarness` builds the whole application — plugins, tabs, real `Main.qml` —
on the offscreen platform, and drives it with `QTest::keyClick` posted straight
to the `QQuickWindow`.

This replaced an Xvfb-and-`xdotool` harness that was worse than no harness. With
no window manager running there is no X input focus, so synthetic keystrokes
went nowhere: roughly two of every six arrived. Tests went green because nothing
happened. It cost four rounds on one Enter-key bug — a real defect that looked
like a harness fault, next to a harness fault that looked like a real defect.

Posting to the window uses the same delivery path the application sees in
production, minus the display, so there is no focus lottery to lose. Screenshots
come from `QQuickWindow::grabWindow()`, which means `make screenshots` cannot
produce a picture of a state the assertions did not just verify — every image
under `build/debug/screenshots/` is a passing test, photographed.

`tst_Walkthrough` is that suite: browsing, previewing, filtering by typing, dual
pane and grid, analysing a folder, scheduling it, and the empty window.

## Automation

`core/automation` runs jobs on a clock. A `ScheduleRule` is a job kind, its
parameters, an interval and when it last ran; `Scheduler` polls, decides what is
due, and hands it to whoever registered that kind. It knows nothing about
reports — the analysis plugin registers `AnalysisJob` for the `"analysis"` kind,
and any plugin can register its own.

Polling rather than one timer per rule, because a laptop asleep for two days has
to notice on waking, and a wall-clock timer armed before the sleep would not
fire. A rule that has never run is due immediately, so a job whose turn came
while the application was closed runs at the next start instead of waiting out
another full interval.

Three states the design deliberately makes visible rather than silent:

- A run that could not start is recorded as `Skipped`, **with the job's own
  reason and without counting against the rule**. A rule whose plugin is gone,
  a drive that is not mounted, a volume already being scanned — none of those is
  a fault in the rule, and a backup disk left out for a week must not read as
  "Failed ×7" above a rule that is genuinely broken. `IScheduledJob::start()`
  answers `Started`, `Skipped(reason)` or `Failed(reason)` so the difference can
  travel; a bare bool could not carry it, and both built-in jobs were returning
  false for an unmounted drive while their comments said the scheduler recorded
  it as skipped. See MOLE-379.
- A run interrupted by a crash or a quit is reloaded as `Failed`, not `Running`.
  Left as `Running`, every future poll would skip it forever. It carries a reason
  saying it was interrupted and counts towards the streak, because a failure the
  tab cannot explain is one nobody can act on.
- Consecutive failures are counted, so a job failing every night ranks above one
  that failed once. The tracking tab sorts broken rules first for the same
  reason: the reason to open it is that something stopped working.

The tracking tab knows nothing about any job's parameters: it asks
`IScheduledJob::describeTarget()` what a rule is aimed at, which defaults to the
rule's first string parameter.

Scheduling is offered on the report itself rather than in a settings screen, one
rule per folder keyed off the folder, and the clock starts from the report that
already exists so analysing by hand does not trigger a second walk a second
later.

## Acting on a list of things

Copy, rename, analyse, sync and the rest all need the same thing: what to act on.
They take it as a list of uris, and the shell asks the current tab for it by
name — `targetUris()` — rather than by type.

That is why a file set costs nothing. It answers the same question a pane's
selection answers, so every operation written before sets existed takes one
without a line changing. The alternative, discovered the hard way in plenty of
file managers, is that each operation grows a second code path for sets, then a
third for search results, and adding a fourth kind of source becomes a project.

The rule to keep: a new kind of thing that can be acted on implements
`targetUris()`. It never gets its own accessor.

**And what it answers is what is on screen.** Two rules, because a tab has two
ways of showing less than it holds:

- **A narrowing filter narrows what an operation acts on.** Type `.log` into a
  set of five hundred, see three rows, and compressing produces an archive of
  three. The filter is part of choosing and not only a way of looking. This is
  the reading whose risk falls the safe way round: acting on three files when
  five hundred were meant is noticed the moment the archive appears, and acting
  on five hundred while looking at three is not noticed at all.
- **A tab with nothing ticked answers what it shows**, or the one thing a cursor
  is on where it has one. A browser pane offers the row under the cursor, because
  that is what a commander-style manager has always done; a tab with no cursor —
  a set, a list of results — offers its visible rows.

Both were decided after a set of five hundred was filtered to three and
compressed into an archive of five hundred (MOLE-408). The two tabs that already
answered `targetUris()` disagreed about it, which is the sort of disagreement
this section exists to prevent: the search tab filtered and the sets tab did not.
A new tab kind follows the paragraph rather than choosing for itself.

## Virtual drives

A drive is a plugin. `IFileSystemFactory` has always been the seam; it now also
carries the *form*: each backend declares its fields — name, help, whether it is
a password, whether it is advanced, which provider it applies to — and the
configuration dialog is built from that. Adding a backend means implementing the
interface. It never means touching the interface layer.

The network drives are the worked example: **SFTP, FTP, S3, WebDAV, SMB and NFS**,
in `src/plugins/network/`, built as the loadable `mole_plugin_network` rather than
compiled into the application. They replaced rclone, which bought forty providers
for 115 MB of Go and a form nobody could fill in —
[ADR-0011](docs/adr/0011-network-drives-without-rclone.md) records why that trade
was reversed.

The first four sit on one dependency, **libcurl**, which speaks sftp, ftp, ftps and
https between them. That choice follows from the threading contract above rather
than from a feature list: `IFileSystem` is synchronous and called only on worker
threads, and libcurl's easy interface is blocking. `QNetworkAccessManager` would
have needed an event loop pumped on every worker — async plumbing in the one place
the design went out of its way to forbid it.

A curl handle is not thread-safe and `IFileSystem` must tolerate concurrent calls,
so each backend keeps a small pool and lends one out per call. That satisfies the
contract. The **connection** cache is a second thing the pool holds, in a `CURLSH`
share handle, and it is what stops an SFTP drive renegotiating SSH for every
listing — it has to live there rather than on a handle because libcurl attaches
the cache to whichever *multi* handle drives the transfer, and `perform()` builds
one of those per transfer so that stopping is Mole's decision. The pool of handles
alone kept no connections at all until MOLE-369; ADR-0049's amendment has the
measurement.

SMB and NFS each bring a library of their own — Samba's `libsmbclient` and `libnfs`
— and each is optional at configure time, so a machine without one gets the other
drives rather than a build failure. Neither library is thread-safe in the way
libcurl is not, and the two answers are different because the libraries are: SMB
serialises the whole process behind one session, because its `smbc_*` wrappers act
on a global context and calling round them corrupts Samba's allocator
([ADR-0048](docs/adr/0048-windows-shares-through-libsmbclient.md)); NFS leases a
mounted context from a small pool, because a libnfs context is self-contained and a
file handle belongs to the context it was opened on
([ADR-0050](docs/adr/0050-nfs-through-libnfs-and-a-leased-mount.md)).

S3 request signing (AWS SigV4) is implemented here, in about a hundred and fifty
lines of HMAC-SHA256 over the OpenSSL that the credential store already required.
The signer owns the encoding of the path and the query, and the url that is sent is
built from the same encoder — a request signed for one path and sent to another is
the classic way this goes wrong. It is checked against curl's own `--aws-sigv4` for
a set of request shapes, because a signing bug is otherwise indistinguishable from
a wrong password.

There is no FUSE anywhere. A drive is virtual and lives inside the application; it
is never a mount the rest of the system can see. That is one code path on every
platform, and it is why there is no SSHFS backend — SFTP is the same protocol
without the kernel.

### Credentials

Two requirements pull against each other, and the resolution is the design.

"Not plain text" usually means the system keyring. But a keyring is tied to the
login it belongs to, so a keyring-backed secret does *not* survive reinstalling
the operating system however carefully the configuration was backed up — which is
the point of a keyring and the opposite of what is wanted.

So the key comes from a passphrase the user carries. Nothing in the file depends
on this machine: copy it to a fresh install, type the passphrase, and the
credentials are there. scrypt for the derivation, because a passphrase is
low-entropy and a memory-hard function is what makes guessing it expensive;
AES-256-GCM for the contents, with the header authenticated too — otherwise an
attacker could weaken the cost parameters and the file would accept the result.

The split is enforced rather than remembered. `drives.json` holds settings and
the *names* of fields that have secrets; the values are only ever in the
encrypted store. A save that would need to write a secret while the store is
locked fails rather than degrading, and a config assembled without one comes back
empty rather than partial — connecting with a blank password fails in a way that
looks like a wrong one, and on some backends succeeds as an anonymous user.

## Optional dependencies

**Twelve features depend on libraries that may not be installed, and all twelve
follow the same shape**: found quietly at configure time, compiled behind a
define, and reporting themselves unavailable at run time rather than failing to
build. A missing optional library must never stop Mole being built, and it must
never produce a control that does not work — the feature is absent, not broken.

That shape is one CMake function, `mole_optional_dependency()` in
[cmake/MoleOptionalDependency.cmake](cmake/MoleOptionalDependency.cmake). It
finds the library, prints one line, adds the define, and links what was found.
Before it there were six shapes for eleven rows: one find that warned rather than
reported, two that printed nothing at all when they succeeded, three that passed
`target_link_directories()` and two that did not, and one define that was PRIVATE
where the rest were PUBLIC.

**The line it prints is an interface.** `scripts/feature-summary.sh` holds a
release build to those lines, the release workflow refuses to publish an artefact
that is missing one, and `scripts/configure-summary.sh` prints them in all three
CI jobs so whoever reads a red run can see what the machine did not have. A row
that only speaks when it is *absent* cannot be checked that way, which is what
had happened to Qt Pdf and Qt Multimedia.

| Feature | Needs | Without it | Define |
|---|---|---|---|
| Parquet preview | Arrow and Parquet | No `mole-parquet.so` is built. At run time the same answer comes from a module that is absent or will not load: `ParquetTable::isSupported()` is false, the provider declines, and a `.parquet` falls through to the information viewer | the `mole_parquet` module target, loaded at run time rather than linked — see ADR-0106 |
| Text in images and image search | ONNX Runtime, the pinned release `scripts/fetch-onnxruntime.sh` fetches | No `mole-vision.so` is built. At run time the same answer comes from a module that is absent or will not load: `visionModule::isAvailable()` is false, no model can be opened, and `mole --plugins` says why | the `mole_vision` module target, loaded at run time and carrying the runtime beside it — see ADR-0111 |
| Terminal | libvterm | the built-in parser handles line-oriented output and the panel says "basic mode" rather than drawing a full-screen program wrongly | `MOLE_HAVE_VTERM` |
| Git state | libgit2 | `Repository::isSupported()` answers no: no band, no markers, and a folder inside a checkout looks like one that is not | `MOLE_HAVE_GIT2` |
| Duplicate scan head | xxhash | the first-stage filter hashes with SHA-256 — slower, and every bit as correct, because a filter only has to be consistent | `MOLE_HAVE_XXHASH` |
| Credential store | OpenSSL | the store refuses to hold anything rather than writing secrets in the clear | `MOLE_HAVE_OPENSSL` |
| Document preview | Qt Pdf | PDFs open in the information viewer instead of a frame nothing can fill | `MOLE_HAVE_QTPDF` |
| Video preview | Qt Multimedia, and its QML module | videos open in the information viewer; the library and the module are two packages and either can be absent alone | `MOLE_HAVE_MULTIMEDIA` |
| Archive drives | libarchive | the archive plugin is not built, so archives are not offered as drives at all | `MOLE_HAVE_ARCHIVE` |
| Network drives | libcurl and OpenSSL | the network plugin is not built: no sftp, ftp, s3 or webdav, absent from the list rather than offered and failing | — (gates the plugin) |
| Windows shares | libsmbclient | smb drives are absent. `MOLE_WITH_SMB=OFF` says the same thing on purpose: libsmbclient is GPL-3.0-or-later, so the self-contained artefacts are built without it ([ADR-0094](docs/adr/0094-smb-in-the-self-contained-artefacts.md)) | `MOLE_HAVE_SMB` |
| NFS exports | libnfs | nfs drives are absent | `MOLE_HAVE_NFS` |

Two rows carry a `MOLE_WITH_` switch — `MOLE_WITH_GIT2` and `MOLE_WITH_SMB` —
which makes a machine that *has* the library build the way a machine without it
does. That build is the one nobody would otherwise try until a contributor hit
it, and for SMB it is also what the licence asks. A switch that is off prints a
different line from a library that is missing, because they are different
answers: one is a decision this build took, the other is something somebody could
install. The rows found with `find_package` need no switch of their own —
`-DCMAKE_DISABLE_FIND_PACKAGE_Arrow=ON` is CMake's own, and `make packages` uses
it. [ADR-0097](docs/adr/0097-one-shape-for-every-optional-dependency.md) records
the decision and what was considered instead.

**Everything else is Qt, which is not optional.** Arrow's headers must come
before any Qt header: Arrow declares a parameter named `signals`, and Qt's macro
of that name expands to `public:`.

## Deliberate gaps

**Where Mole stops is one rule, written down once**:
[ADR-0051](docs/adr/0051-mole-is-for-files-not-a-client-of-what-holds-them.md).
Mole reads files and operates on them, and its ambition on the reading side is
maximal — including facts that come from the system underneath. It is not a client
of those systems: the line is at the first thing that writes into one. The question
that decides a new case is *does this require Mole to model another system's
domain?* The gaps below are instances of it, not separate opinions.

- Writing into archives. It means rewriting the container — a different feature
  with different failure modes.
- FUSE. Mounting into the kernel does not port to Windows, and the internal
  abstraction already gives identical operations on every drive.
- Full-text search over the index. `instr()` over an indexed column is fine at
  the current scale; FTS5 is the upgrade path and needs no API change.
- **Translation.** The interface is English and is not wrapped for translation:
  there is no `tr()` in the C++ and no `qsTr()` in the QML, and adding either to
  one string would be worse than none -- a window half in the reader's language
  is harder to use than one consistently in a language they can look up. Sizes,
  dates and numbers go through `QLocale`, so they follow the machine: a Polish
  locale reads "wtorek, 10 marca 2026" beside an English column heading, and that
  is deliberate rather than an oversight. What would change this is somebody
  wanting to do the work, and it is a change of shape rather than a sweep of
  strings -- every string on screen is a literal today.
