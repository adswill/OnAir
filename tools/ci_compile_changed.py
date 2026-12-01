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


def affected(build_dir, base, transitive=False):
    """-> (changed paths, absolute source paths to compile, changed header names). transitive: also the sources that reach a changed header
    through other headers (by file name), for the count tools/ci_plan.py uses to decide whether the compile jobs are worth starting."""
    mb = subprocess.run(["git", "merge-base", "HEAD", base], capture_output=True, text=True).stdout.strip()
    if not mb:
        return None, set(), set()
    changed = subprocess.run(["git", "diff", "--name-only", "--diff-filter=AMR", mb, "HEAD"], capture_output=True, text=True).stdout.split()
    srcs = {os.path.abspath(f) for f in changed if f.endswith(SRC) and os.path.exists(f)}
    hdrs = {os.path.basename(f) for f in changed if f.endswith(HDR)}
    if not hdrs:
        return changed, srcs, hdrs
    inc = re.compile(r'^\s*#\s*include\s*[<"](?:[^">]*/)?([^">/]+)[">]', re.M)
    def includes(f):
        try:
            return set(inc.findall(open(f, errors="replace").read()))
        except OSError:
            return set()
    reach = set(hdrs)
    if transitive:   # every header that includes a reached header is reached too (by file name: a little wide, never too narrow)
        heads = {}
        for root in ("core", "app", "tests", "sdk", "server"):
            for dp, _, fs in os.walk(root):
                for n in fs:
                    if n.endswith(HDR):
                        heads.setdefault(n, set()).update(includes(os.path.join(dp, n)))
        grew = True
        while grew:
            grew = False
            for n, deps in heads.items():
                if n not in reach and deps & reach:
                    reach.add(n); grew = True
    for e in json.load(open(os.path.join(build_dir, "compile_commands.json"))):
        f = os.path.abspath(os.path.join(e["directory"], e["file"]))
        if f not in srcs and os.path.exists(f) and includes(f) & reach:
            srcs.add(f)
    return changed, srcs, hdrs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--base", required=True, help="a ref or commit; the change is measured from the merge base with HEAD")
    ap.add_argument("--limit", type=int, default=400)
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    changed, srcs, hdrs = affected(a.build_dir, a.base)
    if changed is None:
        print("no merge base with %s: skipped" % a.base)
        return 0
    db = json.load(open(os.path.join(a.build_dir, "compile_commands.json")))
    bd = os.path.abspath(a.build_dir)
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
