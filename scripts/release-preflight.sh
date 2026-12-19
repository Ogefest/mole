#!/usr/bin/env bash
#
# What the release gate needs from this machine, asked before anything long.
#
# The gate runs for about three hours, and what stopped it on 2026-12-19 was all
# knowable in the first minute: the testbed's machine was switched off, it then
# came back on another address, and $TMPDIR was a tmpfs too small for the heavy
# tier's payload -- each found after the build, the suite, the baseline Qt and
# the live tier had run. scripts/release.sh runs this first. See MOLE-550.
#
# Exit 0 when every check holds; otherwise 1, with one line saying what is wrong
# and what to do about it.
set -uo pipefail

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

refuse() { echo "$1" >&2; exit 1; }

command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1 \
    || refuse "docker is not available, and the baseline Qt and the packages are built in containers"
echo "docker answers"

[ -n "${MOLE_TESTBED_ADDRESS:-}" ] && [ -n "${MOLE_TESTBED_PASSWORD:-}" ] \
    || refuse "MOLE_TESTBED_ADDRESS and MOLE_TESTBED_PASSWORD are not set, and the live and heavy tiers need the testbed"

# The services themselves rather than a ping: a machine can answer and have a
# service down, and the tiers want every one. The address is never printed --
# check-services.sh names services, and its output is not passed on here.
if ! bash "$SOURCE/scripts/testbed/check-services.sh" >/dev/null 2>&1; then
    refuse "the testbed does not answer on every service -- is its machine switched on, and is it still at MOLE_TESTBED_ADDRESS? (DHCP can move it; scripts/testbed/check-services.sh says which service)"
fi
echo "every service on the testbed answers"

# The heavy tier writes its payload and a local copy of it side by side, under
# $TMPDIR, plus room for the build's own temporaries.
heavyBytes="${MOLE_TEST_HEAVY_BYTES:-$((10 * 1024 * 1024 * 1024))}"
scratchDir="${TMPDIR:-/tmp}"
neededKiB=$(( (2 * heavyBytes + 2 * 1024 * 1024 * 1024) / 1024 ))
freeKiB=$(df -Pk "$scratchDir" 2>/dev/null | awk 'NR == 2 { print $4 }')
[ "${freeKiB:-0}" -ge "$neededKiB" ] \
    || refuse "$scratchDir has $(( ${freeKiB:-0} / 1024 / 1024 )) GiB free and the heavy tier needs $((neededKiB / 1024 / 1024)) GiB -- point TMPDIR at a disk with room"
echo "$scratchDir has $((freeKiB / 1024 / 1024)) GiB free, of the $((neededKiB / 1024 / 1024)) GiB the heavy tier needs"
