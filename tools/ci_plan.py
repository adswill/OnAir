#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

"""How many shards each platform of ci.yml gets (docs/CI-FAST.md (4.7)).

Runs tools/ci_select.py once per platform on the whole selection (shard 1/1), reads its estimated test seconds (tools/ci_times.tsv: seconds
under ctest -j4 on a 4-core runner) and gives each platform enough shards that one shard's tests take about --minutes of wall time, within
the platform's maximum (GitHub's free plan runs 20 jobs at once, 5 of them macOS). Writes the matrices as GitHub outputs:
  linux=<json>  macos=<json>  windows=<json>    (strategy.matrix: fromJSON(needs.lint.outputs.linux))
  fanout=1|0  fanout_<plat>=1|0  compile_<plat>=<json> (linux, macos, windows)   (the compile jobs: plat, os, part, of)
and a table for the step summary. A small change gets one shard per platform instead of four that each pay the set-up and build.
fanout: the selection reaches the core (scope wide or full), so a cold build is likely: the compile jobs split the compile first
(tools/ci_objs.py) and the shards read their ccache parts. A small change (area, smoke) skips them: their start-up would cost more.
"""
import argparse, json, math, os, re, subprocess, sys

PLATS = {   # plat: (job name, runner, most shards)
    "linux": ("Linux x86_64", "ubuntu-24.04", 12),   # 5.0: 12 + macOS 3 + Windows 3 fit the free plan's 20 jobs once the compile jobs end
    "macos": ("macOS arm64", "macos-15", 4),     # the free plan runs 5 macOS jobs at once
    "windows": ("Windows", "windows-2022", 4),
}

# GitHub Pro (owner 2026-12-01): 40 jobs at once, still 5 macOS. CI_MAX_JOBS (repository variable, ci.yml passes it) widens Linux and Windows
WIDE = {"linux": 28, "windows": 8}   # with CI_MAX_JOBS >= 40: 28 + 8 + macOS 4 = 40
REDUCED = {"linux": 7}   # a worker's check (platforms linux): leaves runners for the other workers' quick.yml checks

# compile jobs per platform when the selection reaches the core
COMPILE_PARTS = {"linux": 6, "macos": 4, "windows": 6}

def warm_caches():
    """-> the platforms that have a warm ccache this run can restore (ccache-<plat>-warm-*, on this ref or main), or None when the cache
    list cannot be read (then nobody counts as warm). A skipped compile split on a cold cache would leave every shard compiling all of it."""
    repo, ref = os.environ.get("GITHUB_REPOSITORY"), os.environ.get("GITHUB_REF")
    if not repo:
        return None
    r = subprocess.run(["gh", "api", "--paginate", "repos/%s/actions/caches?per_page=100&key=ccache-" % repo,
                        "--jq", ".actions_caches[] | [.key, .ref] | @tsv"], capture_output=True, text=True)
    if r.returncode != 0:
        return None
    warm = set()
    for line in r.stdout.splitlines():
        key, _, cref = line.partition("\t")
        m = re.match(r"ccache-(\w+)-warm-", key)
        if m and cref in (ref, "refs/heads/main"):
            warm.add(m.group(1))
    return warm

def estimate(args, plat):
    out = os.path.join(args.work, "plan-" + plat)
    cmd = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "ci_select.py"), "--build-dir", args.build_dir,
           "--scope", args.scope, "--shard", "1/1", "--times", args.times, "--plat", plat, "--out", out]
    if args.base: cmd += ["--base", args.base]
    if plat != "linux": cmd += ["--no-slow"] + (["--subset", args.subset] if args.subset else [])
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        sys.exit("ci_plan: ci_select failed for " + plat)
    m = re.search(r"estimated_test_seconds=([0-9.]+)", r.stdout)
    n = re.search(r"tests=(\d+)", r.stdout)
    sc = re.search(r"scope=(\w+)", r.stdout)
    return float(m.group(1)) if m else 0.0, int(n.group(1)) if n else 0, sc.group(1) if sc else ""

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--scope", default="auto")
    ap.add_argument("--base", default="")
    ap.add_argument("--times", default="tools/ci_times.tsv")
    ap.add_argument("--minutes", type=float, default=5.0, help="wall minutes of tests per shard to aim for")
    ap.add_argument("--slots", type=float, default=3.2, help="tests ctest -j4 keeps running on average (measured 2.96-3.4)")
    ap.add_argument("--work", default="ci-plan")
    ap.add_argument("--fanout-min", type=int, default=150, help="source files a change must reach before the compile jobs start")
    ap.add_argument("--subset", default=os.environ.get("SUBSET", ""), help="macOS/Windows subset R/i (tools/ci_select.py --subset)")
    ap.add_argument("--platforms", default="all", help="all, or linux (an agent's wide check: the Linux shards only)")
    ap.add_argument("--github-output", default=os.environ.get("GITHUB_OUTPUT", ""))
    a = ap.parse_args()
    budget = a.minutes * 60 * a.slots
    max_jobs = int(os.environ.get("CI_MAX_JOBS") or 20)
    rows, outs, scopes = [], {}, set()
    for plat, (name, os_, most) in PLATS.items():
        est, n_tests, sc = estimate(a, plat)
        scopes.add(sc)
        # an integration batch (wide) and the nightly / release run (full) take every shard they need; a worker's Linux-only check fewer
        most = WIDE.get(plat, most) if max_jobs >= 40 else most
        cap = REDUCED.get(plat, most) if a.platforms == "linux" and max_jobs < 40 else most
        n = max(1, min(cap, math.ceil(est / budget))) if n_tests else 1
        outs[plat] = json.dumps({"include": [{"name": name, "os": os_, "shard": k, "of": n, "plat": plat} for k in range(1, n + 1)]},
                                separators=(",", ":"))
        rows.append((plat, n_tests, est, n, est / n / a.slots / 60))
    fan = bool(scopes & {"wide", "full"})
    skip_plats = set()
    # 5.0: the compile jobs (16 runners, 2-4 min of set-up each) only pay when the change makes many files compile again. A wide change
    # that reaches few source files (through its headers, transitively) leaves them to the shards, which start from the warm cache.
    if fan and "full" not in scopes and a.base:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import ci_compile_changed
        changed, srcs, _ = ci_compile_changed.affected(a.build_dir, a.base, transitive=True)
        warm = warm_caches() or set()
        if changed is not None and len(srcs) < a.fanout_min:
            cold = [p for p in COMPILE_PARTS if p not in warm]
            print("the change reaches %d source files (fewer than %d): compile jobs only for the platforms without a warm cache: %s\n"
                  % (len(srcs), a.fanout_min, ", ".join(cold) or "none"))
            skip_plats = {p for p in COMPILE_PARTS if p in warm}
    plats = [p for p in COMPILE_PARTS if a.platforms == "all" or p == a.platforms]
    for p in COMPILE_PARTS:   # one compile job per platform, so the Linux shards do not wait for the macOS parts
        outs["compile_" + p] = json.dumps({"include": [{"plat": p, "os": PLATS[p][1], "part": k, "of": COMPILE_PARTS[p]}
                                                       for k in range(1, COMPILE_PARTS[p] + 1)]}, separators=(",", ":"))
        outs["fanout_" + p] = "1" if fan and p in plats and p not in skip_plats else "0"
    outs["fanout"] = "1" if fan and any(p not in skip_plats for p in plats) else "0"
    print("compile jobs: %s (scope %s, platforms %s)\n" % (", ".join("%s %d" % (p, COMPILE_PARTS[p]) for p in plats) if fan else "none",
                                                           "/".join(sorted(scopes)), a.platforms))
    print("| platform | tests | estimated test seconds | shards | minutes of tests per shard |")
    print("|---|---|---|---|---|")
    for p, t, e, n, m in rows:
        print("| %s | %d | %.0f | %d | %.1f |" % (p, t, e, n, m))
    if a.github_output:
        with open(a.github_output, "a") as f:
            for p, v in outs.items():
                f.write("%s=%s\n" % (p, v))

if __name__ == "__main__":
    main()
