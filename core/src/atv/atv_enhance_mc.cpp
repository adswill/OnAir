// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Motion-compensated temporal denoise of one luma plane (atv_enhance_mc.h).
#include "dect2/atv/atv_enhance_mc.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace dect2 {
namespace {

constexpr int kBlk = 16;     // block size at full size (8 on the half-size plane)
constexpr int kRange = 8;    // motion search range on the half-size plane

// 2x downscale by averaging (edges clamped), size (w+1)/2 by (h+1)/2
std::vector<uint8_t> halfPlane(const uint8_t* s, int w, int h, int hw, int hh) {
    std::vector<uint8_t> d((size_t)hw * hh);
    for (int y = 0; y < hh; y++) {
        const int y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
        for (int x = 0; x < hw; x++) {
            const int x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1);
            const int sum = s[(size_t)y0 * w + x0] + s[(size_t)y0 * w + x1] + s[(size_t)y1 * w + x0] + s[(size_t)y1 * w + x1];
            d[(size_t)y * hw + x] = (uint8_t)((sum + 2) >> 2);
        }
    }
    return d;
}

// SAD of the full-size block [x0,x1) x [y0,y1) of cur against prev displaced by (vx, vy), prev clamped at its edges
long blockSad(const uint8_t* cur, const uint8_t* prev, int w, int h, int x0, int x1, int y0, int y1, int vx, int vy) {
    long s = 0;
    for (int y = y0; y < y1; y++) {
        const int py = std::min(h - 1, std::max(0, y + vy));
        const uint8_t* c = cur + (size_t)y * w;
        const uint8_t* p = prev + (size_t)py * w;
        for (int x = x0; x < x1; x++) {
            const int px = std::min(w - 1, std::max(0, x + vx));
            s += std::abs((int)c[x] - (int)p[px]);
        }
    }
    return s;
}

} // namespace

int atvMcDenoise(uint8_t* cur, const uint8_t* prev, int w, int h, float sigma, float amax) {
    if (!cur || !prev || w < 32 || h < 32 || amax <= 0.f || !(sigma > 0.f)) return 0;
    const int hw = (w + 1) / 2, hh = (h + 1) / 2;
    const std::vector<uint8_t> hc = halfPlane(cur, w, h, hw, hh), hp = halfPlane(prev, w, h, hw, hh);
    const int bw = (w + kBlk - 1) / kBlk, bh = (h + kBlk - 1) / kBlk;

    // ---- motion per block: coarse search on the half-size plane, refinement at full size, zero vector unless clearly better
    std::vector<int> vx((size_t)bw * bh, 0), vy((size_t)bw * bh, 0);
    std::vector<uint8_t> use((size_t)bw * bh, 0);   // 1 = blend this block (its match is plausible)
    const float thrBlock = 2.5f * sigma + 6.f;      // mean difference of a block above this: a scene cut or an occlusion
    for (int by = 0; by < bh; by++) for (int bx = 0; bx < bw; bx++) {
        const int hx0 = bx * kBlk / 2, hx1 = std::min(hw, hx0 + kBlk / 2);
        const int hy0 = by * kBlk / 2, hy1 = std::min(hh, hy0 + kBlk / 2);
        long best = LONG_MAX; int bdx = 0, bdy = 0;
        for (int dy = -kRange; dy <= kRange; dy++) for (int dx = -kRange; dx <= kRange; dx++) {
            if (dx == 0 && dy == 0) continue;
            long s = 0;
            for (int y = hy0; y < hy1 && s < best; y++) {
                const int py = std::min(hh - 1, std::max(0, y + dy));
                for (int x = hx0; x < hx1; x++) {
                    const int px = std::min(hw - 1, std::max(0, x + dx));
                    s += std::abs((int)hc[(size_t)y * hw + x] - (int)hp[(size_t)py * hw + px]);
                }
            }
            if (s < best) { best = s; bdx = dx; bdy = dy; }
        }
        const size_t b = (size_t)by * bw + bx;
        const int x0 = bx * kBlk, x1 = std::min(w, x0 + kBlk), y0 = by * kBlk, y1 = std::min(h, y0 + kBlk);
        const long s0 = blockSad(cur, prev, w, h, x0, x1, y0, y1, 0, 0);
        long bestF = s0; int fx = 0, fy = 0;
        for (int ey = -1; ey <= 1; ey++) for (int ex = -1; ex <= 1; ex++) {
            const int cx = 2 * bdx + ex, cy = 2 * bdy + ey;
            if (cx == 0 && cy == 0) continue;
            const long s = blockSad(cur, prev, w, h, x0, x1, y0, y1, cx, cy);
            if (s < bestF) { bestF = s; fx = cx; fy = cy; }
        }
        if (fx != 0 || fy != 0) {
            if (4 * bestF > 3 * s0) { fx = 0; fy = 0; bestF = s0; }   // a vector must beat zero by 25 %, else it is noise fitting
        }
        const float mean = (float)bestF / (float)((x1 - x0) * (y1 - y0));
        vx[b] = fx; vy[b] = fy;
        use[b] = mean <= thrBlock ? 1 : 0;
    }

    // ---- blend: weight from the noise, less where the compensated difference is large (an edge that did not line up)
    const float a0 = std::min(amax, 0.3f + 0.08f * sigma);
    const float t0 = 4.5f * sigma, t1 = 7.f * sigma + 8.f;
    int blended = 0;
    for (int by = 0; by < bh; by++) for (int bx = 0; bx < bw; bx++) {
        const size_t b = (size_t)by * bw + bx;
        if (!use[b]) continue;
        blended++;
        const int x0 = bx * kBlk, x1 = std::min(w, x0 + kBlk), y0 = by * kBlk, y1 = std::min(h, y0 + kBlk);
        for (int y = y0; y < y1; y++) {
            const int py = std::min(h - 1, std::max(0, y + vy[b]));
            for (int x = x0; x < x1; x++) {
                const int px = std::min(w - 1, std::max(0, x + vx[b]));
                const float c = cur[(size_t)y * w + x], p = prev[(size_t)py * w + px];
                const float ad = std::fabs(c - p);
                const float k = std::min(1.f, std::max(0.f, (t1 - ad) / (t1 - t0)));
                if (k <= 0.f) continue;
                const float v = c + (p - c) * a0 * k;
                cur[(size_t)y * w + x] = (uint8_t)std::min(255.f, std::max(0.f, v + 0.5f));
            }
        }
    }
    return blended;
}

} // namespace dect2
