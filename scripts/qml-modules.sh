#!/usr/bin/env bash
#
# Which QML modules Mole needs: the ones its own .qml files import, and what those
# import in turn. One URI per line, sorted.
#
# scripts/make-bundle.sh copies these and nothing else of Qt's qml directory. It
# used to copy the whole directory, and what that holds depends on the machine:
# Ubuntu splits QML modules into packages and installs few, AlmaLinux installs every
# one. So the AppImage carried Qt Quick 3D, Qt Quick Timeline and the Shader Tools
# behind them -- which Qt offers under GPL-3.0 or a commercial licence and not under
# the LGPL -- inside an Apache-2.0 artefact, and nothing ever loaded them. See
# MOLE-322.
#
# A module brings what its qmldir says it imports or depends on, and what its own
# .qml files import. Not what its qmldir marks `optional`: in QtQuick.Controls those
# are the other styles, chosen at run time, and Mole sets Material.
#
# Usage: scripts/qml-modules.sh <Qt's qml directory> [<source tree>]
set -euo pipefail

QML_ROOT="${1:?usage: qml-modules.sh <Qt qml directory> [<source tree>]}"
SOURCE_ROOT="${2:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"

# The directory a module lives in: QtQuick.Controls.Material is QtQuick/Controls/Material.
module_dir() { printf '%s/%s' "$QML_ROOT" "${1//.//}"; }

# What a module brings with it, one URI per line.
module_needs() {
    local dir
    dir=$(module_dir "$1")
    if [[ ! -f "$dir/qmldir" ]]; then
        # A module built into Qt has no qmldir of its own and still brings the
        # modules under it. On Qt 6.4 -- the tarball's, from Ubuntu 24.04 -- QtQml is
        # one, and without QtQml.WorkerScript beside it Main.qml does not load. So a
        # directory with no qmldir stands for the modules beneath it.
        [[ -d "$dir" ]] || return 0
        find "$dir" -mindepth 2 -maxdepth 2 -name qmldir -printf '%h\n' \
            | while IFS= read -r sub; do printf '%s.%s\n' "$1" "${sub##*/}"; done
        return 0
    fi
    awk '$1 == "import" || $1 == "depends" { print $2 }' "$dir/qmldir"
    find "$dir" -maxdepth 1 -name '*.qml' -exec grep -hoE '^import +Qt[A-Za-z0-9.]*' {} + 2>/dev/null \
        | awk '{ print $2 }'
}

imports=$(grep -rhoE '^import +Qt[A-Za-z0-9.]*' --include='*.qml' "$SOURCE_ROOT/src" | awk '{ print $2 }' | sort -u)
if [[ -z "$imports" ]]; then
    echo "found no QML imports under $SOURCE_ROOT/src, so cannot tell which modules are needed" >&2
    exit 1
fi

declare -A wanted=()
queue="$imports"
while [[ -n "${queue// /}" ]]; do
    next=""
    for uri in $queue; do
        [[ -z "${wanted[$uri]:-}" ]] || continue
        wanted[$uri]=1
        next+=" $(module_needs "$uri" | tr '\n' ' ')"
    done
    queue="$next"
done

printf '%s\n' "${!wanted[@]}" | sort
