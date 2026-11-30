// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV: noise reduction of the colour difference signals in the parts of the picture that do not move. Each pixel is compared with the
// same pixel one frame earlier (luminance, which is much stronger than the chrominance); where it has not changed, the chrominance is averaged
// over time (a recursive filter) and a little with the rows above and below. Where it has changed, the chrominance passes unchanged, so moving
// edges are never smeared. Colour noise in a static picture falls by 6 to 9 dB.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dect2 {

class AtvChromaAvg {
public:
    void reset() { W_ = 0; u_.clear(); v_.clear(); y_.clear(); stamp_.clear(); }

    // One row. yraw: raw luminance samples at the pixels (the picture is Y = (cY - yraw) * ky - ko); cu, cv: the colour difference of the row, W
    // values, changed in place. `stamp` counts lines and says how old the stored rows are.
    void apply(uint64_t stamp, int row, int W, const float* yraw, float cY, float ky, float ko, float* cu, float* cv) {
        if (W <= 0 || row < 0 || row > 4096) return;
        if (W != W_) { reset(); W_ = W; }
        const size_t need = (size_t)(row + 2);
        if (stamp_.size() < need) { stamp_.resize(need, 0); u_.resize(need * (size_t)W, 0.f); v_.resize(need * (size_t)W, 0.f); y_.resize(need * (size_t)W, 0.f); }
        const size_t o = (size_t)row * (size_t)W;
        yn_.resize((size_t)W); dm_.resize((size_t)W);
        for (int x = 0; x < W; x++) yn_[(size_t)x] = (cY - yraw[x]) * ky - ko;
        const bool have = stamp_[(size_t)row] != 0 && stamp > stamp_[(size_t)row] && stamp - stamp_[(size_t)row] < 3000;
        if (have) {
            // the luminance change since the last frame, smoothed over 9 pixels so that noise on single pixels does not count as motion
            for (int x = 0; x < W; x++) dm_[(size_t)x] = std::fabs(yn_[(size_t)x] - y_[o + (size_t)x]);
            float run = 0;
            const int h = 4;
            for (int x = 0; x < std::min(W, h); x++) run += dm_[(size_t)x];
            sm_.resize((size_t)W);
            for (int x = 0; x < W; x++) {
                if (x + h < W) run += dm_[(size_t)(x + h)];
                if (x - h - 1 >= 0) run -= dm_[(size_t)(x - h - 1)];
                const int n = std::min(W - 1, x + h) - std::max(0, x - h) + 1;
                sm_[(size_t)x] = run / (float)n;
            }
            // the noise of the luminance, from the lower half of the changes of this row (a moving object does not raise it)
            tmp_.assign(sm_.begin(), sm_.end());
            std::nth_element(tmp_.begin(), tmp_.begin() + (long)(W / 2), tmp_.end());
            const float thr = 0.035f + 1.5f * tmp_[(size_t)(W / 2)];
            const bool nb = stamp_[(size_t)row + 1] != 0 && row > 0 && stamp_[(size_t)row - 1] != 0;
            for (int x = 0; x < W; x++) {
                const float s = std::min(1.f, std::max(0.f, (2.f * thr - sm_[(size_t)x]) / thr));        // 1 = static, 0 = moving
                const float k = 1.f - 0.62f * s;                                                          // weight of the new value
                const size_t i = o + (size_t)x;
                const float nu = u_[i] + k * (cu[x] - u_[i]), nv = v_[i] + k * (cv[x] - v_[i]);
                // the rows above and below (of the other field, or of the same frame) add a little in the static parts
                float ou = nu, ov = nv;
                if (nb && s > 0.f) {
                    const float w = 0.25f * s;
                    ou = (1.f - 2.f * w) * nu + w * (u_[i - (size_t)W] + u_[i + (size_t)W]);
                    ov = (1.f - 2.f * w) * nv + w * (v_[i - (size_t)W] + v_[i + (size_t)W]);
                }
                u_[i] = nu; v_[i] = nv;
                cu[x] = ou; cv[x] = ov;
            }
        } else {
            for (int x = 0; x < W; x++) { u_[o + (size_t)x] = cu[x]; v_[o + (size_t)x] = cv[x]; }
        }
        for (int x = 0; x < W; x++) y_[o + (size_t)x] = yn_[(size_t)x];
        stamp_[(size_t)row] = stamp;
    }

private:
    int W_ = 0;
    std::vector<float> u_, v_, y_, yn_, dm_, sm_, tmp_;
    std::vector<uint64_t> stamp_;
};

} // namespace dect2
