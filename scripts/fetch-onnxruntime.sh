#!/usr/bin/env bash
#
# ONNX Runtime, Microsoft's prebuilt release, unpacked into a prefix for the
# vision module to build against and to carry. See ADR-0111.
#
# **Why a prebuilt release rather than a distribution package.** The vision module
# (src/modules/vision) runs both the OCR models and the image-search models on
# ONNX Runtime, and reading text in images must need nothing installed on the
# system. No distribution the .deb is for packages a usable ONNX Runtime, and the
# prebuilt library depends on glibc 2.28 and libstdc++ and nothing else, so it is
# carried beside the module, the way the Parquet module carries nothing and asks
# for Arrow -- the opposite answer, for the opposite reason.
#
# **The pin is here and nowhere else.** Bumping it is changing ORT_VERSION and both
# digests together, from the `digest` GitHub publishes for each asset of the new
# release (https://github.com/microsoft/onnxruntime/releases). The measured numbers
# in ADR-0108 were taken with the same version through its Python package.
#
# Usage:
#   scripts/fetch-onnxruntime.sh <prefix> [retries]
#
# Leaves `<prefix>/include`, `<prefix>/lib/libonnxruntime.so.<version>` and the
# licence files. Fetched once per pin: a prefix already holding this version is
# left as it is.
#
# Exits 3 where there is nothing to fetch for this machine, and 4 when the download
# did not happen. The second is a number of its own because `make test` carries on
# without the runtime where an artefact target must not, and neither may carry on
# over an archive that is not the pinned one, which is every other failure here. See
# MOLE-561.
#
set -euo pipefail

ORT_VERSION="1.32.0"
# Linux only: the module is a Linux module, and the macOS and Windows artefacts are
# not built with it yet. Said, and exit 3, the number every packaging script here
# uses for "the tool for this is not on this machine".
if [ "$(uname -s)" != Linux ]; then
    echo "  skipped: the vision module is built on Linux only, and this is $(uname -s)"
    exit 3
fi
case "$(uname -m)" in
    x86_64)
        ORT_ARCH="x64"
        ORT_SHA256="bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503"
        ;;
    aarch64)
        ORT_ARCH="aarch64"
        ORT_SHA256="81a46251dd90da4122f4b9ceb4433f836fbc79ee1eddffca7c09033af81a1939"
        ;;
    *)
        echo "  skipped: no ONNX Runtime $ORT_VERSION release for $(uname -m)"
        exit 3
        ;;
esac
ORT_NAME="onnxruntime-linux-$ORT_ARCH-$ORT_VERSION"
ORT_URL="https://github.com/microsoft/onnxruntime/releases/download/v$ORT_VERSION/$ORT_NAME.tgz"

[ $# = 1 ] || [ $# = 2 ] || { echo "usage: $0 <prefix> [retries]" >&2; exit 2; }
RETRIES="${2:-8}"
mkdir -p "$1"
PREFIX="$(cd "$1" && pwd)"
STAMP="$PREFIX/.onnxruntime-$ORT_VERSION-$ORT_SHA256"

if [ -f "$STAMP" ] && [ -f "$PREFIX/lib/libonnxruntime.so.$ORT_VERSION" ]; then
    echo "  ONNX Runtime $ORT_VERSION is already at $PREFIX"
    exit 0
fi

WORK="$PREFIX/.work"
rm -rf "$WORK"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

# Retried, and a server error counts, as libgit2-static.sh does it.
if ! curl -sSfL --retry "$RETRIES" --retry-all-errors --connect-timeout 30 -o "$WORK/ort.tgz" "$ORT_URL"; then
    echo "ONNX Runtime $ORT_VERSION could not be downloaded" >&2
    exit 4
fi
got=$(sha256sum "$WORK/ort.tgz" | cut -d" " -f1)
if [ "$got" != "$ORT_SHA256" ]; then
    echo "ONNX Runtime $ORT_VERSION: expected sha256 $ORT_SHA256, got $got -- refusing to use it" >&2
    exit 1
fi
tar -xzf "$WORK/ort.tgz" -C "$WORK"

# Everything the module needs and everything its licence asks to travel with it.
# The archive's own lib/cmake and lib/pkgconfig are left behind: both name
# `lib64` and `include/onnxruntime`, which the archive does not have, so neither
# can be used. cmake/FindOnnxRuntime.cmake finds the library itself.
rm -rf "$PREFIX/include" "$PREFIX/lib"
mkdir -p "$PREFIX/lib"
cp -a "$WORK/$ORT_NAME/include" "$PREFIX/include"
cp -a "$WORK/$ORT_NAME/lib/libonnxruntime.so"* "$PREFIX/lib/"
cp "$WORK/$ORT_NAME/LICENSE" "$PREFIX/LICENSE"
cp "$WORK/$ORT_NAME/ThirdPartyNotices.txt" "$PREFIX/ThirdPartyNotices.txt"
cp "$WORK/$ORT_NAME/VERSION_NUMBER" "$PREFIX/VERSION_NUMBER"
rm -f "$PREFIX"/.onnxruntime-*
touch "$STAMP"
echo "  ONNX Runtime $ORT_VERSION ($ORT_ARCH) is at $PREFIX"
