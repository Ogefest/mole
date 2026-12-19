#!/usr/bin/env bash
#
# Builds the tree and runs the fast tier on the Qt the project requires, in a
# container, rather than on whatever Qt this machine has.
#
# **Why this exists.** The development machine has a newer Qt than the baseline,
# and every tier `make release` ran was on that machine. v0.1.6 passed all of them
# on 6.8, was tagged and pushed, and stopped on the release runner's 6.4 over
# QByteArrayView::left(), which is 6.5. A tag run cannot be fixed from main, so the
# version was burned. See MOLE-503, MOLE-504 and ADR-0115.
#
# **The machine is the release workflow's, read out of it rather than copied.**
# The image is the Ubuntu its `runs-on` names, and the packages are the ones its
# "Install what the artefact is built from" step installs, so a package added there
# is installed here without anybody remembering. Added to them is only what a
# hosted runner has without being asked: cmake, git, curl, python3 with yaml, sudo.
# Arrow comes from Apache's own repository in the workflow and is not installed
# here; without it the Parquet module is not built and its cases say so.
#
# The tree is what is in the work tree -- tracked files and untracked ones git does
# not ignore -- so a fix can be tried here before it is committed; under `make
# release` the tree is clean and that is HEAD. It is built and tested as an account
# that is not root, inside the container, and nothing is written back.
#
# The image with the packages in it is kept, tagged by what went into it, so the
# second run starts at the build. The build itself is not kept: a cached build
# directory is a way of not asking the question this script exists to ask.
#
# Usage:
#   scripts/baseline-qt.sh            build and run the fast tier
#   scripts/baseline-qt.sh --print    say which image and packages, and run nothing
#
# Exits 3 when docker is not installed or not running, which `make release` reads
# as a refusal rather than a pass. MOLE_BASELINE_WORKFLOW names another workflow
# file to read, for the test of this script.
#
set -uo pipefail

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKFLOW="${MOLE_BASELINE_WORKFLOW:-$SOURCE/.github/workflows/release.yml}"
STEP="Install what the artefact is built from"
RUNNER_HAS="cmake git ca-certificates curl sudo python3 python3-yaml file"

[ -f "$WORKFLOW" ] || { echo "no workflow at $WORKFLOW" >&2; exit 1; }

# ubuntu-24.04 is ubuntu:24.04. Only an Ubuntu runner has an image of the same name.
runner=$(sed -n 's/^[[:space:]]*runs-on:[[:space:]]*\(ubuntu-[0-9][0-9.]*\)[[:space:]]*$/\1/p' "$WORKFLOW" | head -1)
[ -n "$runner" ] || { echo "$WORKFLOW names no ubuntu-NN.NN runner" >&2; exit 1; }
IMAGE="ubuntu:${runner#ubuntu-}"

# The words of the step's first `apt-get install`, down to the line with no
# continuation, less the command and its options. Only that step: the workflow has
# other installs, and Arrow's is from a repository this container does not have.
PACKAGES=$(awk -v step="$STEP" '
    index($0, "- name: " step) { inStep = 1; next }
    inStep && /^[[:space:]]*- name:/ { exit }
    inStep && /apt-get install/ { inInstall = 1 }
    inInstall {
        line = $0
        more = sub(/\\[[:space:]]*$/, "", line)
        n = split(line, word, /[[:space:]]+/)
        for (i = 1; i <= n; i++)
            if (word[i] != "" && word[i] !~ /^-/ && word[i] != "sudo" \
                && word[i] != "apt-get" && word[i] != "install")
                print word[i]
        if (!more) exit
    }' "$WORKFLOW" | sort -u | tr '\n' ' ')
PACKAGES="${PACKAGES% }"
[ -n "$PACKAGES" ] || { echo "the step \"$STEP\" in $WORKFLOW installs nothing" >&2; exit 1; }

# `--deb DIR` also builds the .deb in the same container and leaves it in DIR:
# the .deb is built on this Ubuntu in a release, and one built on the machine
# that cuts the release names that machine's libraries, so it says nothing about
# the one users get. With Apache's Arrow repository, as the workflow has it. See
# MOLE-550.
DEB_OUT=""
if [ "${1:-}" = "--deb" ]; then
    DEB_OUT="${2:-}"
    [ -n "$DEB_OUT" ] || { echo "--deb needs a directory to leave the .deb in" >&2; exit 1; }
    mkdir -p "$DEB_OUT" && DEB_OUT="$(cd "$DEB_OUT" && pwd)"
    chmod 777 "$DEB_OUT"
fi

if [ "${1:-}" = "--print" ]; then
    echo "image: $IMAGE"
    echo "packages: $PACKAGES"
    echo "and what the runner has: $RUNNER_HAS"
    exit 0
fi

command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1 || {
    echo "skipped: the baseline Qt is run in a container and docker is not available" >&2
    exit 3
}

TAG="mole-baseline-qt:$(printf '%s\n%s\n%s\n%s\n' "$IMAGE" "$PACKAGES" "$RUNNER_HAS" \
    "$(sha256sum "$SOURCE/scripts/arrow-apt-source.sh" | cut -c1-64)" | sha256sum | cut -c1-12)"
echo "The fast tier on $IMAGE, as the release workflow builds it"
echo "  image: $TAG"

# Built from the scripts directory, for arrow-apt-source.sh: Arrow comes from
# Apache's repository in the workflow, and the .deb carries a Parquet module only
# when it is there.
docker build -q -t "$TAG" -f - "$SOURCE/scripts" > /dev/null <<EOF || { echo "the image could not be built" >&2; exit 1; }
FROM $IMAGE
ENV DEBIAN_FRONTEND=noninteractive
COPY arrow-apt-source.sh /tmp/arrow-apt-source.sh
RUN apt-get update -qq \\
 && apt-get install -y -qq --no-install-recommends $PACKAGES $RUNNER_HAS gnupg lsb-release > /dev/null \\
 && bash /tmp/arrow-apt-source.sh > /dev/null \\
 && rm -rf /var/lib/apt/lists/* \\
 && useradd -m builder
EOF

mounts=()
if [ -n "$DEB_OUT" ]; then
    # The Parquet module is built in its own ubuntu:26.04 container, which this
    # one cannot start, so it is built first, from here, as the workflow does.
    bash "$SOURCE/scripts/package-parquet-module.sh" "$DEB_OUT/parquet" \
        || { echo "the Parquet module could not be built" >&2; exit 1; }
    mounts=(-v "$DEB_OUT:/out")
fi
(cd "$SOURCE" && git ls-files -z -co --exclude-standard | tar --null -cf - -T -) \
    | docker run -i --rm --user builder -w /home/builder "${mounts[@]}" -e DEB_OUT="${DEB_OUT:+/out}" "$TAG" bash -c '
set -eo pipefail
echo "  Qt: $(dpkg-query -W qt6-base-dev | cut -f2)"
mkdir mole && cd mole && tar -xf -
make onnxruntime
make test
if [ -n "$DEB_OUT" ]; then
    make deb PARQUET_MODULE_PREBUILT="$DEB_OUT/parquet"
    cp build/packages/*.deb "$DEB_OUT"/
fi'
