#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
export PATH="/Applications/CMake.app/Contents/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
if ! xcrun --find clang++ >/dev/null 2>&1; then
  echo 'Install Xcode Command Line Tools with xcode-select --install, then try again.'
  exit 1
fi
if ! command -v cmake >/dev/null; then
  echo 'Install CMake 3.22 or newer in Applications from https://cmake.org/download/'
  exit 1
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/KickLock.XXXXXXXX")
stage="$work/KickLock-Mac"
mkdir "$stage"
cmake -S . -B "$work/build" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DKICKLOCK_ENABLE_PLUGINVAL=OFF
cmake --build "$work/build" --parallel 4 --target KickLock_VST3 KickLock_AU HitReadoutTests KickLockV2DspTests
ctest --test-dir "$work/build" -R '^(HitReadoutTests|KickLockV2DspTests)$' --output-on-failure --no-tests=error
for bundle in "$work/build/KickLock_artefacts/Release"/{VST3/KickLock.vst3,AU/KickLock.component}; do
  lipo -verify_arch arm64 x86_64 "$bundle/Contents/MacOS/KickLock"
  codesign --force --sign - "$bundle"
  codesign --verify --strict "$bundle"
  ditto "$bundle" "$stage/$(basename "$bundle")"
done
out="$HOME/Desktop/KickLock-Mac-$(date +%Y%m%d-%H%M%S).zip"
ditto -c -k --sequesterRsrc --keepParent "$stage" "$out"
echo "Created $out"
open -R "$out"
