#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#
# One part of a release package's compile (release.yml, docs/CI-FAST.md 5.0). A packaging script calls this right after its configure when
# ONAIR_PREBUILD_PART=k/N is set, then exits: the part compiles every N-th object of the package's targets (tools/ci_objs.py) into the ccache
# file store $ONAIR_PART_CACHE, which release.yml uploads. The package job reads all the parts and its own build is then cache hits and links:
# the 4.9 packages compiled 3106 files on one runner each (55-106 min).
#   tools/package/prebuild_part.sh <build dir> <target>...
set -euo pipefail
B=${1:?build dir}; shift
: "${ONAIR_PREBUILD_PART:?k/N}" "${ONAIR_PART_CACHE:?ccache file store dir}"
mkdir -p "$ONAIR_PART_CACHE"
export CCACHE_REMOTE_STORAGE="file://$ONAIR_PART_CACHE" CCACHE_SECONDARY_STORAGE="file://$ONAIR_PART_CACHE"   # 4.8+ and the older name (Ubuntu 22.04: ccache 4.5)
J=$( (nproc || sysctl -n hw.ncpu) 2>/dev/null )
ccache -z > /dev/null
python3 tools/ci_objs.py --build-dir "$B" --targets /dev/null --extra "$*" --part "$ONAIR_PREBUILD_PART" --run -j "$J"
ccache -s
echo "part $ONAIR_PREBUILD_PART: $(du -sh "$ONAIR_PART_CACHE" | cut -f1) in $ONAIR_PART_CACHE"
