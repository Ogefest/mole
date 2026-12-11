# ADR-0115: The release gate runs the suite on the baseline Qt

- **Date:** 2026-12-11
- **Status:** Accepted

## Context

`make release` runs every tier on the machine it is typed on: the fast tier, the
live tier and the heavy tier. That machine has Qt 6.8. The project requires Qt
6.4, and the release workflow builds the tarball on Ubuntu 24.04, whose Qt is
6.4.2. So nothing before the tag asks whether the tree builds on the Qt that the
release is built with.

v0.1.6 showed what that costs. Thirty-six commits went out together, the gate
passed them all, and the tag was pushed. The workflow then stopped in its fast
tier because `QByteArrayView::left()` was added in Qt 6.5 ([MOLE-503]). A test
whose margin held on 6.8 and not on 6.4 was waiting behind that error. A tag run
cannot be fixed from main, because a re-run uses the workflow and the tree from
the tag, so the version was burned and the fix went out as 0.1.7.

The fast-tier workflow on every push would have caught it, but only once the
commits were pushed. The gate pushes the commits and the tag in one go at its
end, so that check runs too late to stop anything.

## Decision

**The gate builds the tree and runs the fast tier on the baseline Qt, in a
container, after the local suite and before the live tiers.**

- `scripts/baseline-qt.sh` builds an image from the Ubuntu that the release
  workflow's `runs-on` names. It installs the packages that the workflow's
  "Install what the artefact is built from" step installs, read out of the file.
  It adds only what a hosted runner has without being asked: cmake, git, curl,
  python3 with yaml, and sudo. The image is kept and tagged by what went into it,
  so a later run starts at the build.
- The work tree is copied in, built from scratch as an account that is not root,
  and run through `make onnxruntime` and `make test`. Nothing is written back.
- No docker is a refusal (exit 3), and so is a red suite. Like the live tiers,
  this step has no bypass.
- `make test-baseline` runs the same thing on its own.

## Alternatives considered

- **Push to a branch and wait for CI before tagging.** The machine is the right
  one, but the gate would then depend on GitHub answering, and a release would
  publish commits to a branch before it had decided to release them. The gate is
  local on purpose ([MOLE-119]).
- **Develop against Qt 6.4.** That moves the problem rather than closing it. The
  author's machine is the one that runs the live tiers, and its distribution
  decides its Qt.
- **A compile-time guard such as `QT_DISABLE_DEPRECATED_UP_TO`.** Qt offers a
  switch that hides *old* API and none that hides *new* API, so nothing in the
  compiler can stand in for the older headers.
- **Copy the package list into the script.** That is a second list, and a package
  added to the workflow for a new feature would be missing here without anyone
  noticing. A machine built from a drifted list still builds, and answers a
  question about some other machine. `tests/scripts/tst_BaselineQt.sh` holds the
  extraction to the real file.
- **Keep a build directory between runs.** It would be faster, and it would also
  be a way of not asking the question, because an object file built under one set
  of headers is not evidence about another.

## Consequences

- The gate needs docker. `make appimage`, the .rpm and the Parquet module already
  need it, so this is not a new kind of dependency.
- A release takes roughly half an hour longer: a full build and the fast tier,
  with the package install only on the first run after the list changes.
- Arrow is installed in the workflow from Apache's own repository, and that step
  is not reproduced here. So the Parquet module is not built in the container,
  and its cases say so. The Parquet reader's code is not compiled against Qt 6.4
  before the tag.
- The image is a moving tag, `ubuntu:24.04`, as the runner's image is. If the
  runner moves to another Ubuntu, `runs-on` changes and this follows it.

[MOLE-119]: ../../CHANGELOG.md
[MOLE-503]: ../../CHANGELOG.md
