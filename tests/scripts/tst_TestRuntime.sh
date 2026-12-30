#!/usr/bin/env bash
#
# What the test targets do about the ONNX Runtime they need and may not have.
#
# `make distclean` follows every release, so a tree without build/onnxruntime is the
# ordinary state of a checkout -- and `make test` on one built no vision module and
# failed the cases that expected it. It fetches the runtime first now, and there are
# two ways that can go wrong which must not end alike: a machine with no network
# still gets the suite, and an archive that is not the pinned one stops everything,
# because that is the pin doing its job. See MOLE-561.
#
# Driven with stubs, against the real Makefile and the real fetch script: a `curl`
# that answers what the case says, and a `cmake` and a `ctest` that write down that
# they were reached.
#
. "$(dirname "${BASH_SOURCE[0]}")/../support/shelltest.sh"

# The Makefile's own variables, which `make PRESET=release` exports to everything
# below it: the tree here is the test's.
unset PRESET JOBS

TREE="$SHELLTEST_TMP/tree"
LOG="$SHELLTEST_TMP/reached"
STUBS="$SHELLTEST_TMP/bin"
mkdir -p "$STUBS"

stub() { # stub <name> <body>
    printf '#!/usr/bin/env bash\n%s\n' "$2" > "$STUBS/$1"
    chmod +x "$STUBS/$1"
}
# The one platform the script has a release for on every architecture this suite
# runs on, so the answer is about the Makefile and not about the machine.
stub uname 'case "$1" in -s) echo Linux ;; -m) echo x86_64 ;; *) echo Linux ;; esac'
stub cmake 'echo "cmake $*" >> "$REACHED"'
stub ctest 'echo "ctest" >> "$REACHED"'

# A tree as distclean leaves it: the sources, and no build directory.
fresh_tree() {
    rm -rf "$TREE"
    mkdir -p "$TREE/scripts"
    cp "$MOLE_SOURCE_DIR/Makefile" "$MOLE_SOURCE_DIR/CMakeLists.txt" "$TREE/"
    cp "$MOLE_SOURCE_DIR/scripts/fetch-onnxruntime.sh" "$TREE/scripts/"
    : > "$LOG"
}

run_make() {
    ( cd "$TREE" && REACHED="$LOG" ARCHIVE="$SHELLTEST_TMP/ort.tgz" PATH="$STUBS:$PATH" make "$@" ) \
        </dev/null >"$SCRIPT_OUTPUT" 2>&1
    SCRIPT_STATUS=$?
}

no_network='echo "curl $*" >> "$REACHED"; echo "curl: (6) Could not resolve host" >&2; exit 6'
# Puts $ARCHIVE where it was asked to: the word after -o.
answers='echo "curl $*" >> "$REACHED"
while [ $# -gt 0 ]; do [ "$1" = -o ] && cp "$ARCHIVE" "$2"; shift; done'

begin "with no network the suite still runs, and says what it goes without"
fresh_tree
stub curl "$no_network"
run_make test
exited 0
said "could not be downloaded"
said "carrying on without it"
grep -qx ctest "$LOG" || fail "the suite was never started"
# Eight retries back off for four minutes, which is right for a release and wrong
# for somebody on a train.
grep -q -- '--retry 2 ' "$LOG" || fail "the test target waits as long for the network as an artefact does"

begin "with no network an artefact is still refused"
fresh_tree
run_make onnxruntime
[ "$SCRIPT_STATUS" != 0 ] || fail "make onnxruntime was green with nothing fetched"

begin "an archive that is not the pinned one stops the run"
fresh_tree
echo "not the archive anybody pinned" > "$SHELLTEST_TMP/ort.tgz"
stub curl "$answers"
run_make test
[ "$SCRIPT_STATUS" != 0 ] || fail "make test was green over an archive with the wrong digest"
said "refusing to use it"
grep -qx ctest "$LOG" && fail "the suite ran over an archive with the wrong digest"
[ -e "$TREE/build/onnxruntime/lib" ] && fail "an archive with the wrong digest was unpacked"

# From here on an archive that *is* the pinned one: a small one, with its own digest
# put into this tree's copy of the script.
version=$(sed -n 's/^ORT_VERSION="\(.*\)"$/\1/p' "$MOLE_SOURCE_DIR/scripts/fetch-onnxruntime.sh")
name="onnxruntime-linux-x64-$version"
mkdir -p "$SHELLTEST_TMP/$name/include" "$SHELLTEST_TMP/$name/lib"
echo "$version" > "$SHELLTEST_TMP/$name/VERSION_NUMBER"
touch "$SHELLTEST_TMP/$name/LICENSE" "$SHELLTEST_TMP/$name/ThirdPartyNotices.txt" \
    "$SHELLTEST_TMP/$name/lib/libonnxruntime.so.$version"
tar -C "$SHELLTEST_TMP" -czf "$SHELLTEST_TMP/ort.tgz" "$name"
digest=$(sha256sum "$SHELLTEST_TMP/ort.tgz" | cut -d' ' -f1)
pinned_tree() {
    fresh_tree
    sed -i "s/ORT_SHA256=\"[0-9a-f]*\"/ORT_SHA256=\"$digest\"/" "$TREE/scripts/fetch-onnxruntime.sh"
}

# test-live and test-heavy start a script this tree has not got, so what they end
# with is not the question; what they did first is.
for target in test test-verbose test-live test-heavy asan; do
    begin "make $target has the runtime before the tree is configured"
    pinned_tree
    run_make "$target" -j8
    [ -f "$TREE/build/onnxruntime/VERSION_NUMBER" ] || fail "nothing was fetched"
    first=$(grep -E '^(curl|cmake)' "$LOG" | sed -n 1p)
    [ "${first%% *}" = curl ] || fail "the first thing reached was: $first"
    grep -q '^cmake --preset' "$LOG" || fail "the tree was never configured"
done

begin "a tree configured before the runtime was there is configured again, once"
pinned_tree
mkdir -p "$TREE/build/debug"
echo 'OnnxRuntime_INCLUDE_DIR:PATH=OnnxRuntime_INCLUDE_DIR-NOTFOUND' > "$TREE/build/debug/CMakeCache.txt"
run_make test
exited 0
[ "$(grep -c '^cmake --preset debug' "$LOG")" = 1 ] || fail "CMake was not asked again, so it still says there is no runtime"
# What CMake writes when it has found it.
echo 'OnnxRuntime_INCLUDE_DIR:PATH=/somewhere/include' > "$TREE/build/debug/CMakeCache.txt"
: > "$LOG"
run_make test
grep -q '^cmake --preset' "$LOG" && fail "a tree that has the runtime is configured on every run"
grep -q '^curl' "$LOG" && fail "a runtime that is already there was fetched again"

done_testing
