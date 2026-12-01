#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
"""How much of OnAir compiles for the browser (WebAssembly, Emscripten) as it is: the 5.0 web version, measuring step.

Takes the native build's compile_commands.json, compiles every OnAir C/C++ file again with emcc/em++ (syntax and
template check only, -fsyntax-only) and sorts each failure by its cause from the first error.
    python3 tools/web/wasm_measure.py build/compile_commands.json OUT_DIR
Writes OUT_DIR/files.json (one row per file) and OUT_DIR/summary.md (per folder and per cause)."""
import collections, json, os, re, shlex, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
# the first error decides the cause; the first pattern that matches wins
CAUSES = [
    ("usb", r"libusb|hackrf\.h|rtl-sdr\.h|airspy|SoapySDR|bladeRF|iio\.h|uhd/|sdrplay|libftdi|ftd2xx|libLimeSuite|mirsdrapi"),
    ("ffmpeg", r"libav(codec|format|util|device)|libsw(scale|resample)"),
    ("network", r"sys/socket|netinet/|arpa/inet|netdb\.h|winsock|ifaddrs|openssl|curl"),
    ("process", r"\bfork\b|\bexecv|\bpopen\b|posix_spawn|sys/wait|signal\.h|\bkill\b|spawn"),
    ("dynamic loading", r"dlfcn|dlopen|dlsym|LoadLibrary"),
    ("serial / terminal", r"termios|sys/ioctl|IOKit|serial"),
    ("simd", r"immintrin|emmintrin|xmmintrin|smmintrin|tmmintrin|arm_neon|__m128|__m256|_mm_|_mm256_|vld1|cpuid"),
    ("graphics", r"GLFW|glfw|GL/|OpenGL|gl[A-Z][a-zA-Z]+\b|GL_|imgui_impl_metal|Metal|Cocoa|objc"),
    ("audio device", r"miniaudio|portaudio|CoreAudio|AudioToolbox|alsa|pulse"),
    ("os specific", r"windows\.h|mach/|sys/sysctl|sys/mman|sys/resource|pthread_setaffinity|sched_setaffinity|IOKit|CoreFoundation|unistd"),
    ("generated file", r"generated/|\.inc' file not found"),
    ("missing header", r"file not found"),
]


def emcmd(entry):
    """The native command turned into an emscripten syntax check."""
    args = entry.get("arguments") or shlex.split(entry["command"])
    while args and os.path.basename(args[0]) in ("ccache", "sccache"):
        args = args[1:]
    src = entry["file"]
    cxx = not src.endswith(".c")
    out = ["em++" if cxx else "emcc"]
    skip = False
    for a in args[1:]:
        if skip:
            skip = False
            continue
        if a in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
            continue
        if a in ("-c", "-MD", "-MMD") or a.startswith(("-march", "-mtune", "-mcpu", "-mfpu", "-fuse-ld", "-mavx", "-msse", "-mfma", "-mf16c", "-mbmi", "-mpopcnt")):
            continue
        if a == src or os.path.abspath(os.path.join(entry["directory"], a)) == os.path.abspath(src):
            continue
        out.append(a)
    # threads and SIMD on, as the web build will use (SharedArrayBuffer behind COOP/COEP headers; SSE intrinsics mapped to wasm SIMD)
    out += ["-pthread", "-msimd128", "-msse4.1", "-fsyntax-only", "-Wno-everything", "-ferror-limit=3", src]
    return out


def classify(err):
    first = next((ln for ln in err.splitlines() if " error: " in ln or ln.startswith("error:")), err.strip().splitlines()[0] if err.strip() else "")
    for name, pat in CAUSES:
        if re.search(pat, first):
            return name, first
    return "other", first


def check(entry):
    cmd = emcmd(entry)
    try:
        p = subprocess.run(cmd, cwd=entry["directory"], capture_output=True, text=True, timeout=600)
        ok, err = p.returncode == 0, p.stderr
    except subprocess.TimeoutExpired:
        ok, err = False, "error: timeout after 600 s"
    rel = os.path.relpath(entry["file"], ROOT)
    row = {"file": rel, "ok": ok}
    if not ok:
        row["cause"], row["first_error"] = classify(err)
        row["first_error"] = row["first_error"][:400]
    return row


def area(rel):
    parts = rel.split("/")
    if parts[0] in ("core", "app") and len(parts) > 2:
        return "/".join(parts[:3]) if parts[1] == "src" else "/".join(parts[:2])
    return "/".join(parts[:2])


def main():
    cc, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    entries, seen = [], set()
    for e in json.load(open(cc)):
        rel = os.path.relpath(e["file"], ROOT)
        if rel.startswith(("build", "tests/", "tools/")) or rel in seen:
            continue
        seen.add(rel)
        entries.append(e)
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        rows = list(ex.map(check, entries))
    rows.sort(key=lambda r: r["file"])
    json.dump(rows, open(os.path.join(out, "files.json"), "w"), indent=1)

    total, okn = len(rows), sum(r["ok"] for r in rows)
    by_cause = collections.Counter(r["cause"] for r in rows if not r["ok"])
    by_area = collections.defaultdict(lambda: [0, 0])
    for r in rows:
        a = by_area[area(r["file"])]
        a[0] += 1
        a[1] += r["ok"]
    lines = ["# OnAir for the browser: what compiles as it is", "",
             f"**{okn} of {total} files** ({100 * okn / max(total, 1):.1f} %) compile with Emscripten unchanged (threads and SIMD on).", "",
             "## Failures by cause", "", "| Cause | Files |", "|---|---|"]
    lines += [f"| {c} | {n} |" for c, n in by_cause.most_common()]
    lines += ["", "## By folder (worst first)", "", "| Folder | Files | Compile | % |", "|---|---|---|---|"]
    for a, (n, k) in sorted(by_area.items(), key=lambda x: (x[1][1] / x[1][0], -x[1][0])):
        lines.append(f"| {a} | {n} | {k} | {100 * k / n:.0f} |")
    lines += ["", "## First errors per cause (up to 8 each)", ""]
    for c, _ in by_cause.most_common():
        lines.append(f"### {c}")
        for r in [r for r in rows if not r["ok"] and r["cause"] == c][:8]:
            lines.append(f"- `{r['file']}`: {r['first_error'].split(' error: ')[-1][:200]}")
        lines.append("")
    open(os.path.join(out, "summary.md"), "w").write("\n".join(lines))
    print("\n".join(lines[:12]))


if __name__ == "__main__":
    main()
