# ADR-0116: An archive's password is held in memory by the open archive

- **Date:** 2026-12-19
- **Status:** Accepted

## Context

Mole writes password-protected zips (`Operations → Compress…`, AES-256, see
ADR-0007) and could not read one back. `ArchiveFileSystem` opened every archive
with libarchive and never offered it a passphrase. Nothing above it could supply
one either: a mount is built from a config, and the window had no way to ask. A
zip encrypts the contents of its members and not their names, so the archive
listed as usual and the first read of a member failed as `IoError` "Cannot read",
which is what a damaged file says (MOLE-506).

Three facts shaped the answer:

- **libarchive decrypts zip and nothing else.** Measured with 3.7.4: a zip with
  ZipCrypto or WinZip AES decrypts once a passphrase is added; an encrypted 7z
  answers "the file content is encrypted, but currently not supported" with any
  passphrase, and a 7z made with `-mhe` cannot even be listed.
- **A member is read by more than one libarchive handle.** A stream format cannot
  seek, so the member reader opens the archive again from the start to go
  backwards. The passphrase has to be offered every time, not once.
- **Reads happen on worker threads, and a scan reads with nobody watching.** The
  thread that fails a read is the wrong place to ask a question.

## Decision

**The passphrase belongs to the mounted archive and lives only in its memory.**
`IFileSystem` gains two calls, both defaulted for every other drive:

- `needsPassphrase(target)` — whether reading `target`, or anything under it,
  needs a password the drive has not been given. Non-blocking: an archive that
  has not been listed yet, or is being listed, answers no.
- `supplyPassphrase(text)` — checked against the smallest encrypted member and
  refused with `PassphraseWrong` if it does not decrypt it; kept if it does.

`VfsError` gains `PassphraseRequired` and `PassphraseWrong`, which are neither
damage nor an unreachable drive. A read of an encrypted member with no password
fails at `openRead()` with the first, so the reason reaches the caller rather
than arriving as a read error later. An encrypted 7z or RAR answers
`NotSupported`, and `needsPassphrase()` is false for it, because asking would be
asking for nothing.

**The window asks before a read the user started, once per archive.**
`AppController::whenReadable()` stands in front of `F3`, opening a file and an
`F5` copy: if anything about to be read needs a password, it emits
`archivePassphraseRequested`, holds what was waiting, and carries it out when the
dialog's answer is accepted — the same shape as a drive waiting on the credential
store (ADR-0031). A wrong password is refused inside the dialog; backing out drops
what was waiting and leaves the archive browsable. A scan never asks: it lists
names, which a zip leaves in the clear, and never reads an encrypted member.

The password is never written anywhere: not into the mount's config that a
session restores, not into the credential store, not into a log line or an error
message. The logging wrapper records that one was offered and not what it was.
After a restart an archive asks again.

## Reason

**Asking when a read fails** was the first shape considered, and it is the wrong
place twice over. A copy of two hundred files would fail two hundred times on a
worker before anything could ask, and every reader in Mole — eleven preview
readers, the launcher, the transfer — would need to learn a new error and route
it back to a dialog. Asking before the read needs one check at three entry points.

**A passphrase callback in libarchive** (`archive_read_set_passphrase_callback`)
would call back on whichever worker thread is reading, which cannot open a dialog
and must not block on one.

**Keeping it in the credential store** would make an archive's password outlive
the archive and sit beside drive secrets the store was designed for. Nobody asked
for it, and it is a separate decision that can be made later without changing
this one: the store would only become another source for `supplyPassphrase()`.

**Putting it in the mount config** would have it written to the session file on
the next save, in the clear.

## Consequences

- An encrypted zip made by Mole or by another tool opens with its password, and
  is asked for once per archive per session.
- A read that is already on a worker — a preview reached by moving through files
  inside the preview tab, a background job — still fails with
  `PassphraseRequired` rather than asking; its message says why.
- A password is checked against one member. A zip whose members use different
  passwords is rare enough to accept: the others fail as *wrong password*.
- Every wrapper around a drive must forward the two calls, which is what
  `VersionGuard` and `LoggingFileSystem` do; a wrapper that does not makes every
  encrypted archive behind it one that can never be opened.
- Encrypted 7z and RAR stay unreadable, as a library limitation recorded in
  `TODO.md`.
