# Thin wrapper over CMake presets, so the everyday commands are short.
# The real build configuration lives in CMakePresets.json.

PRESET ?= debug
BUILD_DIR := build/$(PRESET)
JOBS ?= $(shell nproc)

PREFIX ?= /usr/local
DESTDIR ?=

# The version, read out of the one place that holds it rather than written here as
# well. The artefacts a release produces are named after it -- mole-<version>-x86_64 --
# and a third copy would defeat the point of MOLE-117. One `sed` over one line, so
# a script can rewrite that line and everything follows.
#
# **Not called VERSION.** VERSION is the number somebody asks `make release` to cut,
# and a Makefile assignment beats the environment: under that name, an exported
# VERSION=0.2.0 was replaced by this line's answer before scripts/release.sh saw
# it, and the script reported the current version as the one asked for. Only the
# command line got through, which is what made the two look like one. See MOLE-434.
REPO_VERSION := $(shell sed -n 's/^ *VERSION \([0-9][0-9.]*\)$$/\1/p' CMakeLists.txt)

# Every target here is a name rather than a file. Three were missing -- asan,
# run-gdb and screenshots-check -- so a file of that name in the tree would have
# made make think the work was already done. See MOLE-390.
.PHONY: all build build-dir configure runtime-for-tests optimised release run run-gdb test packages deb rpm appimage onnxruntime start-check test-live test-heavy test-baseline test-verbose asan tsan clean distclean format tidy help guide-images where-the-log-is \
        install uninstall bundle licence-check screenshots screenshots-check version

# One thing at a time here, whatever -j says: every target that takes long already
# uses all the cores itself, and the ones below that list a fetch before a build
# mean the fetch to have happened by then.
.NOTPARALLEL:

all: build

## version: print the version this repository is at
##          Read from project(VERSION) in CMakeLists.txt, which is the only place
##          it is written down; `make release` rewrites that line and nothing else.
version:
	@test -n "$(REPO_VERSION)" || { echo "no VERSION in CMakeLists.txt"; exit 1; }
	@echo "$(REPO_VERSION)"

## build: configure if needed, then compile (default)
build: configure
	@cmake --build $(BUILD_DIR) --parallel $(JOBS)
	@echo ""
	@echo "  binary : $(BUILD_DIR)/mole"
	@echo "  plugins: $(BUILD_DIR)/plugins"

configure:
	@test -f $(BUILD_DIR)/CMakeCache.txt || cmake --preset $(PRESET)

## optimised: optimised build with debug info
##            What `make release` used to mean. It was renamed when release
##            started meaning "cut a release", which is what everybody outside
##            this file assumes it means. See MOLE-118.
optimised:
	@$(MAKE) build PRESET=release

## release: cut a release -- gate, version, changelog marker, commit, tag, push
##          The gate is all three test tiers, so it runs from a machine that can
##          reach the live environment and nowhere else: a suite that skipped never
##          met it, and that is a refusal rather than a pass. Stops at the first
##          step that fails and puts the tree back. DRY=1 does everything except
##          the writes and prints what it would have written; MAJOR=1, MINOR=1 or
##          VERSION=x.y.z choose the number. The only thing here that makes a tag,
##          because the tag is what publishes a release.
release:
	@MAKE="$(MAKE)" scripts/release.sh

## build-dir: print the build directory this preset uses
##            One line, and the only place that path is stated. `scripts/release.sh`
##            asks for it because it runs the live tiers directly rather than through
##            a make target -- make flattened their exit codes, and every failure of a
##            tier arrived at the gate as "the environment is not configured". See
##            MOLE-328.
build-dir:
	@echo $(BUILD_DIR)

SESSION_LOG ?= $(HOME)/.local/share/Mole/Mole/session.log

## run: build and launch the application, keeping a log of the session
run: build
	@$(BUILD_DIR)/mole; \
	code=$$?; \
	if [ $$code -ne 0 ]; then \
		echo; \
		echo "mole exited with $$code. The session log is at:"; \
		echo "  $(SESSION_LOG)"; \
		echo "and the run before it at $(SESSION_LOG).1"; \
	fi; \
	exit $$code

## run-gdb: launch under gdb and print every thread's stack if it crashes
##          Use when the log's own backtrace stops short: a signal that arrives
##          on an alternate stack can defeat an in-process unwinder. gdb can walk
##          past it.
run-gdb: build
	@command -v gdb >/dev/null || { echo "gdb is not installed"; exit 1; }
	@gdb -q -batch -ex "set confirm off" -ex run -ex "thread apply all bt" \
		--args $(BUILD_DIR)/mole

# The runtime the vision module is built against, before a tree is built to be tested.
#
# `make distclean` follows every release, so a tree without it is the ordinary state
# of a checkout, and without it the module is not built and the cases that need it
# are skipped. Whether they run should not turn on somebody remembering
# `make onnxruntime`.
#
# **Not being able to reach the network is not a failure here**, unlike in an
# artefact target: the suite has to stay something anybody can run, and those cases
# say why they skipped. Two retries rather than the script's eight for the same
# reason -- eight is four minutes of waiting offline. An archive that arrived and is
# not the pinned one is a failure wherever it is fetched. See MOLE-561.
#
# The second half is for a tree configured before the runtime was there, by a plain
# `make`: CMake remembers that it looked and found nothing, and nothing else here
# would ask it again.
runtime-for-tests:
	@scripts/fetch-onnxruntime.sh $(ONNXRUNTIME_DIR) 2; status=$$?; \
		case $$status in \
			0|$(SKIPPED)) ;; \
			$(UNREACHABLE)) echo "  carrying on without it: the vision module is not built and the cases that need it skip" ;; \
			*) exit $$status ;; \
		esac
	@if [ -f $(ONNXRUNTIME_DIR)/VERSION_NUMBER ] \
			&& grep -q '^OnnxRuntime_[A-Z_]*:.*-NOTFOUND$$' $(BUILD_DIR)/CMakeCache.txt 2>/dev/null; then \
		echo "  $(BUILD_DIR) was configured without ONNX Runtime, so it is configured again"; \
		cmake --preset $(PRESET) >/dev/null; \
	fi

## test: build and run the whole suite in parallel
##       The heavy tier is excluded by label: it moves gigabytes and needs a
##       server, and `make test` has to stay something anybody can run. Fetches the
##       pinned ONNX Runtime first, and carries on without it where there is no
##       network.
test: runtime-for-tests build
	@ctest --test-dir $(BUILD_DIR) --output-on-failure --parallel $(JOBS) --label-exclude heavy \
		|| { $(MAKE) --no-print-directory where-the-log-is; exit 1; }

## where-the-log-is: print where a failing run's full output was written
#
# Printed by `test` and `test-verbose` when they fail, because not knowing is what
# cost MOLE-256 a fortnight: one assertion failed once in a parallel run and was
# never seen again, the terminal output having been filtered to its summary line
# before anybody read it. CTest had written all of it down the whole time.
where-the-log-is:
	@echo ""
	@echo "  Every test's full output, passed and failed alike, is in"
	@echo "    $(BUILD_DIR)/Testing/Temporary/LastTest.log"
	@echo "  and the names that failed are in"
	@echo "    $(BUILD_DIR)/Testing/Temporary/LastTestsFailed.log"
	@echo ""
	@echo "  Read those before re-running. An intermittent failure may not come back,"
	@echo "  and the assertion is only in the log of the run that saw it."

## test-live: run the suites that need a real server, against the testbed
##            Needs MOLE_TESTBED_ADDRESS and MOLE_TESTBED_PASSWORD, which live
##            outside this repository. A suite that skips is reported as a
##            result rather than passing quietly: that silence is how a
##            listing behaviour that differs between servers stayed hidden.
test-live: runtime-for-tests build
	@scripts/testbed/test-live.sh $(BUILD_DIR)

## test-heavy: the scale tier -- gigabytes each way against the testbed, with
##             peak scratch space, memory and descriptors asserted. Needs
##             MOLE_TESTBED_ADDRESS and MOLE_TESTBED_PASSWORD, which live
##             outside this repository. A destination without room to hold the
##             payload is reported as a skip rather than filling a disk.
test-heavy: runtime-for-tests build
	@scripts/testbed/test-heavy.sh $(BUILD_DIR)

## test-baseline: the fast tier on the Qt the release is built with, in a container
##                The Ubuntu and the packages the release workflow uses, read out
##                of it; the work tree as it stands, built from scratch. Needs
##                docker. `make release` runs it before the live tiers, because
##                the tiers here run on this machine's Qt and v0.1.6 did not
##                build on the baseline's. See MOLE-504.
test-baseline:
	@scripts/baseline-qt.sh

## test-verbose: same, printing every assertion
test-verbose: runtime-for-tests build
	@ctest --test-dir $(BUILD_DIR) --output-on-failure --verbose --label-exclude heavy \
		|| { $(MAKE) --no-print-directory where-the-log-is; exit 1; }

## asan: build and test with address and undefined-behaviour sanitizers
asan:
	@$(MAKE) test PRESET=asan

## tsan: build and test under ThreadSanitizer
##       A separate build from asan because the two cannot share a binary, and a
##       core-only build against an instrumented Qt -- scripts/qt-tsan.sh makes
##       one, and ADR-0055 says why nothing else will do. Takes TESTS= to narrow it.
TESTS ?= .
# Where scripts/qt-tsan.sh installs by default. Override to put it elsewhere.
MOLE_TSAN_QT ?= $(HOME)/opt/qt-6.4.2-tsan
export MOLE_TSAN_QT

# Two suites are left out by name rather than by accident.
#
# Both start or fork a process, and the ThreadSanitizer runtime in GCC 13 aborts
# on an internal assertion when a multithreaded program forks --
# `CHECK failed: tsan_rtl.cpp:253`. That is the tool falling over, not a race:
# both suites pass under `make test` and under `make asan`. Excluding them by
# name keeps the tier green and keeps the reason visible; a filter that happened
# to miss them would tell nobody anything.
TSAN_EXCLUDE ?= tst_KilledOutright|tst_MoleTasks

tsan:
	@test -f "$(MOLE_TSAN_QT)/lib/libQt6Core.so.6" || { \
		echo "No instrumented Qt at $(MOLE_TSAN_QT)."; \
		echo "Build one with scripts/qt-tsan.sh, or set MOLE_TSAN_QT to where yours is."; \
		echo "Running this against a distribution Qt produces thousands of warnings"; \
		echo "that are its locking being invisible rather than anything of ours --"; \
		echo "see docs/adr/0055-thread-sanitizer-needs-a-qt-that-answers-it.md."; \
		exit 2; }
	@# setarch -R turns address-space randomisation off, and it has to cover the
	@# *build* as well as the run. Without it a ThreadSanitizer binary dies on
	@# "unexpected memory mapping": this distribution's mmap entropy is wider than
	@# TSan's shadow mapping expects, and nothing in the build can fix that from
	@# inside. The build needs it because the instrumented Qt's own moc is a TSan
	@# binary too, so every AutoMoc step runs one -- which is not obvious until it
	@# fails at the first file with an error that names no cause.
	@setarch $$(uname -m) -R cmake --build build/tsan --parallel $(JOBS) 2>/dev/null \
		|| cmake --preset tsan
	@setarch $$(uname -m) -R cmake --build build/tsan --parallel $(JOBS)
	@setarch $$(uname -m) -R ctest --test-dir build/tsan --output-on-failure \
		--parallel $(JOBS) --label-exclude heavy -R "$(TESTS)" -E "$(TSAN_EXCLUDE)"

## format: apply .clang-format to every source file
format:
	@find src tests -name '*.cpp' -o -name '*.h' | xargs clang-format -i
	@echo "formatted"

## tidy: run clang-tidy over the compilation database, against .clang-tidy
##       It reads .clang-tidy, it prints what it found, and it fails when it found
##       something. All three were untrue: there was no .clang-tidy, so the
##       default check set ran; stderr went to /dev/null, so a clang-tidy that
##       could not run at all said nothing; and `|| true` meant the target passed
##       whatever happened. The tree is not clean under it yet -- TODO.md says how
##       far off -- so this is a tool to read rather than a gate. See MOLE-390.
tidy: configure
	@command -v clang-tidy >/dev/null || { echo "  skipped: no clang-tidy on this machine"; exit $(SKIPPED); }
	@cmake --build $(BUILD_DIR) --target mole_core --parallel $(JOBS) >/dev/null
	@find src -name '*.cpp' | xargs -P $(JOBS) -I{} clang-tidy -p $(BUILD_DIR) {} \
		> $(BUILD_DIR)/clang-tidy.log 2>$(BUILD_DIR)/clang-tidy.err; \
		found=$$(grep -cE ' (warning|error): ' $(BUILD_DIR)/clang-tidy.log || true); \
		if [ -s $(BUILD_DIR)/clang-tidy.err ] && [ "$$found" = 0 ]; then \
			echo "  clang-tidy could not run:"; sed 's/^/    /' $(BUILD_DIR)/clang-tidy.err | head -20; exit 1; \
		fi; \
		grep -E ' (warning|error): ' $(BUILD_DIR)/clang-tidy.log | sort -u; \
		echo "  $$found finding(s); the whole log is in $(BUILD_DIR)/clang-tidy.log"; \
		[ "$$found" = 0 ]

## install: build optimised and install into $(PREFIX) (override with PREFIX=...)
install:
	@$(MAKE) build PRESET=release
	@cmake --install build/release --prefix $(DESTDIR)$(PREFIX)
	@echo ""
	@echo "  installed to $(DESTDIR)$(PREFIX)/bin/mole"

## uninstall: remove what `make install` put in place
uninstall:
	@xargs -a build/release/install_manifest.txt rm -f 2>/dev/null || true
	@# lib or lib64, whichever the install used: GNUInstallDirs picks lib64 on
	@# every RPM distribution, so a hard-coded lib/mole left the plugins behind
	@# on exactly the systems the .rpm installs on. See MOLE-387.
	@find $(DESTDIR)$(PREFIX) -maxdepth 3 -type d -path '*/mole' -prune -exec rm -rf {} + 2>/dev/null || true
	@echo "removed"

# Where the distribution packages are built, and why it is not build/release.
#
# Arrow is in neither Debian 13's nor Ubuntu 24.04's archive, so a .deb whose build
# found Arrow -- the release runner has Apache's own -- would depend on it, and
# `apt install ./mole_*.deb` would refuse on a clean system. A distribution package
# may only need what the distribution can give it, so this build leaves Arrow out.
# The Parquet grid reaches the .deb another way: a module built on Ubuntu 26.04,
# the one archive in the family that has Arrow, and recommended rather than
# required. See MOLE-121 and MOLE-459.
# **Three scripts exit 3 to mean "the tool for this is not on this machine", and
# this is the one place that number is written down.** They are
# package-rpm.sh (no docker), package-appimage.sh (no docker) and
# check-artefact-starts.sh (no Xvfb). Two recipes honoured it and `start-check`
# did not -- it ran the check with `|| fail=1`, so a machine with no Xvfb failed
# the target rather than skipping it, which is the opposite of what the script
# was saying. See MOLE-390.
SKIPPED := 3
# And one exits 4: fetch-onnxruntime.sh, when the download did not happen.
UNREACHABLE := 4

PACKAGE_DIR := build/packages
PACKAGE_FLAGS := -DCMAKE_DISABLE_FIND_PACKAGE_Arrow=ON -DCMAKE_DISABLE_FIND_PACKAGE_Parquet=ON
# Where `make deb` builds the libgit2 it links statically. Beside the package tree
# rather than inside it, so starting that tree afresh does not rebuild libgit2.
LIBGIT2_PREFIX := build/libgit2-static
# Where `make deb` has the Parquet module built, in a container. Beside the package
# tree for the same reason.
PARQUET_MODULE_DIR := build/parquet-module
# Where the pinned ONNX Runtime goes, which is where cmake/FindOnnxRuntime.cmake
# looks by default -- inside the source tree, so the containers that build the .rpm
# and the AppImage, which mount the tree read-only at /src, see the same copy.
ONNXRUNTIME_DIR := build/onnxruntime

## onnxruntime: fetch the pinned ONNX Runtime the vision module builds against
##              Microsoft's prebuilt release, checked against its SHA-256 and put
##              in build/onnxruntime, where the build looks for it. Without it the
##              vision module is not built and reading text in images and image
##              search are reported unavailable. Every artefact target fetches it
##              first, and so does every test target. See
##              scripts/fetch-onnxruntime.sh and ADR-0111.
onnxruntime:
	@scripts/fetch-onnxruntime.sh $(ONNXRUNTIME_DIR); status=$$?; \
		[ $$status = 0 ] || [ $$status = $(SKIPPED) ] || exit $$status

## packages: build the .deb, the .rpm and the AppImage, each where it belongs
##           Both come from the install rules, through CPack, so the package and
##           `make install` cannot come apart. Skips one with a reason rather than
##           failing when the tool for it is not on the machine -- and **only**
##           for that: both scripts exit 3 with a printed `skipped:` when the tool
##           is absent and non-zero for every other failure, and these recipes
##           ended in `|| true`, which swallowed both alike. So release.yml's
##           "The .deb, the .rpm and the AppImage" step was green whatever the
##           three builds did, and the release stopped two steps later when
##           `dnf install` could not find a file -- naming the wrong fault.
##           See MOLE-387.
packages: deb rpm appimage

## deb: the .deb, for Debian 13, Ubuntu 24.04 and Ubuntu 26.04
##      Built here -- on 24.04 in a release, the oldest of the three -- with
##      libgit2 linked statically, because no libgit2 soname exists on all three;
##      the pinned version is in scripts/libgit2-static.sh. Qt's `t64` names get
##      their unsuffixed alternatives inside cpack, from
##      packaging/deb-qt-alternatives.cmake. The last step refuses a .deb whose
##      Depends still names a libgit2, which is what a build that quietly found
##      the system's copy instead would produce. See MOLE-458.
##
##      The -U lines forget what an earlier configure of this directory found for
##      libgit2: pkg-config's answers are cached, and a tree first configured
##      before the static copy existed would otherwise keep linking the system's.
##
##      The Parquet module comes from an ubuntu:26.04 container, the one place in
##      the family with Arrow, and is added to the package after cpack with Arrow
##      as Recommends -- see scripts/package-parquet-module.sh and MOLE-459.
##      Without docker it is skipped, said, and the .deb has no Parquet grid.
##      PARQUET_MODULE_PREBUILT names a directory the module was already built
##      into, for a build that has no docker of its own: the release gate builds
##      the .deb inside the baseline Qt's container. See MOLE-550.
deb: onnxruntime
	@command -v dpkg-deb >/dev/null || { echo "  skipped: no dpkg-deb on this machine"; exit 0; }
	@scripts/libgit2-static.sh $(LIBGIT2_PREFIX)
	@if [ -n "$(PARQUET_MODULE_PREBUILT)" ]; then \
		mkdir -p $(PARQUET_MODULE_DIR) && cp $(PARQUET_MODULE_PREBUILT)/mole-parquet.* $(PARQUET_MODULE_DIR)/ \
			&& echo "  the Parquet module, built beforehand in $(PARQUET_MODULE_PREBUILT)"; \
	else \
		scripts/package-parquet-module.sh $(PARQUET_MODULE_DIR); status=$$?; \
		[ $$status = 0 ] || [ $$status = $(SKIPPED) ] || exit $$status; \
	fi
	@module=$(abspath $(PARQUET_MODULE_DIR))/mole-parquet.so; [ -f "$$module" ] || module=; \
		cmake -S . -B $(PACKAGE_DIR) -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DMOLE_BUILD_TESTS=OFF $(PACKAGE_FLAGS) -DCMAKE_PREFIX_PATH=$(abspath $(LIBGIT2_PREFIX)) \
		-DMOLE_DEB_PARQUET_MODULE="$$module" \
		-U 'GIT2_*' -U '__pkg_config_*_GIT2' -U 'pkgcfg_lib_GIT2_*' -U 'MOLE_GIT2_*' >/dev/null
	@cmake --build $(PACKAGE_DIR) --parallel $(JOBS) >/dev/null
	@cd $(PACKAGE_DIR) && cpack -G DEB >cpack-deb.log 2>&1 || { cat cpack-deb.log; exit 1; }
	@tail -1 $(PACKAGE_DIR)/cpack-deb.log
	@depends=$$(dpkg-deb -f $(PACKAGE_DIR)/mole_$(REPO_VERSION)_*.deb Depends); \
		if printf '%s' "$$depends" | grep -q libgit2; then \
			echo "  the .deb depends on a libgit2 package, so it installs on one distribution at most:"; \
			echo "    $$depends"; exit 1; \
		fi; \
		echo "  Depends: $$depends"

## rpm: the .rpm, built in a container of the family it installs on
##      An .rpm built on Debian cannot be installed on an RPM system: rpmbuild
##      records what the binaries link, and Debian's libcurl carries symbol
##      versions no RPM distribution provides. See scripts/package-rpm.sh.
rpm: onnxruntime
	@scripts/package-rpm.sh $(PACKAGE_DIR); status=$$?; 		[ $$status = 0 ] || [ $$status = $(SKIPPED) ] || exit $$status

## appimage: the AppImage, built on the oldest distribution Mole runs on
##           AlmaLinux 9, so glibc 2.34: what it is built on decides what it runs
##           on, and that is a promise rather than a build detail. The figure is in
##           TODO.md and in the release notes as well as in the script.
appimage: onnxruntime
	@scripts/package-appimage.sh $(PACKAGE_DIR); status=$$?; 		[ $$status = 0 ] || [ $$status = $(SKIPPED) ] || exit $$status

## bundle: self-contained folder in dist/ that runs on machines without Qt
##         Built in its own directory with MOLE_WITH_SMB=OFF: libsmbclient is
##         GPL-3.0-or-later, and a self-contained artefact carrying it would be a
##         combined work Mole's Apache-2.0 licence cannot absorb. A local release
##         build, a .deb and an .rpm all keep Windows shares, because there the
##         library comes from the distribution. See ADR-0094.
bundle: onnxruntime
	@cmake -S . -B build/bundle -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DMOLE_BUILD_TESTS=OFF -DMOLE_WITH_SMB=OFF >/dev/null
	@cmake --build build/bundle --parallel $(JOBS)
	@rm -rf dist && mkdir -p dist
	@cmake --install build/bundle --prefix dist/usr >/dev/null
	@# The stripping is scripts/make-bundle.sh's, over the plugin directories it
	@# discovers. This line named `dist/usr/lib/mole/plugins` -- and GNUInstallDirs
	@# gives lib64 on every RPM distribution, so on one of those it matched nothing
	@# and `|| true` hid it. Two copies of a path that the bundler already works
	@# out for itself. See MOLE-296 for what unstripped plugins cost, and MOLE-387.
	@scripts/make-bundle.sh dist
	@cp LICENSE NOTICE THIRD-PARTY-NOTICES.md dist/
	@cp -r licenses dist/
	@scripts/licence-check.sh dist/usr/bin/mole dist

# How a suite is started outside ctest. The same question ctest asks: did it run to
# its last case, not only what it exited with. Without it a walkthrough that stopped
# part way left the rest of the guide's pictures as they were, and said nothing.
# See tests/support/run-suite.cmake and MOLE-558.
RUN_SUITE := cmake -P tests/support/run-suite.cmake --

## screenshots: run the walkthrough and write pictures of each verified state
screenshots: build
	@rm -rf $(BUILD_DIR)/screenshots
	@QT_QPA_PLATFORM=offscreen MOLE_SCREENSHOT_DIR=$(BUILD_DIR)/screenshots \
		$(RUN_SUITE) $(BUILD_DIR)/tests/tst_Walkthrough
	@echo ""
	@echo "  screenshots: $(BUILD_DIR)/screenshots"

## guide-images: refresh the user guide's screenshots from the test suite
##               Only the pictures that actually changed are written, so the diff
##               is the change rather than fifty binary files of rendering noise.
guide-images: screenshots
	@mkdir -p docs/guide/images
	@cmake --build $(BUILD_DIR) --target compare-shots --parallel $(JOBS) >/dev/null
	@changed=$$($(BUILD_DIR)/compare-shots docs/guide/images $(BUILD_DIR)/screenshots \
		--tolerance 8 --pixels 0 --reach 1 --list-changed); \
	count=0; for name in $$changed; do \
		cp $(BUILD_DIR)/screenshots/$$name docs/guide/images/$$name; count=$$((count + 1)); \
	done; \
	echo "  guide images: $$count of $$(ls $(BUILD_DIR)/screenshots/*.png | wc -l) rewritten"

## screenshots-check: take the pictures twice and prove a regeneration is reviewable
##                    Fails when a picture moves with nothing changed. The ones that
##                    are genuinely of something in motion are named in the script.
screenshots-check: build
	@cmake --build $(BUILD_DIR) --target compare-shots tst_Walkthrough --parallel $(JOBS) >/dev/null
	@scripts/check-screenshots.sh $(BUILD_DIR)

## licence-check: verify the Qt LGPL conditions still hold
licence-check:
	@scripts/licence-check.sh

## start-check: start the artefacts on a display of their own and see them come up
##              The check every other one could not make: --version and --plugins
##              answer without a platform plugin, so an artefact that cannot open a
##              window at all passes them. See MOLE-300.
start-check:
	@fail=0; \
	if [ -x dist/mole ]; then \
		scripts/check-artefact-starts.sh dist/mole; status=$$?; \
		[ $$status = 0 ] || [ $$status = $(SKIPPED) ] || fail=1; \
	else echo "  skipped: no bundle in dist/ -- run make bundle"; fi; \
	for image in build/packages/*.AppImage; do \
		[ -f "$$image" ] || continue; \
		scripts/check-artefact-starts.sh "$$image"; status=$$?; \
		[ $$status = 0 ] || [ $$status = $(SKIPPED) ] || fail=1; \
	done; \
	exit $$fail

## clean: remove build artefacts for the current preset
clean:
	@cmake --build $(BUILD_DIR) --target clean 2>/dev/null || true

## distclean: remove every build directory
distclean:
	@rm -rf build dist

## help: list available targets
help:
	@grep -E '^## ' $(MAKEFILE_LIST) | sed 's/## /  make /'
