#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
"""Compile the files a change touched before anything else, so a compile error shows in minutes (docs/CI-FAST.md, 5.0).

The changed .cpp/.c/.mm files, plus the source files that include a changed header directly (by its file name), at most --limit objects,
compiled with ninja -k 0 (every error of them in one round). quick.yml runs it before its build; ci.yml runs it in a job of its own that
cancels the whole run when it fails, instead of letting the compile jobs and every shard find the same error 15-30 minutes later.
  tools/ci_compile_changed.py --build-dir build --base <ref> [--limit 400] [--dry-run]
Exit status: ninja's (0 when there is nothing to compile).
"""
import argparse, json, os, re, subprocess, sys

SRC = (".cpp", ".c", ".cc", ".mm")
HDR = (".h", ".hpp", ".inc")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--base", required=True, help="a ref or commit; the change is measured from the merge base with HEAD")
    ap.add_argument("--limit", type=int, default=400)
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    mb = subprocess.run(["git", "merge-base", "HEAD", a.base], capture_output=True, text=True).stdout.strip()
    if not mb:
        print("no merge base with %s: skipped" % a.base)
        return 0
    changed = subprocess.run(["git", "diff", "--name-only", "--diff-filter=AMR", mb, "HEAD"], capture_output=True, text=True).stdout.split()
    srcs = {os.path.abspath(f) for f in changed if f.endswith(SRC) and os.path.exists(f)}
    hdrs = {os.path.basename(f) for f in changed if f.endswith(HDR)}
    db = json.load(open(os.path.join(a.build_dir, "compile_commands.json")))
    bd = os.path.abspath(a.build_dir)
    if hdrs:
        rx = re.compile(r'^\s*#\s*include\s*[<"](?:[^">]*/)?(%s)[">]' % "|".join(re.escape(h) for h in sorted(hdrs)), re.M)
        for e in db:
            f = os.path.abspath(os.path.join(e["directory"], e["file"]))
            if f in srcs or not os.path.exists(f):
                continue
            try:
                if rx.search(open(f, errors="replace").read()):
                    srcs.add(f)
            except OSError:
                pass
    objs = []
    for e in db:
        f = os.path.abspath(os.path.join(e["directory"], e["file"]))
        if f in srcs and "output" in e:
            o = e["output"]   # ninja wants build-relative targets (CMake on macOS writes absolute paths here)
            objs.append(os.path.relpath(o, bd) if os.path.isabs(o) else o)
    objs = sorted(set(objs))[: a.limit]
    print("%d changed files since %s (%d sources, %d headers): %d objects to compile first" % (len(changed), a.base, len(srcs), len(hdrs), len(objs)))
    if not objs or a.dry_run:
        return 0
    sys.stdout.flush()
    return subprocess.run(["ninja", "-C", a.build_dir, "-k", "0"] + objs).returncode


if __name__ == "__main__":
    sys.exit(main())
