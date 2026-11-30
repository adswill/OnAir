#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#
# Generates the base matrices of the KAAL v5 QC-LDPC family (n = 2304, Z = 96, rates 1/2, 2/3, 3/4, 5/6) and prints them as C++ tables
# for core/src/kaal/kaal_fec.cpp. Our own construction (no published matrix is copied):
#   - 24 block columns: kb = 24 - m information columns, then m parity columns p_0..p_{m-1};
#   - dual-diagonal parity part: p_0 sits in rows 0 (shift 1), mid = m/2 (shift 0) and m-1 (shift 1); p_r (r >= 1) in rows r-1 and r (shift 0);
#     so the encoder is a linear recurrence (see ldpc2304Encode in kaal_fec.cpp);
#   - information columns of weight 3, row weights kept balanced, shifts random;
#   - the base matrix is 4-cycle free over the whole expanded matrix (base condition checked exactly: for rows r1 != r2 and columns c1 != c2
#     all present, h[r1][c1] - h[r1][c2] - h[r2][c1] + h[r2][c2] mod Z != 0), so girth >= 6.
# Usage: gen_ldpc2304_tables.py            (prints the C++ tables and checks them)
#        gen_ldpc2304_tables.py --sim      (also a quick layered min-sum BPSK/AWGN estimate, numpy)
import random, sys
import numpy as np

Z, NB = 96, 24
RATES = {"12": 12, "23": 8, "34": 6, "56": 4}   # name -> block rows m  (k = (24 - m) * 96)


def four_cycle_free(h, m):
    for r1 in range(m):
        for r2 in range(r1 + 1, m):
            for c1 in range(NB):
                for c2 in range(c1 + 1, NB):
                    a, b, c, d = h[r1][c1], h[r1][c2], h[r2][c1], h[r2][c2]
                    if min(a, b, c, d) < 0:
                        continue
                    if (a - b - c + d) % Z == 0:
                        return False
    return True


def build(m, seed):
    rnd = random.Random(seed)
    kb = NB - m
    mid = m // 2
    for attempt in range(20000):
        h = [[-1] * NB for _ in range(m)]
        # parity part (fixed)
        h[0][kb] = 1
        h[mid][kb] = 0
        h[m - 1][kb] = 1
        for r in range(1, m):
            h[r - 1][kb + r] = 0
            h[r][kb + r] = 0
        deg = [sum(1 for c in range(NB) if h[r][c] >= 0) for r in range(m)]
        ok = True
        for j in range(kb):
            order = sorted(range(m), key=lambda r: (deg[r], rnd.random()))
            rows = order[:3]
            placed = False
            for _ in range(200):
                shifts = [rnd.randrange(Z) for _ in rows]
                for r, s in zip(rows, shifts):
                    h[r][j] = s
                if four_cycle_free(h, m):
                    placed = True
                    break
                for r in rows:
                    h[r][j] = -1
            if not placed:
                ok = False
                break
            for r in rows:
                deg[r] += 1
        if ok and four_cycle_free(h, m):
            return h, attempt
    raise RuntimeError("no girth-6 matrix found")


def expand(h, m):
    H = np.zeros((m * Z, NB * Z), dtype=np.uint8)
    for r in range(m):
        for c in range(NB):
            if h[r][c] >= 0:
                for i in range(Z):
                    H[r * Z + i, c * Z + (i + h[r][c]) % Z] = 1
    return H


def shift(v, s):
    return np.roll(v, -s)          # w[i] = v[(i + s) % Z]


def encode(h, m, info):
    """The encoder the C++ code implements: s_r from the information blocks, p0 = sum s_r, chain for p_1..p_{m-1}."""
    kb = NB - m
    mid = m // 2
    blocks = [info[j * Z:(j + 1) * Z] for j in range(kb)]
    s = []
    for r in range(m):
        v = np.zeros(Z, dtype=np.uint8)
        for j in range(kb):
            if h[r][j] >= 0:
                v ^= shift(blocks[j], h[r][j])
        s.append(v)
    p = [None] * m
    p[0] = np.zeros(Z, dtype=np.uint8)
    for r in range(m):
        p[0] ^= s[r]
    p[1] = s[0] ^ shift(p[0], 1)
    for r in range(1, m - 1):
        p[r + 1] = s[r] ^ p[r] ^ (p[0] if r == mid else 0)
    return np.concatenate(blocks + p).astype(np.uint8)


def cpp_table(name, h, m):
    lines = [f"static const int {name}[{m}][{NB}] = {{"]
    for r in range(m):
        lines.append("    {" + ",".join(f"{x:d}" for x in h[r]) + "},")
    lines.append("};")
    return "\n".join(lines)


def check_all(name, h, m, seed):
    H = expand(h, m)
    rnd = np.random.default_rng(seed)
    for _ in range(5):
        info = rnd.integers(0, 2, (NB - m) * Z, dtype=np.uint8)
        c = encode(h, m, info)
        assert not ((H.astype(np.int64) @ c.astype(np.int64)) % 2).any(), name + " encoder does not satisfy H"
    # girth >= 6 on the expanded matrix: two check rows share at most one variable
    G = H.astype(np.float32)
    ov = G @ G.T
    np.fill_diagonal(ov, 0)
    assert ov.max() <= 1, name + " has a 4-cycle"
    return H


def llr_decode(H_rows, H_cols, llr, max_iter, alpha=0.9):
    """Layered normalised min-sum on frames (numpy, vectorised over frames): H_rows[k] = variables of check k."""
    F, N = llr.shape
    post = llr.copy()
    R = [np.zeros((F, len(v)), dtype=np.float32) for v in H_rows]
    def ok():
        s = np.zeros((F, len(H_rows)), dtype=np.uint8)
        for k, v in enumerate(H_rows):
            s[:, k] = np.bitwise_xor.reduce((post[:, v] < 0).astype(np.uint8), axis=1)
        return s.sum(axis=1) == 0
    done = ok()
    for it in range(max_iter):
        if done.all():
            break
        for k, v in enumerate(H_rows):
            q = post[:, v] - R[k]
            a = np.abs(q)
            srt = np.sort(a, axis=1)
            m1, m2 = srt[:, 0:1], srt[:, 1:2]
            i1 = np.argmin(a, axis=1)[:, None]
            sign_all = np.where(q < 0, -1.0, 1.0)
            tsign = np.prod(sign_all, axis=1, keepdims=True)
            mag = np.where(np.arange(len(v))[None, :] == i1, m2, m1)
            r = alpha * tsign * sign_all * mag
            R[k] = r.astype(np.float32)
            post[:, v] = q + r
        done = done | ok()
    return post, done


if __name__ == "__main__":
    sim = "--sim" in sys.argv
    tables = {}
    for name, m in RATES.items():
        h, tries = build(m, 2304 + m)
        H = check_all(name, h, m, m)
        tables[name] = (h, m)
        print(f"// rate {name}: m={m}, k={(NB - m) * Z}, tries {tries}")
        print(cpp_table("kBase2304_" + name, h, m))
        print()
    if sim:
        rng = np.random.default_rng(1)
        for name, (h, m) in tables.items():
            H = expand(h, m)
            rows = [np.nonzero(H[k])[0] for k in range(m * Z)]
            k_info = (NB - m) * Z
            R = (k_info) / (NB * Z)
            for ebn0 in [float(x) for x in sys.argv[sys.argv.index("--sim") + 1].split(",")] if len(sys.argv) > sys.argv.index("--sim") + 1 and not sys.argv[sys.argv.index("--sim") + 1].startswith("-") else [2.5]:
                frames = 400
                sigma2 = 1.0 / (2 * R * 10 ** (ebn0 / 10))
                info = rng.integers(0, 2, (frames, k_info), dtype=np.uint8)
                cw = np.stack([encode(h, m, info[f]) for f in range(frames)])
                x = 1.0 - 2.0 * cw
                y = x + rng.normal(0, np.sqrt(sigma2), x.shape)
                llr = (2.0 * y / sigma2).astype(np.float32)
                post, done = llr_decode(rows, None, llr, 50)
                hard = (post[:, :k_info] < 0).astype(np.uint8)
                fer = 1.0 - (hard == info).all(axis=1).mean()
                print(f"sim rate {name} Eb/N0 {ebn0:.2f} dB FER {fer:.4g} ({frames} frames)")
