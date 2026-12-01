#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#
# Configure and build the Linux release programs into build/ (release.yml). With ONAIR_PREBUILD_PART=k/N only that compile part
# (tools/package/prebuild_part.sh): the parts and the package job must configure exactly alike, so both run this script.
#   tools/package/build_linux_release.sh <version>
set -euo pipefail
cd "$(dirname "$0")/../.."
VER=${1:?version}
cmake -G Ninja -S . -B build -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DCMAKE_BUILD_TYPE=Release -DDECT2_BUILD_APP=ON -DDECT2_BUILD_TESTS=ON -DDECT2_HAVE_HAMLIB=ON -DDECT2_WITH_TLS=ON -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=ON -DDECT2_FFMPEG_PREFIX="$HOME/ffmpeg" -DDECT2_RADIO_LIB_DIR="$PWD/build/radiolibs" -DONAIR_VERSION="$VER"
T="dect2 dect2cli dect2scan onair-server onair-extcap"
[ -z "${ONAIR_PREBUILD_PART:-}" ] || exec tools/package/prebuild_part.sh build $T
cmake --build build -j "$(nproc)" --target $T
ccache -s
