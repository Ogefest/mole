# ADR-0117: Mole runs once per user session

- **Date:** 2026-12-19
- **Status:** Accepted

## Context

Starting Mole while it was running started a second, complete one: a second
window, a second plugin host, a second update check, and a second set of handles
on everything in `AppDataLocation` -- the index databases, the session, the
stores. What somebody means by clicking the launcher again, or typing `mole` in a
terminal they forgot about, is "show me Mole". Nothing in the tree checked
(MOLE-508).

## Decision

**One Mole per user session, and a second launch hands over to the first and
exits with 0.** `src/app/SingleInstance` holds it:

- A `QLocalServer` in the running Mole, a `QLocalSocket` in the new one. The name
  is `$XDG_RUNTIME_DIR/mole.socket` when that is set, and otherwise a name carrying
  a hash of the user, so two users on one machine each have their own Mole.
- The new one sends one small versioned message -- its arguments, its
  `XDG_ACTIVATION_TOKEN` and `DESKTOP_STARTUP_ID` -- and waits two seconds for an
  acknowledgement. No answer means a hung Mole: it says so on stderr and exits 1
  rather than starting a second one.
- "Is anybody there, and if not it is me" is serialised by a `QLockFile` beside
  the socket, held from the check until the running Mole listens. A launch that
  arrives in between waits for it rather than deciding it is first too.
- A socket left behind by a Mole that was killed is removed once a connection to
  it has failed under the lock.
- On receipt the running Mole un-minimises its window, keeping it maximised if it
  was, puts the token back into its environment, and raises and activates it.

The order in `main()`: `--version` before anything is built, as before;
`--plugins` and `--diagnostics` skip the check, because they are how a running
install is inspected; then the check, before `AppController::initialise()`, so a
launch that hands over never opens a database; then the window; then `listen()`,
so there is a window to bring forward. `MOLE_ALLOW_SECOND_INSTANCE=1` skips the
check, for development.

The arguments are carried and not yet acted on. Opening a path in the running
window is a later change, and the message is versioned so that it needs no new
protocol.

## Reason

**A lock file alone** says somebody is running and cannot bring their window
forward, and a stale one after a crash needs the same PID check `QLockFile`
already does.

**D-Bus** (`org.freedesktop.Application`, or a unique bus name) is the Linux
desktop's own answer and does the activation token properly, but it is Linux
only. Windows and macOS would need a second mechanism, and Qt Network, which
provides the local socket on all three, is already linked for the update check.

**`QtSingleApplication`** and its descendants are third-party code doing exactly
this, as a dependency for roughly two hundred lines.

## Consequences

- A second launch costs one connection and exits in milliseconds, before any
  store is opened.
- A Mole that hangs makes the next launch fail loudly rather than start beside
  it; killing the hung one is the fix, and the next launch then cleans up after it.
- Focus on Wayland depends on the compositor accepting a token handed on from
  another process, which has not yet been watched on a real session; `TODO.md`
  records it.
- Two Moles side by side, against different profiles, now need
  `MOLE_ALLOW_SECOND_INSTANCE=1`.
