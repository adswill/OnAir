// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2024-2026 Staffan Ulfberg (diamond interpolation filter, luma placement).
#include "dect2/muse/muse_picture.h"
#include "dect2/muse/muse_gen.h"
#include <algorithm>
#include <cmath>

namespace dect2::muse {

namespace {
constexpr int kOutW = 1122, kOutH = 1032, kPlaneW = 2 * kLumaW;
struct Tap { int dy, dx; float w; };
// 46-tap diamond kernel: rows dy = -3..3, taps where dx + dy is odd.
const std::vector<Tap>& diamond() {
    static const std::vector<Tap> t = [] {
        const float r3[7] = {-0.000629f, -0.006550f, 0.014445f, 0.009211f, 0.014445f, -0.006550f, -0.000629f};
        const float r2[6] = {0.003963f, 0.032534f, -0.072104f, -0.072104f, 0.032534f, 0.003963f};
        const float r1[7] = {-0.002064f, -0.012998f, -0.102378f, 0.352523f, -0.102378f, -0.012998f, -0.002064f};
        const float r0[6] = {0.006019f, 0.032681f, 0.391126f, 0.391126f, 0.032681f, 0.006019f};
        std::vector<Tap> v;
        for (int dy = -3; dy <= 3; dy++) {
            const int a = std::abs(dy);
            const float* k = a == 3 ? r3 : a == 2 ? r2 : a == 1 ? r1 : r0;
            const int n = (a & 1) ? 7 : 6;
            for (int i = 0; i < n; i++) v.push_back({dy, (a & 1) ? 2 * i - 6 : 2 * i - 5, k[i]});
        }
        return v;
    }();
    return t;
}
int refl(int i, int n) { if (i < 0) i = -i; if (i >= n) i = 2 * n - i - 2; return std::clamp(i, 0, n - 1); }
float cubic(const float* p, int n, double x) {
    const int i = (int)std::floor(x); const float t = (float)(x - i);
    auto g = [&](int k) { return p[std::clamp(k, 0, n - 1)]; };
    const float a = g(i - 1), b = g(i), c = g(i + 1), d = g(i + 2);
    return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}
}

MuseRgba musePicture(const std::vector<float>& levels, const std::array<Control, 2>& ctrl) {
    std::vector<float> rx(levels.size());
    museEmulateRx(levels.data(), rx.data());
    std::vector<float> Y((size_t)kOutW * kOutH), Pb(Y.size()), Pr(Y.size());
    const auto& taps = diamond();
    for (int f = 0; f < 2; f++) {
        const int fpY = ctrl[f].fieldPhaseY.value_or(f) & 1, fpC = ctrl[f].framePhaseC.value_or(0) & 1;
        // luma plane of the field
        std::vector<float> pl((size_t)kFieldRows * kPlaneW, 128.f);
        for (int r = 0; r < kFieldRows; r++) {
            const int par = (fpY + r + 1) & 1;
            const float* s = &rx[(size_t)(kLumaRow0[f] + r) * kW + kLumaCol0];
            for (int c = 0; c < kLumaW; c++) pl[(size_t)r * kPlaneW + 2 * c + par] = s[c];
        }
        std::vector<float> fl = pl;
        for (int r = 0; r < kFieldRows; r++)
            for (int x = (fpY + r) & 1; x < kPlaneW; x += 2) {
                float s = 0;
                for (const Tap& t : taps) s += t.w * pl[(size_t)refl(r + t.dy, kFieldRows) * kPlaneW + refl(x + t.dx, kPlaneW)];
                fl[(size_t)r * kPlaneW + x] = s;
            }
        for (int r = 0; r < kFieldRows; r++) {
            float* o = &Y[(size_t)(2 * r + f) * kOutW];
            for (int X = 0; X < kOutW; X++) o[X] = (cubic(&fl[(size_t)r * kPlaneW], kPlaneW, X * 2.0 / 3.0) - 16.f) / 223.f;
        }
        // chroma: row r carries R-Y when (r + fpC) is even, else B-Y; fill the other from the rows above and below
        std::vector<float> ch((size_t)kFieldRows * kChromaW);
        for (int r = 0; r < kFieldRows; r++) {
            const float* s = &rx[(size_t)(kChromaRow0[f] + r) * kW + kChromaCol0];
            for (int j = 0; j < kChromaW; j++) ch[(size_t)r * kChromaW + j] = (s[j] - 128.f) / 222.f;
        }
        for (int r = 0; r < kFieldRows; r++) {
            const bool own = ((r + fpC) & 1) == 0;   // this row holds Pr; the missing plane (Pb) is interpolated, and vice versa
            for (int pass = 0; pass < 2; pass++) {
                float line[kChromaW];
                const bool wantPr = pass == 0;
                if (own == wantPr) std::copy(&ch[(size_t)r * kChromaW], &ch[(size_t)r * kChromaW] + kChromaW, line);
                else {
                    const int a = r > 0 ? r - 1 : r + 1, b = r + 1 < kFieldRows ? r + 1 : r - 1;
                    for (int j = 0; j < kChromaW; j++) line[j] = 0.5f * (ch[(size_t)a * kChromaW + j] + ch[(size_t)b * kChromaW + j]);
                }
                float* o = &(wantPr ? Pr : Pb)[(size_t)(2 * r + f) * kOutW];
                for (int X = 0; X < kOutW; X++) {
                    const double p = std::clamp((X + 0.5) * kChromaW / kOutW - 0.5, 0.0, kChromaW - 1.0);
                    const int j = std::min((int)p, kChromaW - 2); const float t = (float)(p - j);
                    o[X] = line[j] + (line[j + 1] - line[j]) * t;
                }
            }
        }
    }
    MuseRgba o; o.rgba.resize((size_t)kOutW * kOutH * 4);
    for (size_t i = 0; i < Y.size(); i++) {
        const float y = Y[i], r = y + 2.f * (1.f - 0.212f) * Pr[i], b = y + 2.f * (1.f - 0.087f) * Pb[i];
        const float g = (y - 0.212f * r - 0.087f * b) / 0.701f;
        uint8_t* q = &o.rgba[i * 4];
        q[0] = (uint8_t)std::lround(std::clamp(r, 0.f, 1.f) * 255.f); q[1] = (uint8_t)std::lround(std::clamp(g, 0.f, 1.f) * 255.f);
        q[2] = (uint8_t)std::lround(std::clamp(b, 0.f, 1.f) * 255.f); q[3] = 255;
    }
    return o;
}

} // namespace dect2::muse
