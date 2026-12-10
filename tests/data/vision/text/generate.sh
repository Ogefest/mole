#!/bin/sh
# Regrows the text fixtures in this directory from generate.cpp. See README.md.
#
# Not part of the build, and nothing runs it: the PNGs and .txt files are what the
# repository keeps. Run it when the scenes change, look at every picture, and
# commit them together.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# shellcheck disable=SC2046
g++ -std=c++20 -fPIC -O1 -o "$work/generate" "$here/generate.cpp" \
    $(pkg-config --cflags --libs Qt6Gui Qt6Core)
cd "$here"
QT_QPA_PLATFORM=offscreen "$work/generate"
