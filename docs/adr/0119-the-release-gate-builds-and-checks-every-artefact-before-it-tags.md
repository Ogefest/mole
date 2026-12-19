# ADR-0119: The release gate builds and checks every artefact before it tags

- **Date:** 2026-12-19
- **Status:** Accepted

## Context

A release is cut by `make release` on the author's machine: it runs the suites,
writes the version, tags and pushes. The tag starts `.github/workflows/release.yml`,
which builds the .deb, the .rpm, the AppImage and the tarball, checks them, and
publishes. Whatever that workflow finds, it finds after the tag exists, and a tag
cannot be taken back: the version is burned and the next one is cut.

Four of the first nine tags went that way:

| Tag | What the workflow found |
|---|---|
| 0.1.1 | the AppImage did not start on a distribution it promised |
| 0.1.3 | a plugin was built and not packed |
| 0.1.6 | Qt 6.4 API the development machine's Qt 6.8 accepted (MOLE-503) |
| 0.1.8 | a file the AppImage's GCC 11, on AlmaLinux 9, would not compile (MOLE-549) |

After 0.1.6 the gate learned to run the suite on the baseline Qt in a container,
which closed one of the four. The other three are the same shape: a check that
existed, in the wrong place.

On the same day as 0.1.8 the gate also stopped three times on its environment,
each time an hour or more in: the testbed's machine was switched off; it came back
on another DHCP address, where the SSH host key was not known; and `$TMPDIR` was a
tmpfs too small for the heavy tier's payload. None of it was a fault in Mole, and
all of it was knowable in the first minute.

## Decision

**Every artefact is built and checked by the gate before it tags.** The checks the
workflow ran inline -- every plugin packed; the .deb installing and loading on
Debian 13, Ubuntu 24.04 and 26.04 and beside Apache's Arrow repository; the .rpm on
Fedora; the AppImage starting on Ubuntu 22.04 and 24.04 -- are one script,
`scripts/check-artefacts.sh`, which the workflow and the gate both run, so they
cannot drift. Each artefact is built where the workflow builds it: the .deb in
the Ubuntu 24.04 container the baseline Qt already runs in (`baseline-qt.sh
--deb`), with Apache's Arrow repository as the workflow has it -- a .deb built on
the machine that cuts the release names that machine's libraries and would not
install on 24.04 -- and the .rpm and the AppImage in their own containers, the
AppImage on AlmaLinux 9 with the GCC 11 that refused 0.1.8. The gate's new step
"the artefacts" then runs `make bundle`, that script, `make start-check` and
`make licence-check`, right after the baseline Qt and before the live and heavy
tiers, so a failure costs minutes rather than a version.

**The environment is asked first.** A new step, "the environment", right after the
tree: docker answers; the testbed's every service answers
(`scripts/testbed/check-services.sh`), with a message that names the two things
that went wrong -- the machine is off, or DHCP moved it; and `$TMPDIR` has room for
the heavy tier's payload and its copy. Each refuses in seconds, in words that say
what to do.

## Reason

- **Require the workflow to have passed on main first.** The workflow already runs
  on main for changes to the release path, and on 2026-12-19 that rehearsal caught
  the GCC 11 fault five hours before 0.1.8 was cut -- and nothing read it. Rejected
  as the mechanism, though it is worth doing by habit: it only runs for some paths,
  so most commits are never rehearsed, and a gate that depends on a remote run
  passing first is a gate that waits on a queue nobody controls.
- **Build with GCC 11 in the baseline container.** Catches 0.1.8 and nothing else:
  the AppImage container is where GCC 11 *is*, and building it there tests the
  artefact rather than a stand-in for it.
- **Do nothing and keep cutting the next version.** A burned version is cheap in
  numbers and expensive in what it says: a release page announced by `latest.json`
  that does not exist, and an author who cannot predict whether a release will
  land.

## Consequences

`make release` takes longer -- the packages are perhaps half an hour on top of three
hours of tiers -- and needs docker, which it already needed for the baseline Qt.
What the workflow can still find that the gate cannot is what only GitHub has: the
runner's network, its caches, and publishing itself.
