#!/usr/bin/env bash
#
# The checks a release's artefacts have to pass, in one place, for both the
# machines that run them.
#
# These lived only as steps of .github/workflows/release.yml, which runs after
# the tag is pushed -- so a fault they find burns the version. Four of the first
# nine tags were burned that way: 0.1.1 on an AppImage that would not start,
# 0.1.3 on a plugin that was built and not packed, 0.1.6 on Qt 6.4 API, 0.1.8 on
# a file the AppImage's GCC 11 would not compile. The gate in
# scripts/release.sh now builds the artefacts and runs this script *before* it
# tags; the workflow runs the same script after, so the two cannot drift. See
# MOLE-550.
#
# Usage: scripts/check-artefacts.sh plugins|packages|appimage|all
#   plugins   every plugin built for the bundle is in it (needs make bundle)
#   packages  the .deb and the .rpm install, load their plugins and uninstall,
#             on clean containers (needs make packages)
#   appimage  the AppImage starts on the oldest and newest distributions it
#             promises (needs make packages)
#
# Needs docker for the last two. Run from the top of the repository.
set -euo pipefail

fail() {
    if [ -n "${GITHUB_ACTIONS:-}" ]; then
        echo "::error::$1"
    else
        echo "FAIL: $1" >&2
    fi
    exit 1
}

check_plugins() {
    # Moved here from the workflow step, with the step itself:
    # Found rather than spelled out: GNUInstallDirs gives lib64 on every
    # RPM distribution, and a path with `lib` in it is a path that is right
    # on one family only. See MOLE-387.
    # An empty list matches an empty list, so a build whose plugins all
    # failed would go out green off the comparison below. A release without
    # them is not a release: no sftp, no ftp, no s3, no webdav, no archives.
    local built shipped
    built=$(find build/bundle/plugins -name '*.so' -printf '%f\n' 2>/dev/null | sort)
    shipped=$(find dist/usr -type d -path '*/mole/plugins' -exec find {} -name '*.so' -printf '%f\n' \; | sort)
    if [ -z "$built" ]; then
        fail "nothing was built at build/bundle/plugins -- this check is looking in the wrong place, or the plugins did not build"
    fi
    if [ "$built" != "$shipped" ]; then
        echo "built:   $built"
        echo "shipped: $shipped"
        fail "a plugin was built and not packed -- a feature the artefact has not got"
    fi
    echo "$shipped"
}

check_packages() {
    # Moved here from the workflow step, with the step itself:
    # The codec line beside the two plugin lines, one step further down and for
    # the same reason: a package can install, start, load every Mole plugin and
    # still decode nothing, because Qt Multimedia is a front end that picks its
    # backend at run time. `none` there is not a missing feature but the state
    # that segfaulted this runner in MOLE-314, so it fails here. An uppercase
    # letter after the colon is a codec named; the failing answer begins
    # "none". See MOLE-317.
    #
    # --plugins rather than --version, and this is the check that matters: a
    # package can install, start and answer its version while loading none of
    # the plugins it shipped. Both of these did. GNUInstallDirs gives lib64 on
    # an RPM distribution, so the plugins went to /usr/lib64/mole/plugins and
    # nothing looked there -- no archive browsing and no network drives,
    # reported as nothing at all rather than as a failure. See MOLE-296.
    #
    # **One .deb, three distributions, none of which built it.** The .deb is
    # promised for Debian 13, Ubuntu 24.04 and Ubuntu 26.04, and it was only
    # ever installed here in ubuntu:24.04 -- the distribution that built it, so
    # the names dpkg-shlibdeps had written were the names it found. A released .deb then
    # refused to install on Debian 13 over five of them: libgit2-1.7 and four
    # Qt libraries Debian calls without `t64`. So it is installed in all three
    # on every release. See MOLE-458.
    #
    # The git line is the one the package's Depends can no longer show: the
    # .deb links libgit2 statically, so a build that lost it would install,
    # start and quietly show no repository band.
    #
    # **And the Parquet line differs by distribution, on purpose.** The .deb
    # carries a Parquet module built on Ubuntu 26.04 and recommends the Arrow
    # it links, which only 26.04's archive has. So on 26.04 the install has to
    # bring Arrow in by itself and the module has to load; on the other two
    # the recommends are skipped without an error and Parquet has to be
    # reported as not available -- a module that loaded there, or an install
    # that failed over Arrow, would both be wrong. See MOLE-459.
    # **The one case that is not a clean system: Ubuntu 24.04 with Apache's own
    # Arrow repository added**, which is where somebody who wanted the grid
    # before 26.04 got it. If Apache publishes the Arrow the module links, the
    # Recommends are satisfied there and the module is installed beside an
    # Arrow it could use -- on a glibc, a libstdc++ and a Qt older than the
    # ones it was built against. It must not load and must not crash: Mole
    # starts, and the line says why. If Apache has moved on to a newer Arrow,
    # the recommends are skipped and the same assertions hold. Apache's
    # repository is reached the way the build step above reaches it, through
    # the script that checks its signature. See MOLE-459.
    # **Fedora, and deliberately not the image that built the package.** The
    # check used to run in `fedora:40`, which is what `make rpm` built in --
    # so it asked whether a package installs on the machine that made it, and
    # that question has one answer. An .rpm records the sonames its binaries
    # link and the build container decides them, so what has to be shown is
    # that a *different* system can satisfy them.
    #
    # fedora-minimal is the same release stream and a much smaller package
    # set: the base image carries a few hundred packages that could satisfy a
    # requirement by accident, and the minimal one does not. If the two tags
    # ever disagree about the release this fails, and that is the honest
    # answer for a package whose requirements name minor versions rather than
    # a flake to pin around. See MOLE-389.
    local version image parquet arrow
    version=$(make --no-print-directory version)
    [ -f "build/packages/mole_${version}_amd64.deb" ] || fail "no build/packages/mole_${version}_amd64.deb -- run make packages"
    [ -f "build/packages/mole-${version}-1.x86_64.rpm" ] || fail "no build/packages/mole-${version}-1.x86_64.rpm -- run make packages"
    for image in debian:13 ubuntu:24.04 ubuntu:26.04; do
        echo "--- $image ---"
        if [ "$image" = ubuntu:26.04 ]; then
            parquet='parquet: module loaded, Arrow [0-9]'
            arrow='ls /usr/lib/x86_64-linux-gnu/libarrow.so.* /usr/lib/x86_64-linux-gnu/libparquet.so.*'
        else
            parquet='parquet: not available'
            arrow='true'
        fi
        docker run --rm -v "$PWD/build/packages:/pkg:ro" "$image" bash -c "
          set -e
          export DEBIAN_FRONTEND=noninteractive
          apt-get update -qq >/dev/null
          apt-get install -y -qq /pkg/mole_${version}_amd64.deb >/dev/null
          $arrow
          QT_QPA_PLATFORM=offscreen mole --plugins | tee /tmp/said
          grep -q 'Archive drives' /tmp/said
          grep -q 'Standard network drives' /tmp/said
          grep -qE 'video codecs it reports: [A-Z]' /tmp/said
          grep -qE 'git state: read through libgit2 [0-9]' /tmp/said
          grep -qE '$parquet' /tmp/said
          grep -qE 'vision: module loaded, ONNX Runtime [0-9]' /tmp/said
          test -f /usr/share/applications/mole.desktop
          apt-get remove -y -qq mole >/dev/null
          test ! -e /usr/bin/mole" || fail "the .deb does not install and load on $image"
    done
    echo "--- ubuntu:24.04 with Apache's Arrow repository ---"
    docker run --rm -v "$PWD/build/packages:/pkg:ro" -v "$PWD/scripts:/scripts:ro" ubuntu:24.04 bash -c "
      set -e
      export DEBIAN_FRONTEND=noninteractive
      apt-get update -qq >/dev/null
      apt-get install -y -qq sudo ca-certificates curl gnupg lsb-release >/dev/null
      /scripts/arrow-apt-source.sh >/dev/null
      apt-get install -y -qq /pkg/mole_${version}_amd64.deb >/dev/null
      QT_QPA_PLATFORM=offscreen mole --plugins | tee /tmp/said
      grep -q 'Archive drives' /tmp/said
      grep -q 'parquet: not available' /tmp/said" || fail "the .deb does not install beside Apache's Arrow repository"
    echo "--- Fedora ---"
    docker run --rm -v "$PWD/build/packages:/pkg:ro" \
        registry.fedoraproject.org/fedora-minimal:latest bash -c "
      set -e
      dnf install -y -q /pkg/mole-${version}-1.x86_64.rpm >/dev/null
      QT_QPA_PLATFORM=offscreen mole --plugins | tee /tmp/said
      grep -q 'Archive drives' /tmp/said
      grep -q 'Standard network drives' /tmp/said
      grep -qE 'video codecs it reports: [A-Z]' /tmp/said
      grep -qE 'vision: module loaded, ONNX Runtime [0-9]' /tmp/said
      test -f /usr/share/applications/mole.desktop
      dnf remove -y -q mole >/dev/null
      test ! -e /usr/bin/mole" || fail "the .rpm does not install and load on Fedora"
}

check_appimage() {
    # Moved here from the workflow step, with the step itself:
    # The plugins it carries, for the reason the packages check them too.
    # **What the media section may say here changed with MOLE-322, and this
    # check did not.** It asked for `video codecs it reports:` -- which is
    # what an artefact carrying a distribution's ffmpeg answers, and the
    # AppImage deliberately carries none since MOLE-322: libx264, libx265,
    # libxvidcore and libfdk-aac are GPL-2+ or non-free and an Apache-2.0
    # artefact cannot absorb them, so the codec stack is the host's. These
    # containers have no ffmpeg, so the honest answer is *none that will
    # load* -- and a release refused itself on this line six steps before
    # Publish, for asking the artefact to be what it had stopped being.
    # Run 33608556641.
    #
    # So what is asked now is the half that is the artefact's own: the
    # module is compiled in, and the plugin it looks for is the ffmpeg one.
    # Those are what MOLE-317 was about -- a bundle carrying no Qt media
    # backend at all, which no other check here can see, because this
    # compares Mole's plugins and Qt's are a different tree.
    # And it says which of the outcomes it found rather than nothing at all.
    # On a container with no codec libraries that is the middle one, and
    # saying so is MOLE-316's whole subject: a missing decoder is an
    # ordinary answer that names what to install, not a silence.
    # The vision module, with the runtime it carries beside it: neither
    # comes from the host, so both have to be inside the image and load
    # there. See ADR-0111.
    local version image said
    version=$(make --no-print-directory version)
    [ -f "build/packages/mole-${version}-x86_64.AppImage" ] || fail "no build/packages/mole-${version}-x86_64.AppImage -- run make packages"
    said=$(mktemp)
    for image in ubuntu:22.04 ubuntu:24.04; do
        echo "--- $image ---"
        docker run --rm -v "$PWD/build/packages:/pkg:ro" \
            -e APPIMAGE_EXTRACT_AND_RUN=1 -e DEBIAN_FRONTEND=noninteractive "$image" bash -c "
              set -e
              apt-get update -qq >/dev/null
              apt-get install -y -qq libglx0 libopengl0 libgl1 libegl1 \
                libxrender1 libxcb-render0 libxfixes3 libxcb-cursor0 >/dev/null
              cp /pkg/mole-${version}-x86_64.AppImage /tmp/m && chmod +x /tmp/m
              cd /tmp && QT_QPA_PLATFORM=offscreen HOME=/tmp ./m --plugins" \
            | tee "$said" || fail "the AppImage does not start on $image"
        grep -qF "Mole ${version}" "$said" || fail "the AppImage on $image does not say it is Mole ${version}"
        grep -q 'Archive drives' "$said" || fail "the AppImage on $image has no archive drives"
        grep -q 'Standard network drives' "$said" || fail "the AppImage on $image has no network drives"
        grep -q 'multimedia module: built in' "$said" || fail "the AppImage on $image has no multimedia module"
        grep -q 'media backend asked for: ffmpeg' "$said" || fail "the AppImage on $image does not ask for ffmpeg"
        grep -qE 'backend found: (yes|none that will load)' "$said" || fail "the AppImage on $image did not look for a media backend"
        grep -qE 'vision: module loaded, ONNX Runtime [0-9]' "$said" || fail "the AppImage on $image has no vision module"
    done
    rm -f "$said"
}

case "${1:-}" in
    plugins) check_plugins ;;
    packages) check_packages ;;
    appimage) check_appimage ;;
    all)
        check_plugins
        check_packages
        check_appimage
        ;;
    *)
        echo "usage: $0 plugins|packages|appimage|all" >&2
        exit 2
        ;;
esac
