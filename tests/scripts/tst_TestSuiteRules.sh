#!/usr/bin/env bash
#
# What every C++ test suite must be true of, checked by reading it.
#
# Companion to tst_ShellScripts.sh, which does the same for `scripts/`. The point
# of a static rule is that a new suite joins it by existing rather than by
# somebody remembering, which is the difference between a rule and a habit.
#
# Two rules live here, and what they have in common is the tier they keep alive:
# both faults made `make tsan` red for everybody, and neither showed up as a
# failing assertion in the suite that caused it.
#
# The first is MOLE-273. A task logs "started" from a pool thread; in a test
# binary the Qt message handler *is* testlib's logger, which reads the global
# naming the test function currently running; and the main thread writes that
# same global on its way into the next one. So a suite that lets a test function
# end with a task still running races the harness itself. Nothing is corrupted --
# every assertion passes -- and ThreadSanitizer fails the run every time, which
# made `make tsan` permanently red and would have buried a real race in a tier
# nobody trusted.
#
# TaskManager's destructor cancels and joins the pool, so a suite that destroys
# its manager in cleanup() cannot be in that state. It has to be cleanup() and
# not the next test function's setup: by then the harness has already moved on,
# which is exactly the shape the fault had in tst_TaskListModel, where `build()`
# reassigned the manager at the top of the following case.
#
. "$(dirname "${BASH_SOURCE[0]}")/../support/shelltest.sh"

cd "$MOLE_SOURCE_DIR" || exit 1

owners=$(grep -rl 'unique_ptr<TaskManager>' tests --include='*.cpp' | sort)

begin "there are suites owning a TaskManager to check at all"
# A match that found nothing would make the case below vacuously green, which is
# the failure mode of every test that iterates over a glob.
count=$(printf '%s\n' "$owners" | grep -c .)
[ "$count" -ge 20 ] || fail "found only $count suites owning a TaskManager; expected the task tier"

begin "a suite that owns a TaskManager destroys it in cleanup()"
: > "$SHELLTEST_TMP/undrained"
for f in $owners; do
    member=$(sed -n 's/.*unique_ptr<TaskManager>[ \t]*\([A-Za-z_][A-Za-z0-9_]*\).*/\1/p' "$f" | head -1)
    if [ -z "$member" ]; then
        echo "$f: cannot tell what the TaskManager member is called" >> "$SHELLTEST_TMP/undrained"
        continue
    fi

    awk -f tests/support/cleanup-body.awk "$f" > "$SHELLTEST_TMP/cleanup"
    if [ ! -s "$SHELLTEST_TMP/cleanup" ]; then
        echo "$f: owns $member and has no cleanup() at all" >> "$SHELLTEST_TMP/undrained"
        continue
    fi
    grep -q "${member}\.reset()" "$SHELLTEST_TMP/cleanup" \
        || echo "$f: cleanup() does not destroy $member" >> "$SHELLTEST_TMP/undrained"
done

if [ -s "$SHELLTEST_TMP/undrained" ]; then
    fail "a task can outlive its test function and race the harness -- see MOLE-273"
    sed 's/^/    /' "$SHELLTEST_TMP/undrained"
fi

# The second rule is MOLE-292, and it is about a configuration rather than a run.
#
# The tsan tier builds against an instrumented Qt that is qtbase only -- ADR-0055
# says why building more of it that way is not a thing to ask of anybody -- so the
# preset sets MOLE_CORE_ONLY, the top-level CMakeLists leaves out src/plugins and
# src/app, and this file leaves out every suite that needs them. A suite added
# above that guard which links something a qtbase-only build has not got does not
# fail its own case: it fails `cmake` at generate time, for the whole tier, with an
# error naming a test that has nothing to do with whatever was being changed. That
# is how the tier sat unusable from the day tst_Palette was added until somebody
# touched a CMakeLists and forced a reconfigure.
#
# An allowlist rather than a list of what is forbidden, and both halves of it are
# read from the build files: a Qt component nobody has heard of, or a library from
# a subdirectory that is not built, is refused by existing rather than by being
# remembered.

begin "the suites built in a core-only configuration link only what one has"

# The Qt components a qtbase-only build has, taken from the branch that asks for
# them, plus the two the test tier always finds for itself.
allowedQt=$(sed -n '/^if(MOLE_CORE_ONLY)/,/^else()/p' CMakeLists.txt \
            | sed -n 's/.*COMPONENTS \(.*\))/\1/p') || true
allowedQt="$allowedQt Test Network"
[ -n "$(echo "$allowedQt" | tr -d ' ')" ] || fail "cannot tell which Qt components a core-only build asks for"

# The libraries the always-built subdirectories define. src/plugins and src/app are
# the two the top-level guard leaves out, so nothing they define may appear here.
allowedLibs="mole_flags mole_test_support"
for dir in core sdk host ui tools; do
    allowedLibs="$allowedLibs $(sed -n 's/^ *\(qt_\)\?add_library(\([A-Za-z0-9_]*\).*/\2/p' \
                                "src/$dir/CMakeLists.txt" | tr '\n' ' ')"
done
case " $allowedLibs " in
    *" mole_core "*|*" mole_ui "*) ;;
    *) fail "cannot tell which libraries the always-built subdirectories define" ;;
esac

# Every mole_add_test call outside an `if(NOT MOLE_CORE_ONLY)` region, one per line,
# whether or not it was written on one. Parentheses are counted rather than assumed:
# the longer calls in this file wrap.
awk '
    /^[ \t]*if\(NOT MOLE_CORE_ONLY\)/ { depth++; if (!guard) guard = depth; next }
    /^[ \t]*if\(/  { depth++; next }
    /^[ \t]*endif/ { if (guard && depth == guard) guard = 0; depth--; next }
    /mole_add_test\(/ { collecting = 1; text = "" }
    collecting {
        text = text " " $0
        opens = gsub(/\(/, "(")
        closes = gsub(/\)/, ")")
        balance += opens - closes
        if (balance <= 0) { collecting = 0; balance = 0; if (!guard) print text }
    }
' tests/CMakeLists.txt > "$SHELLTEST_TMP/unguarded"

count=$(grep -c . "$SHELLTEST_TMP/unguarded")
[ "$count" -ge 30 ] || fail "found only $count suites above the guard; expected the core and ui tiers"

: > "$SHELLTEST_TMP/unbuildable"
while read -r call; do
    name=$(echo "$call" | sed -n 's/.*mole_add_test( *\([A-Za-z0-9_]*\).*/\1/p')
    libs=$(echo "$call" | sed -n 's/.*LIBS *\(.*\))/\1/p')
    for lib in $libs; do
        case "$lib" in
            Qt6::*)
                component=${lib#Qt6::}
                case " $allowedQt " in
                    *" $component "*) ;;
                    *) echo "$name links $lib, which a qtbase-only build has not got" \
                       >> "$SHELLTEST_TMP/unbuildable" ;;
                esac
                ;;
            mole*)
                case " $allowedLibs " in
                    *" $lib "*) ;;
                    *) echo "$name links $lib, which a core-only build does not define" \
                       >> "$SHELLTEST_TMP/unbuildable" ;;
                esac
                ;;
        esac
    done
done < "$SHELLTEST_TMP/unguarded"

if [ -s "$SHELLTEST_TMP/unbuildable" ]; then
    fail "cmake cannot generate a core-only build, so the whole tsan tier is red -- see MOLE-292"
    sed 's/^/    /' "$SHELLTEST_TMP/unbuildable"
fi

begin "every directory that reads a plugin's availability is added after src/plugins"
# **A cache variable one directory writes and another reads is order-dependent,
# and CMake will not say so.** src/plugins writes MOLE_HAVE_ARCHIVE_PLUGIN and
# MOLE_HAVE_NETWORK_PLUGIN with `set(... CACHE INTERNAL "")`, because
# find_package results do not cross between sibling directories. A directory
# added *above* it therefore reads nothing on a fresh configure and the cached ON
# on every configure after that.
#
# src/tools was above it, so `mole-tasks compress` said "this build has no
# archive support (libarchive was not found)" in every published artefact -- every
# CI job, every packaging container, `make deb` -- and worked in a developer's
# frequently reconfigured tree. The suite was green either way, because tests/ is
# configured after src/plugins. See MOLE-386.
readers=$(grep -rlE 'MOLE_HAVE_(ARCHIVE|NETWORK)_PLUGIN' --include=CMakeLists.txt src \
          | sed 's|/CMakeLists.txt$||' | sed 's|^src/||' | sort -u)
[ -n "$readers" ] || fail "no directory reads a plugin's availability -- has the variable been renamed?"

pluginsAt=$(grep -n '^ *add_subdirectory(src/plugins)' CMakeLists.txt | head -1 | cut -d: -f1)
[ -n "$pluginsAt" ] || fail "cannot find where the root file adds src/plugins"

for reader in $readers; do
    # src/plugins reads its own variables, which is where they are written.
    [ "$reader" = "plugins" ] && continue
    at=$(grep -n "^ *add_subdirectory(src/$reader)" CMakeLists.txt | head -1 | cut -d: -f1)
    if [ -z "$at" ]; then
        # Added from somewhere else, or not at all: worth saying rather than
        # passing over.
        fail "src/$reader reads a plugin's availability and the root file does not add it"
        continue
    fi
    if [ "$at" -lt "$pluginsAt" ]; then
        fail "src/$reader is added at line $at, above src/plugins at line $pluginsAt, so it reads MOLE_HAVE_*_PLUGIN before anything sets it"
    else
        pass_note "src/$reader is added after src/plugins"
    fi
done

begin "no suite includes a POSIX header outside a guard"
# A suite that cannot be *built* stops a whole tier, where a case that cannot run
# costs one line of output -- and the difference is what a Windows build turns on.
# Two files had to be changed by hand for MOLE-124: one read /proc and called
# sysconf, and one crashes a forked child in every case and is registered on Unix
# only now. This is what stops the third being found by a red build on a machine
# nobody here has.
#
# The include has to sit inside a `#if defined(Q_OS_UNIX)` or the like -- or the
# whole suite has to be registered inside `if(UNIX)` in tests/CMakeLists.txt, which
# is the right answer when every case in it is Unix's and guarding the includes
# would leave a suite with nothing in it. Both are read for here, so the rule
# accepts the resolution that fits rather than forcing one shape.
unix_only=$(awk '
    /^[[:space:]]*if[[:space:]]*\(UNIX\)/ { inside = 1; next }
    /^[[:space:]]*endif/ { inside = 0; next }
    inside && /mole_add_test\(/ {
        if (match($0, /mole_add_test\([[:space:]]*[A-Za-z0-9_]+/)) {
            name = substr($0, RSTART, RLENGTH)
            sub(/mole_add_test\([[:space:]]*/, "", name)
            print name
        }
    }
' "$MOLE_SOURCE_DIR/tests/CMakeLists.txt")

: > "$SHELLTEST_TMP/unguarded"
find "$MOLE_SOURCE_DIR/tests" -name '*.cpp' -o -name '*.h' | sort | while IFS= read -r file; do
    awk -v name="$file" '
        /^[[:space:]]*#[[:space:]]*if/ {
            depth++
            if ($0 ~ /Q_OS_UNIX|Q_OS_LINUX|Q_OS_MACOS|__unix__|__linux__|__APPLE__/) guard[depth] = 1
            next
        }
        /^[[:space:]]*#[[:space:]]*endif/ { delete guard[depth]; depth--; next }
        /^[[:space:]]*#[[:space:]]*include[[:space:]]*<(unistd|pty|termios|dlfcn|pwd|poll|fcntl)[.]h>/ ||
        /^[[:space:]]*#[[:space:]]*include[[:space:]]*<sys\// {
            inside = 0
            for (d in guard) inside = 1
            if (!inside) printf "%s:%d:%s\n", name, FNR, $0
        }
    ' "$file" > "$SHELLTEST_TMP/hits"
    [ -s "$SHELLTEST_TMP/hits" ] || continue
    suite=$(basename "$file" .cpp)
    suite=$(basename "$suite" .h)
    case " $unix_only " in
        *" $suite "*) continue ;;   # built on Unix only, so no other compiler sees it
    esac
    cat "$SHELLTEST_TMP/hits" >> "$SHELLTEST_TMP/unguarded"
done
if [ -s "$SHELLTEST_TMP/unguarded" ]; then
    fail "a suite includes a POSIX header with nothing to switch it off, so a build on another platform fails to compile rather than skipping a case"
    sed "s|$MOLE_SOURCE_DIR/||" "$SHELLTEST_TMP/unguarded" | sed 's/^/    /'
fi

begin "a suite that calls a POSIX function includes the header that declares it"
# The rule above reads includes, so a file that names `sysconf` and includes
# nothing at all went straight past it -- which is what HeavyPayload.cpp did. It
# compiled here only because a Qt header pulled unistd.h in behind it, and the
# first build against a Qt that had stopped doing that failed to compile the whole
# scale tier. The include-and-guard pair is what tst_ArchiveFileSystem.cpp already
# has for the same two lines.
#
# The names are the unambiguous ones: `kill` and `getpid` are also methods on Qt
# classes, and `victim.kill()` is not this. A preceding dot, arrow or word
# character is what tells them apart. See MOLE-389.
posix_call='(^|[^A-Za-z0-9_.>])(sysconf|fork|execvp|execlp|dup2|waitpid|mkfifo|geteuid|openpty)[[:space:]]*\(|_SC_[A-Z]'
posix_header='^[[:space:]]*#[[:space:]]*include[[:space:]]*<((unistd|signal|pty|termios|poll|fcntl|dlfcn|pwd)[.]h|sys/)'
: > "$SHELLTEST_TMP/unpaired"
find "$MOLE_SOURCE_DIR/tests" -name '*.cpp' -o -name '*.h' | sort | while IFS= read -r file; do
    grep -qE "$posix_call" "$file" || continue
    grep -qE "$posix_header" "$file" && continue
    named=$(grep -oE "$posix_call" "$file" | head -1 | tr -d ' (')
    printf '%s: %s\n' "${file#"$MOLE_SOURCE_DIR/"}" "$named" >> "$SHELLTEST_TMP/unpaired"
done
if [ -s "$SHELLTEST_TMP/unpaired" ]; then
    fail "a suite calls a POSIX function and includes no header that declares one, so it builds only where something else happens to have included it"
    sed 's/^/    /' "$SHELLTEST_TMP/unpaired"
fi

begin "no test slot leaves without saying so, and none asserts nothing"
# **Two shapes that make a case green without holding its claim**, and five of
# them were in the suite.
#
# A bare `return` where a fixture is missing: the four neighbouring cases in the
# same file QSKIP on the same condition, and the one that returned reported green
# with the property it exists to prove -- its own comment says it "has to be
# proved rather than assumed" -- unheld. A skip says so in the output and in the
# run's summary; a return says nothing anywhere.
#
# And a lone `QVERIFY(true)`, which is the assertion "this line was reached". For
# a case whose failure mode is a *hang* that is almost nothing: the only thing
# that reported it was the suite's 180-second timeout, which kills the whole
# binary and names no case.
#
# A `return` inside a branch that has already asserted is not this, and neither is
# a `QVERIFY(true)` with a sentence beside it -- `QVERIFY2(true, "why")` is how a
# compile-only claim is written down. What is refused is a slot whose *only*
# assertion is that it got to the end. See MOLE-399.
: > "$SHELLTEST_TMP/silent"
find "$MOLE_SOURCE_DIR/tests" -name 'tst_*.cpp' | sort | while IFS= read -r file; do
    python3 - "$file" >> "$SHELLTEST_TMP/silent" <<'PY'
import re
import sys

path = sys.argv[1]
text = open(path, encoding="utf-8").read()
name = path.split("/")[-1]

# Each slot's body: from `void TestX::slot()` to the closing brace in column 0.
for match in re.finditer(r"(?m)^void\s+\w+::(\w+)\(\)\s*\n\{\n(.*?)^\}", text, re.S):
    slot, body = match.group(1), match.group(2)
    lines = body.split("\n")

    # A `_data` function fills a table; QTest::newRow is what it says.
    if slot.endswith("_data"):
        continue
    # A slot that also runs as the victim process: the child branch writes until
    # it is killed and asserts nothing on purpose, and the parent branch below it
    # is the test. See tests/support/Victim.h.
    if "isThisProcess()" in body:
        continue

    asserts = sum(1 for line in lines if re.search(r"\bQ(VERIFY2?|COMPARE|TRY_COMPARE|FAIL)\b", line))
    only_true = [i for i, line in enumerate(lines) if re.match(r"\s*QVERIFY\(true\);", line)]
    if only_true and asserts == len(only_true):
        print(f"{name}: {slot} asserts only QVERIFY(true)")

    # A bare `return;` with nothing asserted before it in the same slot is a
    # silent exit. Counted rather than positioned: a return inside a branch that
    # has already made an assertion is a different thing.
    for i, line in enumerate(lines):
        if not re.match(r"\s*return;\s*$", line):
            continue
        before = "\n".join(lines[:i])
        if re.search(r"\bQ(VERIFY2?|COMPARE|TRY_COMPARE|SKIP|FAIL)\b", before):
            continue
        print(f"{name}: {slot} returns at line {i + 1} of its body without asserting or skipping")

    # And the shape that survives assertions made earlier in the slot: a
    # *fixture* guard -- "is this available?" -- answered with a return. That is
    # the one MOLE-399 was reported for: the video half of a case returned when
    # there was no encoder, after the PDF half had asserted, so the case reported
    # green with the video property unheld while four neighbours QSKIPped on the
    # same condition. A skip appears in the output and in the summary; a return
    # appears nowhere.
    guard = re.compile(r"\bif\s*\(.*\b(isAvailable|Available|isSupported)\b")
    for i, line in enumerate(lines):
        if not re.match(r"\s*return;\s*$", line):
            continue

        # The return's own branch, back to whatever opened it. A branch that
        # *states* the without-it case -- "and then the information viewer picks
        # the file up instead" -- is better than a skip, and is not this.
        branch = []
        for back in range(i - 1, max(-1, i - 12), -1):
            branch.append(lines[back])
            # The branch starts at whatever opened it: a brace, or the `if` itself
            # when it has none. Walking past a braceless `if` reads the whole slot
            # as the branch, and then any assertion anywhere excuses the return.
            if lines[back].rstrip().endswith("{") or re.match(r"\s*(if|else)\b", lines[back]):
                break
        branch_text = "\n".join(branch)
        if re.search(r"\bQ(VERIFY2?|COMPARE|TRY_COMPARE|SKIP|FAIL)\b", branch_text):
            continue
        if guard.search(branch_text):
            print(f"{name}: {slot} answers a fixture guard with a return rather than a QSKIP")
PY
done
if [ -s "$SHELLTEST_TMP/silent" ]; then
    fail "a test slot passes without holding its claim"
    sed 's/^/    /' "$SHELLTEST_TMP/silent"
fi

begin "a suite is only ever started through run-suite.cmake"
# The exit status is half of the answer: a process that ends early with status 0
# has not passed, and tst_Walkthrough did that for a day with ctest calling it
# green. run-suite.cmake asks for the other half, so what is held here is that
# nothing starts a suite's binary past it -- neither a new add_test() nor a recipe
# or a script that runs one by hand. See MOLE-558.
: > "$SHELLTEST_TMP/direct"
awk '
    /^[ \t]*#/ { next }
    /(^|[^_a-z])add_test\(/ { collecting = 1; text = ""; line = FNR }
    collecting {
        text = text " " $0
        opens = gsub(/\(/, "("); closes = gsub(/\)/, ")")
        balance += opens - closes
        if (balance <= 0) {
            collecting = 0; balance = 0; calls++
            if (text !~ /run-suite\.cmake/ && text !~ /BASH_PROGRAM/)
                printf "tests/CMakeLists.txt:%d: %s\n", line, text
        }
    }
    END { if (!calls) print "tests/CMakeLists.txt: no add_test() found at all -- has the helper been renamed?" }
' tests/CMakeLists.txt >> "$SHELLTEST_TMP/direct"
# In a recipe or a script, a suite is started when its path -- or a variable that
# holds one -- is the command: the first word once the assignments and the words
# that only introduce a command are taken off.
python3 - >> "$SHELLTEST_TMP/direct" <<'PY'
import glob
import re

suite = re.compile(r'"?(\$[({]?BUILD(_DIR)?[)}]?|build/\w+)/tests/tst_\w+"?$|"?\$\{?(WALKTHROUGH|binary)\}?"?$')
introduces = re.compile(r'(\w+=("[^"]*"|\S*)|if|while|!|then|do|exec|setsid|time|env)$')
for path in ["Makefile"] + sorted(glob.glob("scripts/**/*.sh", recursive=True)):
    text = open(path, encoding="utf-8").read().replace("\\\n", " ")
    for line in text.split("\n"):
        for command in re.split(r"\|\|?|&&|;|\$\(", line.strip().lstrip("@")):
            words = re.findall(r'\w+="[^"]*"\S*|\S+', command)
            while words and introduces.match(words[0]):
                words.pop(0)
            if words and suite.match(words[0]):
                print(f"{path}: {' '.join(line.split())}")
PY
if [ -s "$SHELLTEST_TMP/direct" ]; then
    fail "a suite is started without asking whether it reached its last case"
    sed 's/^/    /' "$SHELLTEST_TMP/direct"
fi

begin "nothing in the suite waits for a fixed number of milliseconds"
# **A test for a race waits for a condition, never for a clock.** The fast tier
# runs on a hosted runner on every push (ADR-0086), which is the loaded machine
# that rule is written for: a settle of 60 ms that was always enough on a laptop
# is a coin toss there, and an intermittent test is worse than no test because it
# teaches everybody to ignore red. This is the rule that keeps them out, since
# every one of them was added by somebody who did not know it was a rule.
#
# An allowlist with a *count* per file, not a list of names: adding a second
# fixed wait to a file that legitimately has one is red as well, so the reason
# beside each entry has to be stretched deliberately rather than by accident.
# Four kinds of entry are here and there is not a fifth --
#
#   - a sleep that is the *work* taking time inside a scripted task body, or a
#     loop waiting to be cancelled. The test asserts on what was published.
#   - the poll interval of a condition wait -- waitFor(), until(), a retry loop.
#     That is a condition wait; the interval is only how often it looks.
#   - a duration something outside this process really has: a filesystem mtime
#     good to one second, a pty that says nothing when it is ready.
#   - the screenshot settles, where an animation advances by elapsed time and two
#     frames taken with no time between them are identical for the wrong reason.
#
# See MOLE-400, which took the other ninety-odd out.
cat > "$SHELLTEST_TMP/wait-budget" <<'LIST'
tests/core/tst_TaskManager.cpp 9 scripted task bodies: the work taking time, and loops waiting to be cancelled
tests/ui/tst_TaskListModel.cpp 1 a scripted task that has to still be running when the model is read
tests/core/tst_ChainTask.cpp 1 a step that runs until the test cancels it
tests/app/tst_Walkthrough.cpp 1 a copy that keeps going until the test cancels it
tests/app/tst_TaskStrip.cpp 1 a scripted task that runs until the test lets it go
tests/ui/tst_ThumbnailCache.cpp 1 a filesystem mtime is good to one second and nothing can hurry it
tests/core/tst_Terminal.cpp 1 a pty with echo off says nothing when it is ready, so there is no condition
tests/plugins/tst_SftpFileSystem.cpp 1 the poll interval of a retry loop against a real server
tests/plugins/tst_S3FileSystem.cpp 1 the poll interval of that suite's own until()
tests/support/TestSupport.cpp 1 the poll interval of waitFor() itself
tests/support/QmlAppHarness.cpp 2 the screenshot settles, and until()'s poll interval
tests/support/OfferingFileSystem.cpp 1 a drive being slow on purpose, which is what the fixture is for
tests/scale/HeavyPayload.cpp 1 the sampling interval of the heavy tier's memory watcher
tests/support/Victim.cpp 1 the poll interval of Victim::waitFor(), which is a condition wait
LIST

python3 - "$SHELLTEST_TMP/wait-budget" > "$SHELLTEST_TMP/timed" <<'PY'
import pathlib
import re
import sys

budget = {}
for line in pathlib.Path(sys.argv[1]).read_text(encoding="utf-8").splitlines():
    if not line.strip():
        continue
    name, allowed, _reason = line.split(" ", 2)
    budget[name] = int(allowed)

# qWait and the three ways of sleeping, whatever the argument: a wait behind a
# named constant is the same wait, and hiding one there is how a rule about
# literals gets worked around.
waits = re.compile(r"\b(?:QTest::qWait|QThread::msleep|QThread::sleep|sleep_for)\s*\(")
found = {}
for path in sorted(pathlib.Path("tests").rglob("*")):
    if path.suffix not in (".cpp", ".h"):
        continue
    name = str(path)
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        # Prose about a wait is not a wait. Both comment shapes, because the
        # explanation of why a wait went away often quotes the wait.
        bare = line.strip()
        if bare.startswith("//") or bare.startswith("*") or bare.startswith("///"):
            continue
        if waits.search(line):
            found.setdefault(name, []).append((number, bare))

if not found:
    print("the scan found no fixed wait anywhere, which means it is not looking")

for name, sites in sorted(found.items()):
    allowed = budget.get(name, 0)
    if len(sites) <= allowed:
        continue
    print(f"{name}: {len(sites)} fixed waits, {allowed} allowed")
    for number, text in sites:
        print(f"    {name}:{number}: {text}")

# And an entry that is no longer needed is worth taking out, or the allowlist
# becomes a place waits go to be forgotten.
for name, allowed in sorted(budget.items()):
    if not pathlib.Path(name).exists():
        print(f"{name}: on the allowlist and does not exist")
    elif len(found.get(name, [])) < allowed:
        print(f"{name}: allowed {allowed} fixed waits and has "
              f"{len(found.get(name, []))} -- lower the budget")
PY

if [ -s "$SHELLTEST_TMP/timed" ]; then
    fail "a fixed wait decides something in the suite -- wait for the condition instead, see MOLE-400"
    sed 's/^/    /' "$SHELLTEST_TMP/timed"
fi

begin "a shell test answers the same whether make or ctest started it"
# `make test` exports MAKEFLAGS and MAKELEVEL to everything below it, so a `make`
# run by a test was a recursive one: it prints "Entering directory" and "Leaving
# directory" on stdout, and a test reading what make said got a directory line.
# tst_Version and tst_Release both failed under `make test` and passed under a
# bare `ctest` because of it -- an answer that depends on how the suite was
# started is worse than either answer. The harness clears them; this is the check
# that it still does. See MOLE-297.
cat > "$SHELLTEST_TMP/probe.sh" <<'PROBE'
. "$MOLE_SUPPORT_DIR/shelltest.sh"
echo "level=[${MAKELEVEL:-}] flags=[${MAKEFLAGS:-}]"
exit 0
PROBE
MOLE_SUPPORT_DIR="$MOLE_SOURCE_DIR/tests/support" MAKELEVEL=3 MAKEFLAGS=" -j9 --no-print-directory" \
    bash "$SHELLTEST_TMP/probe.sh" > "$SHELLTEST_TMP/seen" 2>&1
grep -q "level=\[\] flags=\[\]" "$SHELLTEST_TMP/seen" \
    || { fail "a script under test sees make's own environment"; sed 's/^/    /' "$SHELLTEST_TMP/seen"; }

# And the thing it protects, asked of the real target: what `make version` prints
# is the version, whoever is calling it.
# The line that is a version rather than the last line -- see MOLE-321, and the
# same reading in tst_Version.sh.
said=$(make --no-print-directory version 2>/dev/null | grep -E '^[0-9]+[.][0-9]+[.][0-9]+$' | tail -1)
[ "$said" = "$(sed -n 's/^ *VERSION \([0-9][0-9.]*\)$/\1/p' CMakeLists.txt)" ] \
    || fail "make version said '$said', which is not the version"


begin "no suite that talks to a real server derives a staging name"
# **A staging name carries a per-open random token, so it cannot be computed.**
# `partialWriteOf()` mints a fresh one on every call (MOLE-359). Against a real
# server the token that matters was minted inside another process entirely, which
# makes deriving the name not merely unreliable but meaningless -- and
# `tst_Interference` did it at four call sites for a day. One waited 1,200 ms for
# a file that could not appear, killed a child that had by then finished its
# upload, and reported "the upload never started" while printing a transcript of
# the upload. The other three were removals that removed nothing, so every killed
# case's quarter of a gibibyte stayed on the machine.
#
# The rule is the directory rather than the shape of the call, because the shape
# hid it: three of the four read `remove(partialWriteOf(x))` and the one that
# failed assigned to a local first. `tests/plugins/` keeps its uses, which are a
# different thing -- those tests generate a name and create that file themselves,
# so the name is theirs. What a scale test needs is
# `partialWriteFor()`/`partialWriteAmong()` in `tests/support/`, which recognise
# the file that is really there. See MOLE-433.
# Lines that are wholly a comment do not call anything, and the comment above
# the fixed call site names the function it replaced -- which is the history a
# reader needs and not a violation.
derived=$(grep -rn 'partialWriteOf(' tests/scale --include='*.cpp' | grep -v ':[0-9]*:[[:space:]]*//' || true)
if [ -n "$derived" ]; then
    fail "a scale test derives a staging name; find it by listing instead, see MOLE-433"
    printf '%s\n' "$derived" | sed 's/^/    /' >&2
else
    pass_note "no derived staging names under tests/scale"
fi

# And the helper it should reach for exists, so the rule above names something
# real rather than a function somebody has to invent under time pressure.
grep -q 'VfsUri partialWriteFor' tests/support/TestSupport.h \
    || fail "tests/support/TestSupport.h no longer offers partialWriteFor()"

begin "every library a test is built on names a variable something sets"
# The test tree is configured in its own directory and cannot see what
# src/plugins/ found, so a suite that needs an optional library asks a cache
# variable. d57c286 moved SMB and NFS to mole_optional_dependency(), which exports
# `<prefix>_FOUND` only when given CACHE_PREFIX, and those two calls were not. So
# `if(SMBCLIENT_FOUND)` and `if(LIBNFS_FOUND)` read variables nobody set, and both
# suites dropped out of every fresh build without a word -- for two months, until a
# release's live tier refused because they were missing. A condition on an unset
# variable is false, not an error, which is why this is checked by reading.
# See MOLE-451.
: > "$SHELLTEST_TMP/unset-conditions"
for variable in $(grep -oE 'if\((NOT )?[A-Za-z0-9_]+_FOUND\)' tests/CMakeLists.txt \
                  | sed -E 's/if\((NOT )?//; s/\)$//' | sort -u); do
    prefix="${variable%_FOUND}"
    # Exported by the helper, by a pkg_check_modules() of that prefix, or by a
    # find_package() of that name: the three things that set one.
    grep -rqE "CACHE_PREFIX[[:space:]]+$prefix\\b|pkg_check_modules\\($prefix[[:space:]]|find_package\\($prefix[[:space:])]" \
        CMakeLists.txt cmake src tests/CMakeLists.txt \
        || echo "$variable" >> "$SHELLTEST_TMP/unset-conditions"
done
if [ -s "$SHELLTEST_TMP/unset-conditions" ]; then
    fail "tests/CMakeLists.txt gates suites on variables nothing sets, so those suites are never built:"
    sed 's/^/    /' "$SHELLTEST_TMP/unset-conditions"
fi

done_testing
