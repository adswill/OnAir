// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV noise-aware luma sharpening (atv_sharpen.h). Checks:
//   1. a blurred step edge gets steeper (the largest step between neighbours grows by >= 5 %);
//   2. flat noise (sigma 6 levels) is not amplified: std of the output <= 1.05 x std of the input;
//   3. no overshoot: every output pixel lies inside the range of its input pixel and the 8 neighbours;
//   4. no noise, no sharpening beyond the limit: at sigma 12 the picture is unchanged.
#include "dect2/atv/atv_sharpen.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace dect2;

static int g_bad = 0;
#define CHECK(c, ...) do { if (!(c)) { g_bad++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

namespace {

struct Rng {
    uint32_t s = 4321;
    uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
    double gauss() { double a = 0; for (int i = 0; i < 12; i++) a += (next() & 0xFFFF) / 65536.0; return a - 6.0; }   // ~N(0,1)
};

double stdOf(const std::vector<uint8_t>& v) {
    double m = 0, s2 = 0;
    for (uint8_t x : v) m += x;
    m /= (double)v.size();
    for (uint8_t x : v) s2 += (x - m) * (x - m);
    return std::sqrt(s2 / (double)v.size());
}

int maxStep(const std::vector<uint8_t>& row) {
    int m = 0;
    for (size_t x = 1; x < row.size(); x++) m = std::max(m, std::abs((int)row[x] - (int)row[x - 1]));
    return m;
}

} // namespace

int main() {
    // 1. blurred step: 60 -> 190 at x = 32, blurred twice by [1 2 1]/4 along the row
    {
        const int W = 64, H = 8;
        std::vector<double> r(W, 0.0);
        for (int x = 0; x < W; x++) r[x] = x < 32 ? 60.0 : 190.0;
        for (int pass = 0; pass < 2; pass++) {
            std::vector<double> t = r;
            for (int x = 1; x + 1 < W; x++) t[x] = (r[x - 1] + 2 * r[x] + r[x + 1]) / 4.0;
            r = t;
        }
        std::vector<uint8_t> src((size_t)W * H), dst(src.size());
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) src[(size_t)y * W + x] = (uint8_t)std::lround(r[x]);
        atvSharpenLuma(src.data(), dst.data(), W, H, 0.f, 0.75f);
        std::vector<uint8_t> rowIn(src.begin(), src.begin() + W), rowOut(dst.begin(), dst.begin() + W);
        const int before = maxStep(rowIn), after = maxStep(rowOut);
        std::printf("EDGE max step before %d after %d\n", before, after);
        CHECK(after >= before * 1.05, "edge not steeper: %d -> %d", before, after);
    }

    // 2. flat noise, sigma 6 around mid grey: the output is not noisier than the input
    {
        const int W = 256, H = 144;
        Rng rng;
        std::vector<uint8_t> src((size_t)W * H), dst(src.size());
        for (auto& v : src) v = (uint8_t)std::min(255.0, std::max(0.0, std::round(128.0 + 6.0 * rng.gauss())));
        atvSharpenLuma(src.data(), dst.data(), W, H, 6.f, 0.75f);
        const double si = stdOf(src), so = stdOf(dst);
        std::printf("NOISE std in %.2f out %.2f (ratio %.3f)\n", si, so, so / si);
        CHECK(so <= 1.05 * si, "flat noise amplified: std %.2f -> %.2f", si, so);
    }

    // 3. overshoot: the output stays inside the range of the pixel and its neighbours, at full strength and no noise
    {
        const int W = 128, H = 72;
        Rng rng;
        std::vector<uint8_t> src((size_t)W * H), dst(src.size());
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) src[(size_t)y * W + x] = (x / 16 & 1) ? 230 : 25;   // hard vertical edges
        for (size_t i = 0; i < src.size(); i++) if (rng.next() % 7 == 0) src[i] = (uint8_t)(rng.next() & 255);
        atvSharpenLuma(src.data(), dst.data(), W, H, 0.f, 2.f);
        int bad = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            int lo = 255, hi = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                const int yy = std::min(H - 1, std::max(0, y + dy)), xx = std::min(W - 1, std::max(0, x + dx));
                lo = std::min(lo, (int)src[(size_t)yy * W + xx]);
                hi = std::max(hi, (int)src[(size_t)yy * W + xx]);
            }
            const int v = dst[(size_t)y * W + x];
            if (v < lo || v > hi) bad++;
        }
        CHECK(bad == 0, "%d pixels overshoot their neighbourhood", bad);
    }

    // 4. above the noise limit: no sharpening at all
    {
        const int W = 64, H = 32;
        std::vector<uint8_t> src((size_t)W * H), dst(src.size());
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) src[(size_t)y * W + x] = (x < 32) ? 60 : 190;
        atvSharpenLuma(src.data(), dst.data(), W, H, 12.f, 1.f);
        CHECK(dst == src, "picture changed above the noise limit");
    }

    std::printf(g_bad ? "test_atv_sharpen: %d FAILED\n" : "test_atv_sharpen: all passed\n", g_bad);
    return g_bad ? 1 : 0;
}
