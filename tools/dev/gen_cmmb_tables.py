#!/usr/bin/env python3
"""Extract the normative tables of GY/T 220.1-2006 (CMMB physical layer) from the
official PDF into C++ source.

  Annex C : COL_ORDER, the codeword bit mapping vector (9216 entries) for the
            rate 1/2 code (C1) and the rate 3/4 code (C2).
  Annex D : the LDPC parity-check matrix H, given as the column index of every
            non-zero element of each row: D1 = rate 1/2 (4608 rows), D2 = rate
            3/4 (2304 rows).

The PDF prints Annex C as a flowing list of numbers and Annex D as a table whose
row label carries the row number ("N: c1 c2 ...").  poppler's -bbox-layout gives
the word coordinates, so the rows are rebuilt by geometry: every visual line is
split at its labels and each label owns the numbers that follow it.

Usage:  python3 extract_tables.py <pdf> <out.cpp>
"""
import re
import subprocess
import sys
import tempfile
import os
from collections import defaultdict


def bbox_pages(pdf, first, last):
    with tempfile.NamedTemporaryFile(suffix=".html", delete=False) as t:
        path = t.name
    subprocess.run(["pdftotext", "-bbox-layout", "-f", str(first), "-l", str(last),
                    pdf, path], check=True)
    html = open(path, encoding="utf-8").read()
    os.unlink(path)
    pages = []
    for p in re.findall(r"<page width[^>]*>(.*?)</page>", html, re.S):
        lines = []
        for ln in re.findall(r"<line [^>]*>(.*?)</line>", p, re.S):
            words = re.findall(
                r'<word xMin="([0-9.]+)" yMin="([0-9.]+)" xMax="([0-9.]+)" yMax="([0-9.]+)">(.*?)</word>',
                ln, re.S)
            if words:
                lines.append((round(float(words[0][1]), 1),
                              float(words[0][0]),
                              [w[4] for w in words]))
        pages.append(lines)
    return pages


def annex_c(pdf):
    """Return (col_order_rate_1_2, col_order_rate_3_4), each a permutation of 0..9215."""
    flat = []
    for lines in bbox_pages(pdf, 36, 58):
        body = [(y, x, ws) for (y, x, ws) in lines if 80 < y < 780]
        body.sort(key=lambda t: (t[0], t[1]))
        for _, _, ws in body:
            flat.extend(ws)
    i1, i2 = flat.index("C1"), flat.index("C2")
    nums = lambda s: [int(w) for w in s if re.fullmatch(r"\d+", w)]
    c1, c2 = nums(flat[i1:i2]), nums(flat[i2:])
    assert len(c1) == 9216 and len(c2) == 9216, (len(c1), len(c2))
    assert sorted(c1) == list(range(9216)) and sorted(c2) == list(range(9216))
    return c1, c2


def rows_of_page(lines):
    """Every labelled row of one page: {row number: [column indices]}."""
    byy = defaultdict(list)
    for y, x, ws in lines:
        if 80 < y < 780:
            byy[y].append((x, ws))
    out = {}
    for y in sorted(byy):
        words = []
        for x, ws in sorted(byy[y], key=lambda t: t[0]):
            words.extend(ws)
        cur = None
        for w in words:
            if re.fullmatch(r"\d+:", w):
                cur = int(w[:-1])
                out.setdefault(cur, [])
            elif cur is not None and re.fullmatch(r"\d+", w):
                out[cur].append(int(w))
    return out


def annex_d(pdf):
    """Return (rows_rate_1_2, rows_rate_3_4): each a list of row tuples."""
    pages = bbox_pages(pdf, 59, 166)
    # the page that carries the "D2 3/4 LDPC..." heading: everything after it on
    # that page belongs to D2, everything before it still to D1
    split_page, split_y = None, None
    for pi, lines in enumerate(pages):
        for y, x, ws in lines:
            if "D2" in ws and 80 < y < 780:
                split_page, split_y = pi, y
                break
        if split_page is not None:
            break
    assert split_page is not None, "D2 heading not found"

    d1, d2 = {}, {}
    for pi, lines in enumerate(pages):
        for y in sorted({y for y, _, _ in lines if 80 < y < 780}):
            if pi < split_page or (pi == split_page and y < split_y):
                d1.update({k: v for k, v in rows_of_page([(y, 0, [])]).items()})
        rows = rows_of_page(lines)
        if pi < split_page:
            d1.update(rows)
        elif pi > split_page:
            d2.update(rows)
        else:
            for y in sorted({y for y, _, _ in lines if 80 < y < 780}):
                part = rows_of_page([l for l in lines if l[0] == y])
                if y < split_y:
                    d1.update(part)
                else:
                    d2.update(part)

    def finish(store, n, name):
        out = []
        for r in range(n):
            v = store.get(r)
            assert v and len(set(v)) == len(v), f"{name} row {r}: {v}"
            out.append(v)
        return out

    h1 = finish(d1, 4608, "D1")
    h2 = finish(d2, 2304, "D2")
    return h1, h2


def annex_a(pdf):
    """The 256 transmitter identification sequences of Annex A (8 MHz: 191 bits, 2 MHz: 37 bits)."""
    import subprocess, tempfile, os
    txt = subprocess.run(["pdftotext", "-layout", pdf, "-"], check=True,
                         capture_output=True, text=True).stdout
    rows = {}
    started = False
    for line in txt.split("\n"):
        if "表 A1" in line and "发射机标识序列" in line:
            started = True
        if not started:
            continue
        m = re.match(r"\s*(\d{1,3})\s+([0-9A-F]{40,})\s+([0-9A-F]{10})\s*$", line)
        if m:
            rows[int(m.group(1))] = (m.group(2), m.group(3))
        if len(rows) == 256:
            break
    assert len(rows) == 256, len(rows)
    return rows


def main():
    pdf, out = sys.argv[1], sys.argv[2]
    c1, c2 = annex_c(pdf)
    d1, d2 = annex_d(pdf)
    txid = annex_a(pdf)
    w1 = sorted({len(r) for r in d1})
    w2 = sorted({len(r) for r in d2})
    print(f"D1 rows={len(d1)} weights={w1}  D2 rows={len(d2)} weights={w2}")

    with open(out, "w", encoding="utf-8") as f:
        f.write("""// The normative tables of GY/T 220.1-2006 (CMMB, the broadcast channel):
// the LDPC codeword bit mapping vector (Annex C) and the parity-check matrix H
// (Annex D), for the rate 1/2 code (C1 / D1) and the rate 3/4 code (C2 / D2).
//
// Generated from the official PDF (https://www.nrta.gov.cn/art/2020/6/2/art_3715_51445.html)
// by tools/dev/gen_cmmb_tables.py -- do not edit by hand; regenerate instead.
//
// COL_ORDER[i] is the index of the codeword bit that is transmitted in position i.
// H[r][*] are the columns of row r of H that hold a 1.

#include "dect2/cmmb/cmmb_ldpc.h"

namespace dect2::cmmb {

const uint16_t kColOrderHalf[9216] = {
""")
        for i in range(0, 9216, 16):
            f.write("    " + " ".join(f"{c1[i + j]:5d}," for j in range(16)) + "\n")
        f.write("};\n\nconst uint16_t kColOrderThreeQuarters[9216] = {\n")
        for i in range(0, 9216, 16):
            f.write("    " + " ".join(f"{c2[i + j]:5d}," for j in range(16)) + "\n")
        f.write("};\n\n")
        for name, rows in (("kH1", d1), ("kH3q", d2)):
            f.write(f"const uint16_t {name}[{len(rows)}][{len(rows[0])}] = {{\n")
            for r in rows:
                f.write("    {" + ",".join(f"{c:5d}" for c in r) + "},\n")
            f.write("};\n\n")
        f.write("} // namespace dect2::cmmb\n")
    # the transmitter identification sequences, packed most significant bit first
    tx8 = [[0, 0, 0] for _ in range(256)]
    tx2 = [0] * 256
    for idx, (h8, h2) in txid.items():
        bits8 = [int(b) for b in bin(int(h8, 16))[2:].zfill(192)]
        v = 0
        for i, b in enumerate(bits8[:191]):
            if b:
                v |= 1 << (190 - i)
        tx8[idx] = [(v >> 64) & 0xFFFFFFFFFFFFFFFF, (v >> 32) & 0xFFFFFFFFFFFFFFFF, v & 0xFFFFFFFFFFFFFFFF]
        bits2 = [int(b) for b in bin(int(h2, 16))[2:].zfill(40)]
        v2 = 0
        for i, b in enumerate(bits2[:37]):
            if b:
                v2 |= 1 << (36 - i)
        tx2[idx] = v2
    with open(out.replace(".cpp", "_txid.cpp"), "w", encoding="utf-8") as f:
        f.write("""// The transmitter identification sequences of Annex A of GY/T 220.1-2006 (CMMB): 256 sequences of
// 191 bits (8 MHz) and 37 bits (2 MHz), packed most significant bit first. The sequences 0..127 are the
// region codes (even slots), 128..255 the transmitter codes (odd slots).
//
// Generated from the official PDF by tools/dev/gen_cmmb_tables.py -- do not edit by hand.

#include "dect2/cmmb/cmmb_defs.h"

namespace dect2::cmmb {

const uint64_t kTxIdTable8M[256][3] = {
""")
        for i in range(256):
            a, b, c = tx8[i]
            f.write(f"    {{0x{a:016X}ULL, 0x{b:016X}ULL, 0x{c:016X}ULL}},\n")
        f.write("};\n\nconst uint64_t kTxIdTable2M[256] = {\n")
        for i in range(256):
            f.write(f"    0x{tx2[i]:016X}ULL,\n")
        f.write("};\n\n} // namespace dect2::cmmb\n")
    print(f"wrote {out}: COL_ORDER 2x9216, H {len(d1)}+{len(d2)} rows, and the TxID table")


if __name__ == "__main__":
    main()
