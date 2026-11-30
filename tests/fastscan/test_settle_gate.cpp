// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Discard by retune timestamp: the wait left, which blocks are clean, scan vs streaming block sizes.
#include "dect2/sweep/settle_gate.h"
#include <cmath>
#include <cstdio>

using namespace dect2::sweep;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
    // block sizes: 16 KiB at 2.56 Msps is 3.2 ms; the streaming 256 KiB is 51 ms
    CHECK(near(blockSeconds(kScanBlockBytes, 2.56e6), 0.0032));
    CHECK(blockSeconds(kStreamBlockBytes, 2.56e6) > 0.05);
    CHECK(blockSeconds(kScanBlockBytes, 0) == 0);
    // remaining wait is counted from the retune start, not from when the call returned
    CHECK(near(settleRemainingSec(10.000, 10.000, 0.012), 0.012));
    CHECK(near(settleRemainingSec(10.008, 10.000, 0.012), 0.004));   // the retune call itself took 8 ms
    CHECK(settleRemainingSec(10.020, 10.000, 0.012) == 0);           // already past: never negative
    // blocks of 3.2 ms, retune at t=1, settle 12 ms: blocks ending before 1.012+3.2 ms hold old samples
    const double blk = 0.0032, t0 = 1.0, settle = 0.012;
    double arr[8];
    for (int i = 0; i < 8; i++) arr[i] = t0 + (i + 1) * blk;   // arrivals 1.0032, 1.0064, ...
    const size_t k = blocksToDiscard(arr, 8, blk, t0, settle);
    CHECK(k == 4);                                          // block 4 starts at 1.0128 >= 1.012
    CHECK(!blockIsClean(arr[3], blk, t0, settle));          // starts 1.0096 < 1.012
    CHECK(blockIsClean(arr[4], blk, t0, settle));
    // every block old: all are discarded; a settle of 0 keeps all
    CHECK(blocksToDiscard(arr, 8, blk, t0, 1.0) == 8);
    CHECK(blocksToDiscard(arr, 8, blk, t0, 0.0) == 0);
    // a 256 KiB block (51 ms) starts at the retune, before the settle ends: it is discarded, and the next one is clean
    const double big = blockSeconds(kStreamBlockBytes, 2.56e6);
    const double a2[2] = {t0 + big, t0 + 2 * big};
    CHECK(blocksToDiscard(a2, 2, big, t0, settle) == 1);
    if (fails == 0) printf("settle_gate: all passed\n");
    return fails ? 1 : 0;
}
