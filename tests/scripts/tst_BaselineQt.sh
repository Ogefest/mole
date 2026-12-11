#!/usr/bin/env bash
#
# `scripts/baseline-qt.sh` runs the fast tier on the Qt the release is built with.
#
# The run itself takes a container and half an hour, and `make release` is where it
# happens. What is held here is the part that would go wrong in silence: that the
# machine it builds is the release workflow's, read out of that file rather than
# copied, so a package added to the workflow is one this installs too. A list that
# had drifted would still build, and would answer a question about some other
# machine. See MOLE-504 and ADR-0115.
#
. "$(dirname "${BASH_SOURCE[0]}")/../support/shelltest.sh"

cd "$MOLE_SOURCE_DIR" || exit 1
BASELINE="scripts/baseline-qt.sh"
WORKFLOW=".github/workflows/release.yml"

# What --print says, for a workflow file.
derive() {
    MOLE_BASELINE_WORKFLOW="$1" bash "$BASELINE" --print > "$SHELLTEST_TMP/print" 2>&1
}
field() { sed -n "s/^$1: //p" "$SHELLTEST_TMP/print"; }

begin "there is a baseline script and it parses as shell"
[ -f "$BASELINE" ] || fail "$BASELINE is not there at all"
bash -n "$BASELINE" 2>"$SHELLTEST_TMP/parse" || {
    fail "$BASELINE does not parse"
    sed 's/^/    /' "$SHELLTEST_TMP/parse"
}

begin "it is the release gate's, before the live tiers"
grep -q "bash scripts/baseline-qt.sh" scripts/release.sh \
    || fail "scripts/release.sh does not run the baseline Qt"
baselineAt=$(grep -n "bash scripts/baseline-qt.sh" scripts/release.sh | head -1 | cut -d: -f1)
liveAt=$(grep -n "^run_tier live" scripts/release.sh | head -1 | cut -d: -f1)
[ -n "$liveAt" ] && [ -n "$baselineAt" ] && [ "$baselineAt" -lt "$liveAt" ] \
    || fail "the baseline Qt does not come before the live tier in scripts/release.sh"

begin "the image is the Ubuntu the release workflow runs on"
derive "$WORKFLOW" || fail "--print failed on the real workflow: $(cat "$SHELLTEST_TMP/print")"
runner=$(sed -n 's/^[[:space:]]*runs-on:[[:space:]]*\(ubuntu-[0-9.]*\).*/\1/p' "$WORKFLOW" | head -1)
[ "$(field image)" = "ubuntu:${runner#ubuntu-}" ] \
    || fail "the image is '$(field image)' and the workflow runs on '$runner'"

begin "the packages are the ones the workflow installs, Qt among them"
packages=" $(field packages) "
for p in qt6-base-dev qt6-declarative-dev qml6-module-qtquick-controls libarchive-dev xvfb; do
    case "$packages" in *" $p "*) ;; *) fail "the workflow installs $p and the baseline would not" ;; esac
done
for word in sudo apt-get install '\'; do
    case "$packages" in *" $word "*) fail "'$word' was read as a package" ;; esac
done
case "$packages" in *" -"*) fail "an option was read as a package: $packages" ;; esac

begin "only the named step's install is read, to the line with no continuation"
# A fixture the shape of the real file, with an install before the step, one after
# it and a word after the last continuation, which are each a way of reading too
# much.
mkdir -p "$SHELLTEST_TMP/wf"
cat > "$SHELLTEST_TMP/wf/release.yml" <<'EOF'
jobs:
  linux:
    runs-on: ubuntu-26.04
    steps:
      - name: Something else first
        run: sudo apt-get install -y not-this-one
      - name: Install what the artefact is built from
        run: |
          sudo apt-get update
          sudo apt-get install -y --no-install-recommends \
            qt6-base-dev \
            libfoo-dev libbar-dev
          echo not-a-package
      - name: Arrow and Parquet, from Apache's own repository
        run: |
          sudo apt-get install -y --no-install-recommends libarrow-dev
EOF
derive "$SHELLTEST_TMP/wf/release.yml" || fail "--print failed on the fixture: $(cat "$SHELLTEST_TMP/print")"
[ "$(field image)" = "ubuntu:26.04" ] || fail "the fixture's runner was read as '$(field image)'"
[ "$(field packages)" = "libbar-dev libfoo-dev qt6-base-dev" ] \
    || fail "the fixture's packages were read as '$(field packages)'"

begin "a step that installs nothing does not borrow the next step's install"
cat > "$SHELLTEST_TMP/wf/release.yml" <<'EOF'
jobs:
  linux:
    runs-on: ubuntu-24.04
    steps:
      - name: Install what the artefact is built from
        run: echo the packages moved somewhere
      - name: Arrow and Parquet, from Apache's own repository
        run: |
          sudo apt-get install -y --no-install-recommends libarrow-dev
EOF
derive "$SHELLTEST_TMP/wf/release.yml" && fail "the next step's install was read as the baseline: $(field packages)"

begin "a workflow with no such step is an error, not an empty machine"
cat > "$SHELLTEST_TMP/wf/release.yml" <<'EOF'
jobs:
  linux:
    runs-on: ubuntu-24.04
    steps:
      - name: Install what the artefact is built from
        run: sudo apt-get install -y qt6-base-dev
EOF
sed -i 's/Install what the artefact is built from/Install something/' "$SHELLTEST_TMP/wf/release.yml"
derive "$SHELLTEST_TMP/wf/release.yml" && fail "a workflow without the step was accepted"
grep -q "installs nothing" "$SHELLTEST_TMP/print" || fail "it did not say why: $(cat "$SHELLTEST_TMP/print")"

done_testing
