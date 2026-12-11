# ADR-0114: A bundle carries what Mole uses, and every library in it has a licence on record

- **Date:** 2026-12-11
- **Status:** Accepted

## Context

The tarball and the AppImage are built by copying the build machine's libraries
in beside the application. What they carry was decided by two things nobody chose
on purpose:

- **Whole directories of Qt.** `scripts/make-bundle.sh` copied every QML module
  Qt had installed, and every plugin in each plugin group it named. Ubuntu splits
  QML modules into packages and installs few; AlmaLinux 9, where the AppImage is
  built, installs all of them. So the published 0.1.5 AppImage carried Qt Quick 3D,
  Qt Quick Timeline and the Qt Shader Tools behind them. Qt offers those under
  GPL-3.0 or a commercial licence and never under the LGPL. Mole is Apache-2.0, and
  nothing in it loads any of them. The SQL plugin group brought the MySQL,
  PostgreSQL, ODBC and Firebird drivers, and their clients brought Kerberos, LDAP
  and SASL with them, though Mole opens only SQLite.
- **The dependency walk.** It collects whatever those copies need, which is a
  property of the distribution rather than of Mole. That is how v0.1.0 went out
  with libx264 and libx265 inside it ([MOLE-322]).

`scripts/licence-check.sh` said "Compliant." about all of it. Every question it
asked was about Qt: whether Qt is linked dynamically and stays replaceable, and
whether the modules the *build* asks for are LGPL. A bundle carries about two
hundred libraries that are not the build's own Qt modules, and nothing asked
what they were licensed under.

## Decision

**A bundle copies what Mole uses, not what the machine has.**

- The QML modules come from `scripts/qml-modules.sh`. It starts from the imports
  in Mole's own `.qml` files and follows each module's `qmldir` (`import` and
  `depends`, not `optional`) and the imports in that module's own `.qml` files. A
  directory with no `qmldir` stands for the modules beneath it, which is what Qt
  6.4's built-in `QtQml` needs. Only those modules' own directories are copied.
- The SQL driver group keeps `libqsqlite.so` and nothing else.

**Every library a bundle carries has a licence on record, and the check refuses
the rest.**

- `scripts/bundled-licences.txt` holds one line per library or group: a path glob
  from the artefact root and the SPDX identifier the library is taken under. In
  the glob, `*` stays within one directory, so `usr/qml/QtQuick/*` is the QtQuick
  module's own files and not `QtQuick/Timeline`'s.
- `licence-check.sh` finds every shared object under a bundle's `usr/`, apart from
  Mole's own plugins and modules. Each one must match a line, and that line's
  licence must be in the script's `LICENCES_ABSORBED`: permissive licences, the
  LGPL, and the GPL with the linking exception or the GCC runtime exception. A
  library with no line fails. A library whose line names another licence also
  fails, with the licence named. The known offenders are listed under their real
  licences for exactly that reason: the codec libraries, libsmbclient and the
  GPL-only Qt modules.
- Qt's modules are listed one by one and never as `libQt6*`, because Qt is not one
  licence.

## Alternatives considered

- **A blocklist of known GPL libraries.** This is what the bundler had for the
  codec stack, one name at a time. A blocklist passes everything nobody has
  thought of, which is how the Qt Quick 3D modules went out. The QML module and
  Qt module rules in the same script were blocklists once and were made allowlists
  for the same reason (MOLE-355).
- **Reading licences off the machine** — `/usr/share/doc/*/copyright` on Debian,
  `rpm -q --qf %{LICENSE}` on AlmaLinux. These give different answers in different
  formats on each of the three build machines, and the question would end up
  depending on how a distribution's packager wrote a field. A table in the
  repository is reviewed like code and gives one answer everywhere.
- **Copying the whole qml directory and deleting the GPL modules from it.** That
  is still a blocklist, and it also leaves every unused LGPL module in the
  artefact. Copying only what is used makes the AppImage smaller as well as clean.
- **Running Qt's `qmlimportscanner`.** It does this job properly, but it is a
  development tool that the tarball's Ubuntu runner does not install under one
  package name, and the walk it would replace is forty lines that can be tested
  with a made-up module tree.

## Consequences

- A library that appears in a bundle for the first time, from a new dependency or
  a distribution change, fails the build that produced it, and `make bundle`
  fails with it. Somebody looks up its licence and adds a line, or keeps it out.
  The release workflow runs the same check, so this can fail a release run. That
  is the point, but it means a new runner image deserves a `make bundle` before
  it builds a tag.
- The table holds the union of three machines (Ubuntu 24.04, AlmaLinux 9 and a
  developer's Debian), so it lists some libraries a given artefact does not
  carry. A line that matches nothing costs nothing.
- The 0.1.5 AppImage is the last artefact that carried the GPL-only Qt modules. The
  v0.1.0 tarball and AppImage, which carried the codecs, were taken down from the
  release page at the author's decision; the tag and its notes stay.

[MOLE-322]: ../../CHANGELOG.md
