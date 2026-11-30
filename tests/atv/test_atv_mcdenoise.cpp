// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV enhancer, motion-compensated denoise (atv_enhance_mc.h): a noisy picture (sigma 8 levels) of vertical bars that pans
// 2 px per frame. The last picture is compared with the clean pattern for three settings: no denoise, the plain temporal step,
// and the motion-compensated luma denoise. Checks: the motion-compensated denoise gains >= 3 dB over no denoise, and the moving
// edges are not worse than with no denoise. Prints the numbers for the record.
#include "dect2/atv/atv_enhance.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace dect2;

static int g_bad = 0;
#define CHECK(c, ...) do { if (!(c)) { g_bad++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

namespace {

constexpr int W = 256, H = 144, FRAMES = 24, PAN = 2, PERIOD = 64;
constexpr double SIGMA = 8.0;

struct Rng {
    uint32_t s = 12345;
    uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
    double gauss() { double a = 0; for (int i = 0; i < 12; i++) a += (next() & 0xFFFF) / 65536.0; return a - 6.0; }   // ~N(0,1)
};

int cleanAt(int x, int t) {
    const int xs = ((x - PAN * t) % PERIOD + PERIOD) % PERIOD;
    return xs < PERIOD / 2 ? 180 : 60;
}

// the noisy RGBA picture of frame t (grey: R = G = B, so the chroma is flat and only the luma carries the noise)
std::vector<uint8_t> noisyFrame(int t, Rng& rng) {
    std::vector<uint8_t> f((size_t)W * H * 4);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const double v = cleanAt(x, t) + SIGMA * rng.gauss();
        const uint8_t g = (uint8_t)std::fmin(255.0, std::fmax(0.0, std::floor(v + 0.5)));
        uint8_t* p = &f[((size_t)y * W + x) * 4];
        p[0] = p[1] = p[2] = g; p[3] = 255;
    }
    return f;
}

// the last output of a run over all frames with the given settings
std::vector<uint8_t> runSequence(float temporal, int mc, float& sigmaOut) {
    AtvEnhancer e;
    AtvEnhParams p;
    p.level = AtvEnhLevel::Light;
    p.temporal = temporal;
    p.mcDenoise = mc;
    Rng rng;
    std::vector<uint8_t> out;
    int ow = 0, oh = 0;
    for (int t = 0; t < FRAMES; t++) {
        const std::vector<uint8_t> in = noisyFrame(t, rng);
        e.process(in.data(), W, H, p, out, ow, oh);
    }
    sigmaOut = e.noiseSigma();
    return out;
}

// PSNR of the red channel against the clean pattern of the last frame, border excluded
double psnrLast(const std::vector<uint8_t>& out) {
    double se = 0; int n = 0;
    for (int y = 4; y < H - 4; y++) for (int x = 4; x < W - 4; x++) {
        const double d = out[((size_t)y * W + x) * 4] - cleanAt(x, FRAMES - 1);
        se += d * d; n++;
    }
    const double mse = se / n;
    return mse <= 0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

// mean absolute error within 2 px of the pattern's edges (the moving edges), last frame
double edgeError(const std::vector<uint8_t>& out) {
    double se = 0; int n = 0;
    const int t = FRAMES - 1;
    for (int y = 4; y < H - 4; y++) for (int x = 4; x < W - 4; x++) {
        const bool edge = cleanAt(x, t) != cleanAt(x - 1, t);
        if (!edge) continue;
        for (int k = -2; k <= 2; k++) {
            const int xx = x + k;
            if (xx < 4 || xx >= W - 4) continue;
            se += std::fabs((double)out[((size_t)y * W + xx) * 4] - cleanAt(xx, t)); n++;
        }
    }
    return n ? se / n : 0;
}

} // namespace

int main() {
    float sNone = 0, sTemp = 0, sMc = 0;
    const std::vector<uint8_t> none = runSequence(0.f, 0, sNone);
    const std::vector<uint8_t> temp = runSequence(1.f, 0, sTemp);
    const std::vector<uint8_t> mc = runSequence(1.f, 1, sMc);

    const double pNone = psnrLast(none), pTemp = psnrLast(temp), pMc = psnrLast(mc);
    const double eNone = edgeError(none), eMc = edgeError(mc);
    std::printf("noise sigma %.2f (estimated on the motion-compensated run)\n", (double)sMc);
    std::printf("PSNR  none %.2f dB  plain temporal %.2f dB  motion-compensated %.2f dB\n", pNone, pTemp, pMc);
    std::printf("PSNR gain of the motion-compensated denoise over none: %.2f dB\n", pMc - pNone);
    std::printf("moving edge error (+-2 px): none %.2f  motion-compensated %.2f\n", eNone, eMc);

    CHECK(sMc > 4.f, "the noise estimate %.2f is not above the gate of 4 levels, so the denoise never ran", (double)sMc);
    CHECK(pMc - pNone >= 3.0, "motion-compensated gain %.2f dB is below 3 dB", pMc - pNone);
    CHECK(eMc <= eNone, "moving edges smeared: error %.2f with the denoise, %.2f without", eMc, eNone);

    std::printf(g_bad ? "FAIL: %d checks\n" : "ok: atv motion-compensated denoise\n", g_bad);
    return g_bad ? 1 : 0;
}
