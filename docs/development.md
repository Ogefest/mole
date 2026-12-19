# Developing Mole

How the tree is laid out, how to extend it, and how to find out what it is doing.

## Layout

```
src/core       VFS, tasks, event bus, index      (headless, QtCore + QtSql + QtConcurrent)
src/sdk        the published plugin API
src/host       plugin loader and registries
src/ui         list models and controllers       (headless)
src/plugins    built-in features + archive plugin
src/app        main() and the QML shell
src/tools      mole-tasks, the console runner       (no GUI)
tests          one binary per unit, plus an integration suite
tests/scripts  the shell scripts, run against a stub ssh
```

## Extending it

- [`ARCHITECTURE.md`](../ARCHITECTURE.md) — how the pieces fit and why.
- [`docs/WRITING_PLUGINS.md`](WRITING_PLUGINS.md) — adding a drive, a tab, a
  viewer, a reader, a thumbnailer or a menu entry, and where a plugin is built.

The extension points — seven on `PluginRegistry`, two through `PluginServices`:

| To add | Implement |
|---|---|
| a drive (SFTP, S3, WebDAV, SMB, NFS, a git forge) | `IFileSystemFactory` + `IFileSystem` |
| a tab (duplicates, analytics, bulk rename) | `IFeature` + `FeatureController` |
| a viewer (PDF, SQLite, Parquet, bytes) | `IPreviewProvider` + `PreviewController` |
| what a file says about itself (EXIF, tags) | `IMetadataReader` |
| a small picture of a file | `IThumbnailer` |
| a menu entry under File / View / Operations / Workflows / Bookmarks / Help | `MenuAction` |
| packing files into one file, and the kinds it can write | `IArchiver` |
| a step a chain can be built from | `ChainRegistry`, via `services().chains` |
| work repeated on a schedule | `Scheduler`, via `services().scheduler` |

Built-in functionality is registered through the identical `PluginRegistry`
that third-party code uses, so the API cannot quietly rot.

**Anything a user can do is an action.** A feature that adds something to do
registers it as a `MenuAction`, with an `enabled` predicate, an `icon` from the
bundled set and a `group` — and that one registration puts it in the `F4` menu,
the palette and the ribbon at once. A key handled in a view, or a button in a
tab, is not enough on its own: that is how rename, copy, move and delete spent
years as `F2` `F5` `F6` `F8` and nowhere a pointer could reach. Bind the key
where the window binds keys, have it run the action, and let the menu read the
key from the binding. Three checks hold this — every key a view handles is
either movement or an action (`tst_QmlConventions`), every entry has an icon and
a group (`tst_AppIntegration`), and the ribbon, the menu and the palette offer
the same actions (`tst_Ribbon`) — and each says what to do when it fails. See
[ADR-0118](adr/0118-actions-have-icons-from-a-bundled-set-and-belong-to-groups.md).

## Environment variables

| Variable | Effect |
|---|---|
| `MOLE_PLUGIN_PATH` | extra directories to search for plugins (`:`-separated) |
| `MOLE_INDEX_PATH` | where the SQLite index lives, instead of the user profile |
| `MOLE_PREFERENCES_PATH` | where the preferences file lives, instead of the user profile |
| `MOLE_THUMBNAILS_PATH` | where the thumbnail cache's disk tier lives, instead of the user profile |
| `MOLE_SESSION_PATH` | where the open-tabs file lives, instead of the user profile |
| `MOLE_BOOKMARKS_PATH` | where the bookmarks file lives, instead of the user profile |
| `MOLE_ANALYSIS_PATH` | where saved reports live, instead of the user profile |
| `MOLE_SCHEDULE_PATH` | where the job schedule lives, instead of the user profile |
| `MOLE_CHAINS_PATH` | where saved chains live, instead of the user profile |
| `MOLE_ALERTS_PATH` | where watched metrics live, instead of the user profile |
| `MOLE_SETS_PATH` | where file sets live, instead of the user profile |
| `MOLE_SECRETS_PATH` | where encrypted credentials live, instead of the user profile |
| `MOLE_REMOTES_PATH` | where configured drives live, instead of the user profile |
| `MOLE_LOG_PATH` | where the session log is written, instead of the user profile |
| `MOLE_STAGING_DIR` | where a payload is staged while it is written, instead of the temporary directory |
| `MOLE_UPDATE_MANIFEST` | where to ask what the newest release is, instead of the published manifest |
| `MOLE_LOG` | what to record in detail: `task`, `drive`, `net`, `curl`, `update`, `store`, `model`, or `all` |
| `MOLE_PASSPHRASE` | unlocks the credential store for `mole-tasks`, which has nobody to ask |
| `MOLE_ALLOW_SECOND_INSTANCE` | `1` starts another Mole even when one is running, instead of bringing that one to the front — for development, with the `*_PATH` variables above pointing it at a profile of its own |
| `MOLE_SCREENSHOT_DIR` | where `tst_Walkthrough` writes its pictures |

## When something goes wrong

Every run writes a session log next to the rest of the profile, keeping the previous
run alongside it, and a crash puts its backtrace in the same file. It records what
the application said, which for an operation that misbehaved is usually not enough —
so `MOLE_LOG` turns up the detail by subject, into the same file:

```sh
MOLE_LOG=net,curl mole      # every network transfer, and libcurl's own account of it
MOLE_LOG=task,drive mole    # what every job did, and every operation on every drive
MOLE_LOG=update mole        # whether it looked for a newer release, and what it decided
MOLE_LOG=store mole         # a settings file that could not be written, or could not be read
MOLE_LOG=model mole         # the list of models, every download, and why vision is or is not available
MOLE_LOG=all mole           # all of them
```

`task` and `drive` are written in one place each and so cover every job and every
drive, including ones a plugin brings. Credentials in header lines are redacted: a
log is a thing people send to each other.

## Testing the network backends against a real server

The network backends carry conformance tests that talk to an actual server, and
they skip themselves when there is nothing to talk to — so `make test` is green on
a machine with no account, and no credential is ever committed. To run them, put
an account in the environment:

```sh
export MOLE_TEST_SFTP_HOST=… MOLE_TEST_SFTP_USER=… MOLE_TEST_SFTP_PASS=…
export MOLE_TEST_SFTP_KEY=…   # a key-only login, which is a different path in
export MOLE_TEST_FTP_HOST=…  MOLE_TEST_FTP_USER=…  MOLE_TEST_FTP_PASS=…
export MOLE_TEST_S3_KEY_ID=… MOLE_TEST_S3_SECRET=… MOLE_TEST_S3_BUCKET=…
export MOLE_TEST_S3_REGION=… MOLE_TEST_S3_ENDPOINT=…
export MOLE_TEST_WEBDAV_URL=… MOLE_TEST_WEBDAV_USER=… MOLE_TEST_WEBDAV_PASS=…
export MOLE_TEST_SMB_HOST=… MOLE_TEST_SMB_SHARE=… MOLE_TEST_SMB_USER=… MOLE_TEST_SMB_PASS=…
export MOLE_TEST_SMB_DOMAIN=…  # only where the server wants one
export MOLE_TEST_NFS_HOST=… MOLE_TEST_NFS_EXPORT=…   # an export, and no account: NFS
                                                     # trusts the client's own uid
make test
```

**One thing to know before running them that way, because the failure does not look
like what it is.** Those suites run under CTest's 180-second limit like everything
else in `make test`, and a conformance suite against a real server over a real link
exceeds it — `tst_SftpFileSystem` does. What you see is a suite killed part way,
which reads as a flaky test rather than as a limit being hit. Raise it for the run:

```sh
ctest --test-dir build/debug --timeout 900 -R 'FileSystem' --output-on-failure
```

or run the suite's binary directly, which is what the project's own live tier does
— `scripts/testbed/test-live.sh` runs each one as its own process for exactly this
reason, and reports a suite that skipped as *not green*, because a suite that never
met the server is not a pass.

Each suite works under a uniquely named directory or key prefix and removes it
afterwards, so it is safe to point at a bucket or share that holds real files.
`MOLE_TEST_SFTP_BASE`, `MOLE_TEST_FTP_BASE`, `MOLE_TEST_SMB_BASE`,
`MOLE_TEST_NFS_BASE` and `MOLE_TEST_FTP_PORT` override where it works and how it
connects. Use a throwaway account: these are test credentials
in a shell history.

One more of the same shape, and it is a path rather than an account.
`MOLE_TEST_SNAPSHOT_PATH` points at a folder inside a filesystem that exposes its
snapshots — set it and `tst_LocalSnapshots` checks that a real snapshot directory
behaves like the ordinary directory the whole feature assumes it is. Everything
else about earlier versions is held against a temporary tree in the same shape, so
the suite is green on a machine that has never taken a snapshot.

## The scale tier

`make test-heavy` is the same thing at a size that hurts: gigabytes each way,
between local disk and every configured backend, with the payload verified byte
for byte against what belongs at each offset. It asserts more than "the copy
worked" —

- **peak temporary space**, which is the check that would have caught staging
  before it became a wall (see [ADR-0014](adr/0014-remote-files-stream-rather-than-stage.md));
  a copy that streams needs room for a chunk, one that stages needs room for the
  whole file, and nothing else tells them apart
- **resident memory and file descriptors**, so a leak shows up here rather than
  after eight hours of somebody's backup
- **throughput per run**, recorded to a file, so a regression in speed is as
  visible as one in correctness

It asks the test machine how much room each destination has rather than being
told, and a destination that cannot hold the payload is a **skip with the
reason** — filling a test machine's disk would take every other suite down with
it. `MOLE_TEST_HEAVY_BYTES` sets the size; the default is 10 GiB.

The SFTP and S3 suites also carry large-file tests, because that is where transfers
break and a few kilobytes prove nothing. SFTP puts 64 MB on the server and reads it
back; `MOLE_TEST_SFTP_LARGE_MB` changes the size, and `MOLE_TEST_SFTP_LARGE_PATH`
points it at a file that is already there, which writes nothing at all. S3 writes an
object past the part size so the upload is a multipart one, sized by
`MOLE_TEST_S3_LARGE_MB`.

## Roadmap

Backends: SFTP, FTP, S3, WebDAV, SMB and NFS all ship today. Google Drive, Dropbox
and OneDrive speak proprietary APIs and would each need a plugin of their own — see
[ADR-0011](adr/0011-network-drives-without-rclone.md).
Previews: DuckDB tables. PDF, SQLite, Parquet and video playback are done; so are
image metadata and audio tags, which read a header rather than linking `exiv2` or
`taglib` — a reader is handed a bounded prefix of a file that may be on a remote
drive, and neither library works that way. See
[ADR-0034](adr/0034-what-a-file-says-about-itself.md).

Cross-platform: Mole is written to be portable, but it has only ever been
configured, built and run on Linux. The platform-specific pieces found so far are
being worked through; see [TODO.md](../TODO.md) for where that stands.
