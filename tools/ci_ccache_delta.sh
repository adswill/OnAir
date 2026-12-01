#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#
# A branch's ccache "delta": only the cache files this branch's builds wrote, not the whole cache (docs/CI-FAST.md, 5.0).
# Every quick.yml run used to save its full ccache (0.5 GB) under its branch. Ten active branches filled GitHub's 10 GB cache store and
# pushed out main's shared warm caches, so macOS, Windows and the release builds kept starting cold. Now the shared warm cache is restored
# read-only, the branch's own delta is laid over it, and only the files that are new after the build (plus the old delta still present)
# are saved again: a few MB for an ordinary change.
#
#   tools/ci_ccache_delta.sh restore <dir>   lay the restored delta <dir> (may be missing) over $CCACHE_DIR, list the files present now
#   tools/ci_ccache_delta.sh collect <dir>   copy the delta (new files + the old delta still present) into <dir> for saving
set -euo pipefail
D=${CCACHE_DIR:-.ccache}
W=$PWD
list() { (cd "$D" && find . -type f ! -name stats ! -name '*.lock' ! -name CACHEDIR.TAG ! -path './tmp/*' | LC_ALL=C sort); }
case "${1:-}" in
  restore)
    mkdir -p "$D"
    if [ -d "${2:?dir}" ]; then
      (cd "$2" && find . -type f | LC_ALL=C sort) > "$W/.ccache-delta-old.lst"
      cp -a "$2/." "$D/"
      rm -rf "$2"
    else
      : > "$W/.ccache-delta-old.lst"
    fi
    list > "$W/.ccache-before.lst"
    echo "ccache: $(wc -l < "$W/.ccache-before.lst") files, of them $(wc -l < "$W/.ccache-delta-old.lst") from this branch's delta"
    ;;
  collect)
    out=${2:?dir}
    rm -rf "$out"; mkdir -p "$out"
    [ -f "$W/.ccache-before.lst" ] || { echo "ccache delta: no restore list, nothing collected"; exit 0; }
    list > "$W/.ccache-after.lst"
    { LC_ALL=C comm -13 "$W/.ccache-before.lst" "$W/.ccache-after.lst"
      LC_ALL=C comm -12 "$W/.ccache-delta-old.lst" "$W/.ccache-after.lst"; } | LC_ALL=C sort -u > "$W/.ccache-delta.lst"
    if [ -s "$W/.ccache-delta.lst" ]; then
      (cd "$D" && tar -cf - -T "$W/.ccache-delta.lst") | tar -xf - -C "$out"
      [ -z "${GITHUB_OUTPUT:-}" ] || echo "files=$(wc -l < "$W/.ccache-delta.lst" | tr -d ' ')" >> "$GITHUB_OUTPUT"   # quick.yml saves only a non-empty delta
    fi
    echo "ccache delta: $(wc -l < "$W/.ccache-delta.lst") files, $(du -sh "$out" | cut -f1)"
    ;;
  *) echo "usage: $0 restore|collect <dir>" >&2; exit 2 ;;
esac
