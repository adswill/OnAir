#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

"""A ratchet for wrapped paragraphs in the panels (docs/UI-RULES.md, rule 10).

Help text goes behind a (?) (helpHint() in app/ui/ui_common.h), never in an always-visible paragraph. This check counts ImGui::TextWrapped( calls per
file under app/ and fails when a file has more than the baseline in tools/lint/ui_text_wrapped_baseline.txt, so the number only goes down. A call
inside a tooltip counts too; move it to helpHint()/wrapTooltip() or lower the count elsewhere in the same file.

  python3 tools/lint/ui_text_wrapped.py            check against the baseline
  python3 tools/lint/ui_text_wrapped.py --update   write the baseline (after removing calls; it refuses to raise any count)
  python3 tools/lint/ui_text_wrapped.py --force-update   write the baseline as it is (a new panel that needs a few)
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
BASE = ROOT / "tools" / "lint" / "ui_text_wrapped_baseline.txt"
PATTERN = re.compile(r"\bTextWrapped\s*\(")


def counts():
    out = {}
    files = sorted((ROOT / "app").rglob("*.cpp"))
    for f in files:
        if not f.exists():
            continue
        n = len(PATTERN.findall(f.read_text(encoding="utf-8", errors="replace")))
        if n:
            out[f.relative_to(ROOT).as_posix()] = n
    return out


def read_base():
    out = {}
    if BASE.exists():
        for line in BASE.read_text().splitlines():
            if line.strip() and not line.startswith("#"):
                n, name = line.split(None, 1)
                out[name.strip()] = int(n)
    return out


def write_base(c):
    lines = ["# TextWrapped calls per file (tools/lint/ui_text_wrapped.py); lower numbers only"]
    lines += ["%d %s" % (n, name) for name, n in sorted(c.items())]
    BASE.write_text("\n".join(lines) + "\n")


def main(argv):
    now, base = counts(), read_base()
    if "--update" in argv or "--force-update" in argv:
        if "--update" in argv:
            worse = [k for k, n in now.items() if n > base.get(k, 0)]
            if worse:
                print("refusing to raise the baseline for: " + ", ".join(worse) + " (--force-update to accept)")
                return 1
        write_base(now)
        print("baseline written: %d files, %d literals" % (len(now), sum(now.values())))
        return 0
    over = [(k, n, base.get(k, 0)) for k, n in now.items() if n > base.get(k, 0)]
    for k, n, b in over:
        print("%s: %d TextWrapped calls (baseline %d): use helpHint() (a short label and a (?) tooltip) instead" % (k, n, b))
    print("TextWrapped calls in panels: %d (baseline %d)" % (sum(now.values()), sum(base.values())))
    return 1 if over else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
