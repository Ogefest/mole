#!/usr/bin/env bash
#
# Every artefact the release workflow publishes, built and checked here, before
# the tag exists.
#
# The workflow builds them after the tag is pushed, and four of the first nine
# tags were burned by what it found: 0.1.1 an AppImage that would not start,
# 0.1.3 a plugin built and not packed, 0.1.6 Qt 6.4 API, 0.1.8 a file the
# AppImage's GCC 11 would not compile. Each artefact is built where the workflow
# builds it -- the .deb in the baseline Qt's Ubuntu container (it arrives here
# from scripts/baseline-qt.sh --deb), the .rpm and the AppImage in their own --
# and checked by scripts/check-artefacts.sh, which the workflow runs too. See
# MOLE-550 and ADR-0119.
#
# Usage: scripts/release-artefacts.sh DEB_DIR LOG_DIR
set -uo pipefail

MAKE="${MAKE:-make}"
debDir="${1:?the directory scripts/baseline-qt.sh --deb left the .deb in}"
logs="${2:?a directory for the logs}"
mkdir -p "$logs"

refuse() {
    echo "$1" >&2
    [ -n "${2:-}" ] && [ -f "$2" ] && tail -25 "$2" | sed 's/^/    /' >&2
    exit 1
}

echo "$MAKE bundle"
"$MAKE" bundle >"$logs/bundle.log" 2>&1 || refuse "the bundle does not build" "$logs/bundle.log"
bash scripts/check-artefacts.sh plugins >"$logs/plugins.log" 2>&1 \
    || refuse "the bundle is missing a plugin it built" "$logs/plugins.log"

echo "$MAKE rpm appimage, each in the container the workflow packs it in"
"$MAKE" rpm appimage >"$logs/packages.log" 2>&1 || {
    grep -E "error:|FAILED|Error [0-9]" "$logs/packages.log" | head -20 >&2
    refuse "the packages do not build"
}
ls "$debDir"/*.deb >/dev/null 2>&1 || refuse "the baseline Qt's container left no .deb in $debDir"
mkdir -p build/packages
cp "$debDir"/*.deb build/packages/

echo "the .deb and the .rpm, installed on clean systems"
bash scripts/check-artefacts.sh packages >"$logs/install.log" 2>&1 \
    || refuse "a package does not install and load on a clean system" "$logs/install.log"
echo "the AppImage, started on the oldest and newest distribution it promises"
bash scripts/check-artefacts.sh appimage >"$logs/appimage.log" 2>&1 \
    || refuse "the AppImage does not start on a distribution it promises" "$logs/appimage.log"
"$MAKE" start-check >"$logs/start.log" 2>&1 || refuse "an artefact does not reach a window" "$logs/start.log"
"$MAKE" licence-check >"$logs/licence.log" 2>&1 || refuse "the licence conditions do not hold on the artefacts" "$logs/licence.log"
echo "built, installed, started and licence-checked, as the workflow will"
