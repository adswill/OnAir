// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV motion-adaptive deinterlace (core/include/dect2/atv/atv_deint.h), both parities of the kept field:
//   a static test card keeps its full vertical resolution (the output is the woven picture, line for line),
//   a moving bar leaves no combing teeth and the kept lines do not change,
//   a moving diagonal edge is reproduced as a straight edge on every line (no stair step, no blur across the edge).
#include "dect2/atv/atv_deint.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace dect2;
using Buf = std::vector<uint8_t>;

static int g_bad = 0;
#define CHECK(c, ...) do { if (!(c)) { g_bad++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const int W = 64, H = 64;

// one woven luma plane in, the progressive plane out, for the kept field of parity keep
static Buf deint(const Buf& cur, const Buf& prev, int keep) {
    std::vector<uint8_t> motion;
    Buf out((size_t)W * H, 0);
    atvDeintMotion(cur.data(), prev.data(), W, H, keep, motion);
    atvDeintPlane(cur.data(), motion, W, H, keep, 14, out.data());
    return out;
}

// combing: the largest amount by which a missing line sticks out of both the line above and the line below it
static int teeth(const Buf& p, int keep) {
    int worst = 0;
    for (int y = 1; y + 1 < H; y++) {
        if ((y & 1) == (keep & 1)) continue;
        for (int x = 0; x < W; x++) {
            const int up = std::abs((int)p[(size_t)y * W + x] - (int)p[(size_t)(y - 1) * W + x]);
            const int dn = std::abs((int)p[(size_t)y * W + x] - (int)p[(size_t)(y + 1) * W + x]);
            const int t = up < dn ? up : dn;
            if (t > worst) worst = t;
        }
    }
    return worst;
}

int main() {
    for (int keep = 0; keep < 2; keep++) {
        // ---- static test card: a value per line (full vertical detail); previous picture identical, so nothing moved
        Buf card((size_t)W * H);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) card[(size_t)y * W + x] = (uint8_t)((y * 37) ^ (x * 5));
        Buf out = deint(card, card, keep);
        int changed = 0;
        for (size_t i = 0; i < card.size(); i++) if (out[i] != card[i]) changed++;
        CHECK(changed == 0, "static card, keep %d: %d pixels left the woven picture", keep, changed);

        // ---- moving bar: the kept field has the bar at 20..39, the older field at 16..35, the picture before at 12..31
        Buf bar((size_t)W * H), barPrev((size_t)W * H);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const bool keptLine = (y & 1) == keep;
                const int x0 = keptLine ? 20 : 16;
                bar[(size_t)y * W + x] = (x >= x0 && x < x0 + 20) ? 200 : 20;
                barPrev[(size_t)y * W + x] = (x >= 12 && x < 32) ? 200 : 20;
            }
        CHECK(teeth(bar, keep) >= 128, "moving bar, keep %d: the input has no combing to repair (test broken)", keep);
        out = deint(bar, barPrev, keep);
        int kept = 0;
        for (int y = 0; y < H; y++)
            if ((y & 1) == keep) for (int x = 0; x < W; x++) if (out[(size_t)y * W + x] != bar[(size_t)y * W + x]) kept++;
        CHECK(kept == 0, "moving bar, keep %d: %d kept lines changed", keep, kept);
        const int tooth = teeth(out, keep);
        CHECK(tooth <= 8, "moving bar, keep %d: combing left, worst tooth %d", keep, tooth);

        // ---- moving diagonal edge (black and white, slope 1): the picture before is the inverse, so every pixel moved
        const int off = 10;
        Buf diag((size_t)W * H), diagPrev((size_t)W * H);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const uint8_t v = x >= y + off ? 255 : 0;
                diag[(size_t)y * W + x] = v;
                diagPrev[(size_t)y * W + x] = (uint8_t)(255 - v);
            }
        out = deint(diag, diagPrev, keep);
        int off_edge = 0, stepped = 0;
        for (int y = 3; y + 3 < H; y++) {
            if ((y & 1) == keep) continue;
            for (int x = 3; x + 3 < W; x++) {
                const uint8_t want = x >= y + off ? 255 : 0;
                if (out[(size_t)y * W + x] != want) off_edge++;
            }
            int edges = 0;   // a straight edge: at most one step along the line
            for (int x = 4; x + 3 < W; x++) if (out[(size_t)y * W + x] != out[(size_t)y * W + x - 1]) edges++;
            if (edges > 1) stepped++;
        }
        CHECK(off_edge == 0, "diagonal edge, keep %d: %d pixels off the straight edge", keep, off_edge);
        CHECK(stepped == 0, "diagonal edge, keep %d: %d lines with more than one step", keep, stepped);
    }

    if (g_bad == 0) std::printf("atv_deint: all checks passed\n");
    return g_bad ? 1 : 0;
}
