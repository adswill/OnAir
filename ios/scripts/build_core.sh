#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

# Builds the receiver core for the iPhone (simulator or device) and lists its static libraries for the Xcode project.
#   ios/scripts/build_core.sh simulator|device
# Output: ios/build/<target>/*.a and ios/build/<target>.filelist (read by project.yml). Needs the headers of FFmpeg, libusb and HackRF
# (brew install pkg-config ninja ffmpeg libusb hackrf; android/tools/stage_host_headers.sh), the same as .github/workflows/ios.yml.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
case "${1:-simulator}" in
  simulator) SDK=iphonesimulator; RUST=aarch64-apple-ios-sim ;;
  device)    SDK=iphoneos;        RUST=aarch64-apple-ios ;;
  *) echo "usage: $0 simulator|device"; exit 2 ;;
esac
T="${1:-simulator}"
B="$ROOT/build-ios-$T"
OUT="$ROOT/ios/build/$T"
if [ -z "${PKG_CONFIG_LIBDIR:-}" ]; then
  "$ROOT/android/tools/stage_host_headers.sh" "$ROOT/ios/build/host-headers"
  export PKG_CONFIG_LIBDIR="$ROOT/ios/build/host-headers/lib/pkgconfig"
fi
rustup target add "$RUST" >/dev/null
cmake -S "$ROOT" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$SDK" -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DDECT2_BUILD_APP=OFF -DDECT2_BUILD_TESTS=OFF -DDECT2_WITH_SOAPY=OFF -DDECT2_HAVE_HAMLIB=OFF -DDECT2_WITH_RFNM=OFF
cmake --build "$B" --target dect2core -j "$(sysctl -n hw.ncpu)" > "$B.log" 2>&1 || { grep -nE "error|undefined" "$B.log" | head -60; tail -n 30 "$B.log"; exit 1; }
rm -rf "$OUT"; mkdir -p "$OUT"
find "$B" -name '*.a' -exec cp {} "$OUT"/ \;
ls "$OUT"/*.a | sed "s|^|$OUT/|; s|$OUT/$OUT/|$OUT/|" > "$ROOT/ios/build/$T.filelist"
echo "libraries:"; cat "$ROOT/ios/build/$T.filelist"
