#!/usr/bin/env bash
#
# What starts every C++ suite, and whether it can tell one that stopped.
#
# A test binary that ends with status 0 before its last case used to be a pass:
# ctest asks for the exit status and nothing else. tst_Walkthrough did exactly that
# on 2026-12-30 -- about a third of its cases never ran, on every run that day, and
# the run that takes the guide's pictures wrote 39 of 58 without a word. So every
# suite goes through support/run-suite.cmake, which wants the exit status and the
# `Totals:` line both. See MOLE-558.
#
# The suites here are scripts that print what a QtTest binary prints, and the last
# cases put one in front of a real ctest: the claim is about what ctest reports.
#
. "$(dirname "${BASH_SOURCE[0]}")/../support/shelltest.sh"

# What `make PRESET=release` exports to everything below it: the tree here is the
# test's, and its build directory is the default one.
unset PRESET JOBS

RUN_SUITE="$MOLE_SOURCE_DIR/tests/support/run-suite.cmake"

suite() { # suite <name> <body>
    printf '#!/usr/bin/env bash\n%s\n' "$2" > "$SHELLTEST_TMP/$1"
    chmod +x "$SHELLTEST_TMP/$1"
}

run_suite() { # run_suite <name> [argument...]
    local name="$1"
    shift
    cmake -P "$RUN_SUITE" -- "$SHELLTEST_TMP/$name" "$@" \
        </dev/null >"$SCRIPT_OUTPUT" 2>"$SHELLTEST_TMP/errors"
    SCRIPT_STATUS=$?
}

head='echo "********* Start testing of TestThing *********"
echo "PASS   : TestThing::initTestCase()"'
totals='echo "Totals: 2 passed, 0 failed, 0 skipped, 0 blacklisted, 3ms"
echo "********* Finished testing of TestThing *********"'

begin "a suite that ran to its end and passed is a pass"
suite tst_Whole "$head
$totals"
run_suite tst_Whole
exited 0
grep -q '^FAIL' "$SCRIPT_OUTPUT" && fail "a suite that passed was given a FAIL line"
[ -s "$SHELLTEST_TMP/errors" ] && fail "a suite that passed had something said about it"

begin "a suite that ends with status 0 before its last case is a failure"
# What std::_Exit(0) inside a test binary looks like from outside.
suite tst_CutShort "$head
exit 0"
run_suite tst_CutShort
[ "$SCRIPT_STATUS" != 0 ] || fail "a suite that never reached its totals was a pass"
said "FAIL!  : tst_CutShort stopped before its last case"

begin "a suite that reached its totals and gave a status is still a failure"
# Which is what a leak reported on the way out is, and what a failing case is. It is
# also the half that ctest's PASS_REGULAR_EXPRESSION would have let through.
suite tst_Leaking "$head
$totals
exit 23"
run_suite tst_Leaking
[ "$SCRIPT_STATUS" != 0 ] || fail "a suite that exited with 23 was a pass"
said "FAIL!  : tst_Leaking ran to its last case and ended with: 23"

begin "a suite that crashed is a failure that says so"
suite tst_Crashing "$head"'
kill -SEGV $$'
run_suite tst_Crashing
[ "$SCRIPT_STATUS" != 0 ] || fail "a suite that crashed was a pass"
said "tst_Crashing stopped before its last case"

begin "a suite that is not there is a failure"
run_suite tst_NeverBuilt
[ "$SCRIPT_STATUS" != 0 ] || fail "a suite that could not be started was a pass"

begin "the word in the middle of a line is not the end of a suite"
suite tst_Talking "$head
echo 'QDEBUG : TestThing::aCase() Totals: 4 files, 12 kB'"
run_suite tst_Talking
[ "$SCRIPT_STATUS" != 0 ] || fail "a message naming its totals was read as QtTest's"

begin "what a suite says is passed on whole and in order, and its arguments reach it"
# Semicolons and brackets because CMake gives both a meaning of its own.
suite tst_Chatty 'echo "first; [second] {third}"
echo "to the other stream" >&2
echo "given: $*"
'"$totals"
run_suite tst_Chatty -v1 aCase
exited 0
printf '%s\n' 'first; [second] {third}' 'to the other stream' 'given: -v1 aCase' > "$SHELLTEST_TMP/expected"
head -3 "$SCRIPT_OUTPUT" | cmp -s - "$SHELLTEST_TMP/expected" || {
    fail "the output did not come through as it was written"
    sed 's/^/    /' "$SCRIPT_OUTPUT"
}

begin "ctest reports a suite that stopped half way as failed"
mkdir -p "$SHELLTEST_TMP/build"
for name in tst_Whole tst_CutShort; do
    printf 'add_test([=[%s]=] "cmake" "-P" "%s" "--" "%s")\n' \
        "$name" "$RUN_SUITE" "$SHELLTEST_TMP/$name"
done > "$SHELLTEST_TMP/build/CTestTestfile.cmake"
ctest --test-dir "$SHELLTEST_TMP/build" > "$SCRIPT_OUTPUT" 2>&1
SCRIPT_STATUS=$?
[ "$SCRIPT_STATUS" != 0 ] || fail "ctest called the run green"
grep -qE 'tst_Whole .*Passed' "$SCRIPT_OUTPUT" || fail "the suite that finished was not reported as passed"
grep -qE 'tst_CutShort .*Failed' "$SCRIPT_OUTPUT" || fail "the suite that stopped was not reported as failed"

begin "a suite cut off at ctest's own limit does not outlive it"
# The suite is no longer what ctest started, it is the child of what ctest started,
# so the limit has to reach it through that.
suite tst_Hanging "$head
exec -a mole-suite-hang-$$ sleep 600"
printf 'add_test([=[tst_Hanging]=] "cmake" "-P" "%s" "--" "%s")\n%s\n' \
    "$RUN_SUITE" "$SHELLTEST_TMP/tst_Hanging" \
    'set_tests_properties([=[tst_Hanging]=] PROPERTIES TIMEOUT 2)' \
    > "$SHELLTEST_TMP/build/CTestTestfile.cmake"
ctest --test-dir "$SHELLTEST_TMP/build" > "$SCRIPT_OUTPUT" 2>&1
said "Timeout"
! pgrep -f "mole-suite-hang-$$" >/dev/null || {
    fail "the suite is still running after ctest gave up on it"
    pkill -f "mole-suite-hang-$$"
}

begin "make stops before it copies a picture when the walkthrough did not finish"
# The recipe itself, with the build it depends on taken away and a walkthrough that
# writes one picture and stops. The guide's own copy has to be what it was.
grep -q '^guide-images: screenshots$' "$MOLE_SOURCE_DIR/Makefile" \
    || fail "guide-images no longer depends on the run that takes the pictures"
tree="$SHELLTEST_TMP/tree"
mkdir -p "$tree/build/debug/tests" "$tree/docs/guide/images" "$tree/tests"
cp "$MOLE_SOURCE_DIR/Makefile" "$MOLE_SOURCE_DIR/CMakeLists.txt" "$tree/"
ln -s "$MOLE_SOURCE_DIR/tests/support" "$tree/tests/support"
printf 'before' > "$tree/docs/guide/images/01.png"
suite tst_Walkthrough "$head"'
mkdir -p "$MOLE_SCREENSHOT_DIR"
printf after > "$MOLE_SCREENSHOT_DIR/01.png"'
cp "$SHELLTEST_TMP/tst_Walkthrough" "$tree/build/debug/tests/"
printf '#!/usr/bin/env bash\necho 01.png\n' > "$tree/build/debug/compare-shots"
chmod +x "$tree/build/debug/compare-shots"
( cd "$tree" && make --old-file=build guide-images ) > "$SCRIPT_OUTPUT" 2>&1
SCRIPT_STATUS=$?
[ "$SCRIPT_STATUS" != 0 ] || fail "make guide-images was green over a walkthrough that stopped"
said "tst_Walkthrough stopped before its last case"
[ "$(cat "$tree/docs/guide/images/01.png")" = before ] || fail "a picture was copied out of a run that stopped"

done_testing
