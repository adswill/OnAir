// SPDX-License-Identifier: BSD-2-Clause AND MIT AND GPL-3.0-or-later
// CATS LDPC decoder: the CCSDS TC128/TC256/TC512 and TM2048/TM8192 (rate 1/2) sparse parity checks, expanded at first use, and a
// normalized min-sum decoder written for OnAir.
// The compact parity-check definitions (HI/HP prototypes, theta and phi constants) are taken from labrador-ldpc by Adam Greig
// (compact_parity_checks.rs, https://github.com/adamgreig/labrador-ldpc), which mirrors CCSDS 231.1-O-1 and 131.0-B.
// labrador-ldpc: Copyright 2017 Adam Greig. Permission is hereby granted, free of charge, to any person obtaining a copy of this
// software and associated documentation files (the "Software"), to deal in the Software without restriction, including without
// limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to the following conditions: the above copyright notice and
// this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
// WITHOUT WARRANTY OF ANY KIND; see the labrador-ldpc LICENSE for the full disclaimer.
// The generator matrices are in cats_ldpc_tables.cpp (libCATS, BSD-2-Clause, credited there).
#include "dect2/cats/cats.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace dect2 {
namespace cats {

namespace {
constexpr uint8_t HI = 1 << 6, HP = 2 << 6;
const uint8_t kTc128[3][4][8] = {
    {
        {0x40, 0x42, 0x4E, 0x46, 0x00, 0x40, 0x4D, 0x40},
        {0x46, 0x40, 0x40, 0x41, 0x40, 0x00, 0x40, 0x47},
        {0x44, 0x41, 0x40, 0x4E, 0x4B, 0x40, 0x00, 0x43},
        {0x40, 0x41, 0x49, 0x40, 0x4E, 0x41, 0x40, 0x00},
    },
    {
        {0x47, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x4F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x4F, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x4D, 0x00, 0x00, 0x00, 0x00},
    },
    {
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    },
};
const uint8_t kTc256[3][4][8] = {
    {
        {0x40, 0x4F, 0x59, 0x40, 0x00, 0x54, 0x4C, 0x40},
        {0x5C, 0x40, 0x5D, 0x58, 0x40, 0x00, 0x41, 0x54},
        {0x48, 0x40, 0x40, 0x41, 0x5D, 0x40, 0x00, 0x55},
        {0x52, 0x5E, 0x40, 0x40, 0x59, 0x5A, 0x40, 0x00},
    },
    {
        {0x5F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x5E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x5C, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x5E, 0x00, 0x00, 0x00, 0x00},
    },
    {
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    },
};
const uint8_t kTc512[3][4][8] = {
    {
        {0x40, 0x5E, 0x72, 0x59, 0x00, 0x6B, 0x7E, 0x40},
        {0x78, 0x40, 0x72, 0x57, 0x40, 0x00, 0x65, 0x5A},
        {0x50, 0x40, 0x40, 0x5B, 0x78, 0x40, 0x00, 0x6B},
        {0x63, 0x78, 0x7E, 0x40, 0x7A, 0x43, 0x40, 0x00},
    },
    {
        {0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x7D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x77, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x4B, 0x00, 0x00, 0x00, 0x00},
    },
    {
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    },
};
const uint8_t kTmR12[3][4][8] = {
    {
        {0x00, 0x00, 0x40, 0x00, 0x40, 0, 0, 0},
        {0x40, 0x40, 0x00, 0x40, 0x81, 0, 0, 0},
        {0x40, 0x84, 0x00, 0x86, 0x40, 0, 0, 0},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0, 0, 0},
    },
    {
        {0x00, 0x00, 0x00, 0x00, 0x80, 0, 0, 0},
        {0x00, 0x00, 0x00, 0x00, 0x82, 0, 0, 0},
        {0x00, 0x85, 0x00, 0x87, 0x00, 0, 0, 0},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0, 0, 0},
    },
    {
        {0x00, 0x00, 0x00, 0x00, 0x00, 0, 0, 0},
        {0x00, 0x00, 0x00, 0x00, 0x83, 0, 0, 0},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0, 0, 0},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0, 0, 0},
    },
};
const uint8_t kTheta[26] = {3, 0, 1, 2, 2, 3, 0, 1, 0, 1, 2, 0, 2, 3, 0, 1, 2, 0, 1, 2, 0, 1, 2, 1, 2, 3};
const uint16_t kPhi512[4][26] = {
    {16, 103, 105, 0, 50, 29, 115, 30, 92, 78, 70, 66, 39, 84, 79, 70, 29, 32, 45, 113, 86, 1, 42, 118, 33, 126},
    {0, 53, 74, 45, 47, 0, 59, 102, 25, 3, 88, 65, 62, 68, 91, 70, 115, 31, 121, 45, 56, 54, 108, 14, 30, 116},
    {0, 8, 119, 89, 31, 122, 1, 69, 92, 47, 11, 31, 19, 66, 49, 81, 96, 38, 83, 42, 58, 24, 25, 92, 38, 120},
    {0, 35, 97, 112, 64, 93, 99, 94, 103, 91, 3, 6, 39, 113, 92, 119, 74, 73, 116, 31, 127, 98, 23, 38, 18, 62},
};
const uint16_t kPhi2048[4][26] = {
    {108, 126, 238, 481, 96, 28, 59, 225, 323, 28, 386, 305, 34, 510, 147, 199, 347, 391, 165, 414, 97, 158, 86, 168, 506, 489},
    {0, 375, 436, 350, 260, 84, 318, 382, 169, 213, 67, 313, 242, 188, 1, 306, 397, 80, 33, 7, 447, 336, 424, 134, 152, 492},
    {0, 219, 16, 263, 415, 403, 184, 279, 198, 307, 432, 240, 454, 294, 479, 289, 373, 104, 141, 270, 439, 333, 399, 14, 277, 412},
    {0, 312, 503, 388, 48, 7, 185, 328, 254, 202, 285, 11, 168, 127, 8, 437, 475, 85, 419, 459, 468, 209, 311, 211, 510, 320},
};

struct Spec { int M, cols, rows, k, nTot; const uint8_t (*proto)[4][8]; const uint16_t (*phi)[26]; };

const Spec& spec(int id) {
    static const Spec s[5] = {
        {16, 8, 4, 64, 128, kTc128, nullptr},
        {32, 8, 4, 128, 256, kTc256, nullptr},
        {64, 8, 4, 256, 512, kTc512, nullptr},
        {512, 5, 3, 1024, 2560, kTmR12, kPhi512},
        {2048, 5, 3, 4096, 10240, kTmR12, kPhi2048},
    };
    return s[id];
}

// Sparse parity-check matrix in two views: checks -> variables, variables -> edges.
struct Graph {
    int nv = 0, nc = 0;
    std::vector<int> rowStart, col, varStart, varEdge;
};

Graph build(int id) {
    const Spec& sp = spec(id);
    const int M = sp.M, lg = (int)std::lround(std::log2(M / 4.0));
    Graph g;
    g.nv = sp.cols * M; g.nc = sp.rows * M;
    std::vector<std::vector<int>> rows((size_t)g.nc);
    for (int r = 0; r < sp.rows; r++)
        for (int c = 0; c < sp.cols; c++)
            for (int s = 0; s < 3; s++) {
                const uint8_t v = sp.proto[s][r][c];
                if (!v) continue;
                const int val = v & 0x3F;
                for (int chk = 0; chk < M; chk++) {
                    int var;
                    if ((v & 0xC0) == HI) var = c * M + ((chk + val) & (M - 1));
                    else if ((v & 0xC0) == HP) {
                        const int q = chk >> lg;
                        var = c * M + (((kTheta[val] + q) % 4) << lg) + ((sp.phi[q][val] + chk) & (M / 4 - 1));
                    } else continue;
                    rows[(size_t)(r * M + chk)].push_back(var);
                }
            }
    g.rowStart.push_back(0);
    for (auto& r : rows) {
        std::sort(r.begin(), r.end());
        for (size_t i = 0; i < r.size();) {   // two edges to the same variable add to zero
            if (i + 1 < r.size() && r[i] == r[i + 1]) { i += 2; continue; }
            g.col.push_back(r[i]); i++;
        }
        g.rowStart.push_back((int)g.col.size());
    }
    std::vector<int> cnt((size_t)g.nv + 1, 0);
    for (int v : g.col) cnt[(size_t)v + 1]++;
    for (int i = 0; i < g.nv; i++) cnt[(size_t)i + 1] += cnt[(size_t)i];
    g.varStart = cnt;
    g.varEdge.assign(g.col.size(), 0);
    std::vector<int> fill(cnt.begin(), cnt.end() - 1);
    for (size_t e = 0; e < g.col.size(); e++) g.varEdge[(size_t)fill[(size_t)g.col[e]]++] = (int)e;
    return g;
}

const Graph& graph(int id) {
    static Graph gs[5];
    static std::once_flag f[5];
    std::call_once(f[id], [id] { gs[id] = build(id); });
    return gs[id];
}
}  // namespace

bool ldpcDecode(int id, const std::vector<float>& llr, std::vector<uint8_t>& data, int maxIter) {
    if (id < 0 || id > 4) return false;
    const Spec& sp = spec(id);
    const Graph& g = graph(id);
    if (llr.size() < (size_t)sp.nTot) return false;
    // inside the decoder a positive value means bit 0
    std::vector<float> ch((size_t)g.nv), post((size_t)g.nv), v2c(g.col.size()), c2v(g.col.size(), 0.f);
    for (int i = 0; i < g.nv; i++) ch[(size_t)i] = -llr[(size_t)i];
    for (size_t e = 0; e < g.col.size(); e++) v2c[e] = ch[(size_t)g.col[e]];
    post = ch;
    auto syndromeOk = [&] {
        for (int c = 0; c < g.nc; c++) {
            int p = 0;
            for (int e = g.rowStart[(size_t)c]; e < g.rowStart[(size_t)c + 1]; e++) p ^= post[(size_t)g.col[(size_t)e]] < 0;
            if (p) return false;
        }
        return true;
    };
    bool ok = syndromeOk();
    const float alpha = 0.8f;
    for (int it = 0; it < maxIter && !ok; it++) {
        for (int c = 0; c < g.nc; c++) {
            const int a = g.rowStart[(size_t)c], b = g.rowStart[(size_t)c + 1];
            float m1 = 1e30f, m2 = 1e30f; int i1 = -1; bool neg = false;
            for (int e = a; e < b; e++) {
                const float v = v2c[(size_t)e], av = std::fabs(v);
                neg ^= v < 0;
                if (av < m1) { m2 = m1; m1 = av; i1 = e; } else if (av < m2) m2 = av;
            }
            for (int e = a; e < b; e++) {
                const float m = (e == i1 ? m2 : m1) * alpha;
                c2v[(size_t)e] = ((v2c[(size_t)e] < 0) != neg) ? -m : m;
            }
        }
        for (int v = 0; v < g.nv; v++) {
            float s = ch[(size_t)v];
            for (int j = g.varStart[(size_t)v]; j < g.varStart[(size_t)v + 1]; j++) s += c2v[(size_t)g.varEdge[(size_t)j]];
            post[(size_t)v] = s;
            for (int j = g.varStart[(size_t)v]; j < g.varStart[(size_t)v + 1]; j++) {
                const size_t e = (size_t)g.varEdge[(size_t)j];
                v2c[e] = std::max(-100.f, std::min(100.f, s - c2v[e]));
            }
        }
        ok = syndromeOk();
    }
    data.assign((size_t)sp.k / 8, 0);
    for (int i = 0; i < sp.k; i++) if (post[(size_t)i] < 0) data[(size_t)i / 8] |= (uint8_t)(0x80 >> (i % 8));
    return ok;
}

}  // namespace cats
}  // namespace dect2
