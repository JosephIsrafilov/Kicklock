#!/usr/bin/env bash
set -euo pipefail

build_dir=${1:?expected CMake build directory}
archive=${2:?expected output ZIP path}
case "$archive" in /*) ;; *) archive="$PWD/$archive" ;; esac
bundle="$build_dir/KickLock_artefacts/Release/VST3/KickLock.vst3"
module=KickLock.vst3/Contents/x86_64-linux/KickLock.so
test -s "$build_dir/KickLock_artefacts/Release/VST3/$module"

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
cp -a "$bundle" "$stage/"
cp README.md CHANGELOG.md "$stage/"
(cd "$stage" && cmake -E tar cf "$archive" --format=zip KickLock.vst3 README.md CHANGELOG.md)
unzip -tq "$archive"
mkdir "$stage/extracted"
unzip -q "$archive" -d "$stage/extracted"
cmp "$stage/$module" "$stage/extracted/$module"
