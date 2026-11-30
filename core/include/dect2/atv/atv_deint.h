// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV motion-adaptive deinterlace of a woven picture (atv_enhance.h, AtvEnhParams::deint == 1). Pure: planes in, plane out,
// no state. Planes are 8 bit, w*h, row-major. Field n is the lines of parity keep of the woven picture (cur); field n-2 is the lines
// of the same parity of the previous picture (prev).
//   static pixels: the woven picture as it is (full vertical resolution, no combing)
//   moving pixels: the missing lines from field n by edge-directed interpolation (ELA: the -1, 0 or +1 offset with the least difference)
//   in between: blended by the motion
// The lines of parity keep are never changed. tests/atv/test_atv_deint.cpp checks the static, moving and diagonal cases.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace dect2 {

// Motion of each missing line: |field n - field n-2| summed over the two field lines around it and 3 columns (6 samples), mean.
// Only the missing lines get a value (the others are 0). motion must be w*h; it is resized here.
inline void atvDeintMotion(const uint8_t* cur, const uint8_t* prev, int w, int h, int keep, std::vector<uint8_t>& motion) {
    motion.assign((size_t)(w > 0 ? w : 0) * (h > 0 ? h : 0), 0);
    if (w < 1 || h < 2) return;
    keep &= 1;
    for (int y = 0; y < h; y++) {
        if ((y & 1) == keep) continue;
        const int a = y > 0 ? y - 1 : y + 1, b = y + 1 < h ? y + 1 : y - 1;   // both neighbours are lines of parity keep
        const uint8_t* ca = cur + (size_t)a * w;
        const uint8_t* pa = prev + (size_t)a * w;
        const uint8_t* cb = cur + (size_t)b * w;
        const uint8_t* pb = prev + (size_t)b * w;
        uint8_t* m = &motion[(size_t)y * w];
        for (int x = 0; x < w; x++) {
            int s = 0;
            for (int dx = -1; dx <= 1; dx++) {
                const int xx = x + dx < 0 ? 0 : (x + dx >= w ? w - 1 : x + dx);
                s += std::abs((int)ca[xx] - (int)pa[xx]) + std::abs((int)cb[xx] - (int)pb[xx]);
            }
            m[x] = (uint8_t)((s + 3) / 6);
        }
    }
}

// One plane: out = cur, with each missing line replaced where it moved. The weight of the interpolation is 0 at motion thr / 2,
// 255 at motion thr and above (thr 1..255). motion is the map of atvDeintMotion() for the same planes and keep parity.
inline void atvDeintPlane(const uint8_t* cur, const std::vector<uint8_t>& motion, int w, int h, int keep, int thr, uint8_t* out) {
    if (w < 1 || h < 1) return;
    const size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) out[i] = cur[i];
    if (h < 2) return;
    keep &= 1;
    if (thr < 1) thr = 1;
    if (thr > 255) thr = 255;
    auto cx = [w](int v) { return v < 0 ? 0 : (v >= w ? w - 1 : v); };
    const int order[3] = {0, -1, 1};   // ties keep the vertical line (offset 0)
    for (int y = 0; y < h; y++) {
        if ((y & 1) == keep) continue;
        const int a = y > 0 ? y - 1 : y + 1, b = y + 1 < h ? y + 1 : y - 1;
        const uint8_t* A = cur + (size_t)a * w;
        const uint8_t* B = cur + (size_t)b * w;
        const uint8_t* org = cur + (size_t)y * w;
        const uint8_t* m = &motion[(size_t)y * w];
        uint8_t* o = out + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            const int wt = (2 * (int)m[x] - thr) * 255 / thr;   // 0 at thr / 2, 255 from thr on
            if (wt <= 0) continue;                              // static: the woven line stays
            int best = 1 << 30, ela = 0;
            for (int k = 0; k < 3; k++) {
                const int d = order[k];
                const int xl = cx(x - d), xr = cx(x + d);
                const int diff = std::abs((int)A[xl] - (int)B[xr]);
                if (diff < best) { best = diff; ela = ((int)A[xl] + (int)B[xr] + 1) >> 1; }
            }
            const int wv = wt > 255 ? 255 : wt;
            o[x] = (uint8_t)(((int)org[x] * (255 - wv) + ela * wv + 127) / 255);
        }
    }
}

} // namespace dect2
