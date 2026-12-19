# What Mole does today

The full list, feature by feature. The [user guide](guide/README.md) shows each of them in use.

- **Virtual drives.** Local disk, an in-memory scratch space and read-only
  archives (zip, tar, 7z, ...) are all mounts of the same `IFileSystem`
  interface. Activating an archive mounts it and browses inside.
- **Tabs as workflows.** Browser (single pane, dual pane, a grid of icons or a
  gallery of thumbnails), search, previews, reports and the rest — each a
  separate feature, opened from the same menu.
- **Filter by typing.** Start typing in a listing and it narrows to what you
  typed — no shortcut, no storage access. A search that walks the tree is a
  separate tab on `Ctrl+F`.
- **One search, asked a dozen ways.** A name as text, a shape or an expression;
  a path; a size; dates typed the way people say them (`last 7 days`, `>30d`);
  what a file *is* rather than what it is called; folders to skip; and the text
  inside the files themselves. Where to look is a field — this folder,
  everywhere indexed, or a path — and a query line above the form is the same
  query seen twice, so `report ext:pdf size>10M` is the whole of it.
- **Preview with F3.** Source code coloured for twenty-odd languages, Markdown
  rendered, images, video paused at its first frame, CSV/TSV, SQLite databases and
  Parquet files as a grid with filtering and copyable cells, and the bytes of
  anything else. What a file *is*
  comes from what is in it rather than from its name, so a `Dockerfile` opens as
  a coloured Dockerfile. Every viewer has a details panel: a photograph's camera
  and exposure, a document's author, a video's codecs, an audio file's tags. A
  file of any size opens at once — only the part being shown is ever read. Left
  and right step through the folder.
- **Commander-style file operations.** Copy and move between panes with F5/F6,
  across *any* two drives; rename, create and delete with F2/F7/F8. Every one of
  them is also in the Operations menu, the palette and the ribbon, so a pointer
  reaches them as well as the keys.
- **Dragging in and out.** Files leave a listing by pointer into anything that
  takes files, and arrive the same way into the folder a pane is showing —
  always as a copy, asking before it overwrites a name. A row that is not on
  this computer is fetched first, so an archive and a bucket can be dragged out
  of too.
- **Git state, read and never written.** A folder inside a checkout says which
  branch, how far it is from what it tracks, what the last commit was and how much
  has changed; the rows carry git's own letters, and a folder says when something
  inside it has changed. Refreshed when an operation writes or when you commit from
  the terminal panel. Local drives, and it needs libgit2 — without it Mole behaves
  exactly as it did before. Mole shows git state and does not change it.
- **A ribbon, if you want one.** View → Ribbon lays every command out as a row of
  labelled buttons, a tab per menu heading — the same commands as the menu, drawn
  from the same place, with icons that follow the theme. Off by default, and it
  folds to its tab row.
- **Full keyboard control.** Arrows, Enter, Insert to select, function keys for
  operations. Enter hands a file to the desktop's default application.
- **Background everything.** Listing, scanning and searching run on a thread
  pool with progress and cancellation. The UI thread never touches storage.
- **A file index.** Scan a tree once, then search it instantly without going
  back to the disk (or the network). A scan can also record what each file says
  about itself — a camera, an author, a duration — and list what is inside the
  archives it meets; the contents themselves are deliberately never indexed. A
  folder with an indexed subfolder is answered by both at once, and every row
  says whether it is what is on disk now or what a scan remembered. Re-scans keep
  what has not changed, and a folder can be put on a clock at any interval. The
  *Indexes* tab lists every index there is — how old each one is, what kind of
  scan built it, whether anything is keeping it fresh — and is where one is
  rescanned, stopped or thrown away.
- **Thumbnails, and a gallery to put them in.** Pictures, PDF first pages and
  video frames, made off the UI thread, a few at a time, only for what is on
  screen, and cached in memory and on disk. On a drive that is not local the
  thumbnail a camera wrote into the file is read instead of the file — kilobytes
  rather than megabytes — and anything past a ceiling is left alone.
- **Sessions.** Open tabs, their folders, their layout and the window's own
  size come back after a restart. Each tab kind decides what it remembers,
  plugins included.
- **Drives and bookmarks.** The sidebar lists what the machine actually has
  mounted — with how full each one is, amber past three quarters and red past
  nine tenths — plus the places you saved yourself. Drives with no meaningful
  capacity simply show a name.
- **Directory reports.** Analyse one folder or several, each with its own
  history, and diff any run against an earlier one.
- **Jobs on a clock.** Put a report on a repeat and it runs in the background,
  including catching up on a run missed while the machine was off. A tracking
  tab (`Ctrl+Shift+J`) shows every attempt and puts failures first.
- **Sync between any two drives.** Update, mirror or fill gaps, with filters and
  a dry run that is the real plan with the last step withheld.
- **Duplicate detection.** Four strategies, staged so the expensive comparison
  only ever sees what the cheap ones could not rule out.
- **Bulk rename.** Composable operations with a live preview, and a batch that
  would collide is refused rather than half-applied.
- **File sets.** A hand-built list of files across any number of drives that
  every operation accepts exactly as it accepts a selection.
- **A terminal panel.** A shell for the folder you are looking at, along the
  bottom of the window.
- **Network drives.** SFTP, FTP and FTPS, S3, WebDAV, SMB and NFS, each configured
  from a short form the backend itself describes. One S3 engine serves AWS, Backblaze
  B2, MinIO, Ceph, Wasabi and R2 — the endpoint and the addressing style are just
  fields. A Windows or NAS share and an NFS export are reached in-application, with
  no mount and no root. They ship as a loadable plugin, and further backends arrive
  the same way.
- **Credentials encrypted and portable.** Passwords live in an AES-256-GCM store
  keyed by a passphrase you choose, never in the settings file. It is not tied to
  this machine: back up the configuration and the same passphrase opens it on a
  fresh install. The encryption is what protects the file at rest on every
  platform; on Unix it is `0600` as well, and on Windows it is whatever ACL the
  file inherits from your profile directory, which Qt cannot narrow further.
- **A plugin API** with a loadable-shared-library path, used by the shipped
  archive and network plugins.
