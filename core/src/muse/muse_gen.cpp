// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2024-2026 Staffan Ulfberg (non-linearity and gamma constants, de-emphasis taps, luma placement).
#include "dect2/muse/muse_gen.h"
#include <algorithm>
#include <cmath>

namespace dect2::muse {

namespace {
constexpr int kOutW = 1122, kOutH = 1032;
constexpr double kPi = 3.14159265358979323846;
constexpr float kDe[4] = {0.5f, 5.f / 32, 1.f / 16, 1.f / 32};

// museld non-linearity (receiver side, v in 0..255 scale, applied to picture and colour areas).
float nlRx(float v) {
    const float x = (v - 128.f) * 2.f;
    constexpr float k = 964.23f, h = 96.65f, a = 483.50f, b = 883.43f;
    float y;
    if (x > 512.f) y = 512.f;
    else if (x > 224.f) y = k - std::sqrt(std::max(0.f, b * b * (1.f - (x - h) * (x - h) / (a * a))));
    else if (x < -512.f) y = -512.f;
    else if (x < -224.f) y = -k + std::sqrt(std::max(0.f, b * b * (1.f - (-x - h) * (-x - h) / (a * a))));
    else y = x / 2.f;
    return y + 128.f;
}
// Transmitter side: u (receiver domain after the non-linearity) -> transmitted level.
float nlTx(float u) {
    const float y = u - 128.f, ay = std::fabs(y);
    if (ay <= 112.f) return u;
    constexpr float k = 964.23f, h = 96.65f, a = 483.50f, b = 883.43f;
    const float q = (k - std::min(ay, 512.f)) / b;
    const float x = h + a * std::sqrt(std::max(0.f, 1.f - q * q));
    return 128.f + (y < 0 ? -x : x) / 2.f;
}
float invGammaY(float v) { const float n = (std::clamp(v, 16.f, 239.f) - 16.f) / 223.f; return ((0.6f * n + 0.4f) * n) * 223.f + 16.f; }
float fwdGammaY(float t) { const float x = (std::clamp(t, 16.f, 239.f) - 16.f) / 223.f; return 16.f + 223.f * (-0.4f + std::sqrt(0.16f + 2.4f * x)) / 1.2f; }
float invGammaC(float v) {
    constexpr float a = -48.f / 11.f, b = 67.f / 33.f, c = -1.f / 132.f;
    const float s = v >= 128.f ? 1.f : -1.f, y = std::min(112.f, std::fabs(v - 128.f)) / 112.f;
    const float x = y < 5.f / 72.f ? 0.6f * y : y < 47.f / 33.f / 8.f ? -b / (2.f * a) - std::sqrt(std::max(0.f, b * b / (4.f * a * a) - (c - y) / a)) : 33.f / 31.f * (y - 2.f / 33.f);
    return 128.f + x * s * 112.f;
}
float fwdGammaC(float t) {   // bisection through the monotone decoder curve, table of 4096 entries on |t-128|/112
    static const std::vector<float> lut = [] {
        std::vector<float> l(4097);
        for (int i = 0; i <= 4096; i++) {
            const float x = i / 4096.f;
            float lo = 0, hi = 1;
            for (int it = 0; it < 30; it++) { const float m = 0.5f * (lo + hi); (( invGammaC(128.f + 112.f * m) - 128.f) / 112.f < x ? lo : hi) = m; }
            l[i] = 0.5f * (lo + hi);
        }
        return l;
    }();
    const float m = std::min(1.f, std::fabs(t - 128.f) / 112.f) * 4096.f;
    const int i = std::min(4095, (int)m);
    const float y = lut[i] + (lut[i + 1] - lut[i]) * (m - i);
    return 128.f + (t >= 128.f ? y : -y) * 112.f;
}

void syncLine(float* v, int row) {
    const float s = row == 0 ? 1.f : row == 1 ? -1.f : (row % 2 == 0 ? -1.f : 1.f);
    v[0] = 128.f; v[10] = 128.f; v[5] = 128.f;
    for (int c = 1; c <= 3; c++) v[c] = 128.f - s * 60.5f;
    v[4] = 128.f - s * 30.f; v[6] = 128.f + s * 30.f;
    for (int c = 7; c <= 9; c++) v[c] = 128.f + s * 60.5f;
}

// Find u with D(u) = g for one segment (luma or chroma of a row); read(u, i) gives the receiver's view of index i.
template <class Rd> void solveDe(const float* g, float* u, int n, Rd rd) {
    for (int i = 0; i < n; i++) u[i] = g[i];
    for (int it = 0; it < 60; it++) {
        float worst = 0;
        std::vector<float> nu(n);
        for (int i = 0; i < n; i++) {
            float d = kDe[0] * u[i];
            for (int k = 1; k <= 3; k++) d += kDe[k] * (rd(u, i - k) + rd(u, i + k));
            const float e = g[i] - d;
            nu[i] = u[i] + e; worst = std::max(worst, std::fabs(e));
        }
        std::copy(nu.begin(), nu.end(), u);
        if (worst < 0.01f) break;
    }
}
} // namespace

double museRrc(double x, double b) {
    if (std::fabs(x) < 1e-9) return 1.0 + b * (4.0 / kPi - 1.0);
    if (std::fabs(std::fabs(x) - 1.0 / (4.0 * b)) < 1e-9)
        return b / std::sqrt(2.0) * ((1 + 2 / kPi) * std::sin(kPi / (4 * b)) + (1 - 2 / kPi) * std::cos(kPi / (4 * b)));
    const double d = 4 * b * x;
    return (std::sin(kPi * x * (1 - b)) + d * std::cos(kPi * x * (1 + b))) / (kPi * x * (1 - d * d));
}

MusePicture museTestPicture(int w, int h) {
    MusePicture p; p.w = w; p.h = h; p.rgba.resize((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const double u = (double)x / w, v = (double)y / h;
            const double r = 0.5 + 0.30 * std::sin(2 * kPi * (3 * u + v)), g = 0.5 + 0.30 * std::sin(2 * kPi * (2 * v - u) + 1.0), b = 0.5 + 0.28 * std::cos(2 * kPi * (4 * u - 2 * v));
            uint8_t* q = &p.rgba[((size_t)y * w + x) * 4];
            q[0] = (uint8_t)std::lround(std::clamp(r, 0., 1.) * 255); q[1] = (uint8_t)std::lround(std::clamp(g, 0., 1.) * 255); q[2] = (uint8_t)std::lround(std::clamp(b, 0., 1.) * 255); q[3] = 255;
        }
    return p;
}

MuseFrameOut museGenerateFrame(const MusePicture& pic, const Control& ctrl) {
    // 1. target planes Y', Pb, Pr at 1122 x 1032 (bilinear resample of the picture).
    std::vector<float> Y((size_t)kOutW * kOutH), Pb(Y.size()), Pr(Y.size());
    for (int y = 0; y < kOutH; y++) {
        const double sy = std::clamp((y + 0.5) * pic.h / kOutH - 0.5, 0.0, pic.h - 1.0);
        const int y0 = (int)sy, y1 = std::min(y0 + 1, pic.h - 1); const float fy = (float)(sy - y0);
        for (int x = 0; x < kOutW; x++) {
            const double sx = std::clamp((x + 0.5) * pic.w / kOutW - 0.5, 0.0, pic.w - 1.0);
            const int x0 = (int)sx, x1 = std::min(x0 + 1, pic.w - 1); const float fx = (float)(sx - x0);
            float c[3];
            for (int k = 0; k < 3; k++) {
                const float a = pic.rgba[((size_t)y0 * pic.w + x0) * 4 + k], b = pic.rgba[((size_t)y0 * pic.w + x1) * 4 + k];
                const float d = pic.rgba[((size_t)y1 * pic.w + x0) * 4 + k], e = pic.rgba[((size_t)y1 * pic.w + x1) * 4 + k];
                c[k] = ((a + (b - a) * fx) * (1 - fy) + (d + (e - d) * fx) * fy) / 255.f;
            }
            const float yy = 0.212f * c[0] + 0.701f * c[1] + 0.087f * c[2];
            const size_t i = (size_t)y * kOutW + x;
            Y[i] = yy; Pb[i] = (c[2] - yy) / (2.f * (1.f - 0.087f)); Pr[i] = (c[0] - yy) / (2.f * (1.f - 0.212f));
        }
    }
    MuseFrameOut o; o.baseband.assign((size_t)kH * kW, 128.f);
    float* bb = o.baseband.data();
    std::vector<float> tgt((size_t)kH * kW, 128.f);   // receiver-domain targets in the picture and colour areas
    // 2. line structure: sync, levels, control, frame pulses.
    for (int r = 0; r < kH; r++) syncLine(bb + (size_t)r * kW, r);
    for (int c = 19; c <= 258; c++) { bb[c] = 239.f; bb[kW + c] = 16.f; }
    for (int c = 312; c <= 477; c++) { bb[c] = 239.f; bb[kW + c] = 16.f; }
    for (int f = 0; f < 2; f++) {
        Control c = ctrl;
        c.fieldPhaseY = (ctrl.fieldPhaseY.value_or(0) + f) & 1;
        c.framePhaseY = ctrl.framePhaseY.value_or(0); c.framePhaseC = ctrl.framePhaseC.value_or(0);
        float rows[5][80];
        controlEncodeRows(controlToBits(c), rows);
        for (int i = 0; i < 5; i++) std::copy(rows[i], rows[i] + 80, bb + (size_t)(kCtrlRow0[f] + i) * kW + kCtrlCol0);
        const int fpY = *c.fieldPhaseY, fpC = *c.framePhaseC;
        // 3. picture area: targets, then transmit levels row by row.
        for (int r = 0; r < kFieldRows; r++) {
            const int yo = 2 * r + f;
            float tl[kLumaW], tc[kChromaW];
            const int par = (fpY + r + 1) & 1;
            for (int cc = 0; cc < kLumaW; cc++) {
                const double X = 1.5 * (2 * cc + par);
                const int x0 = std::min((int)X, kOutW - 2); const float fx = (float)(X - x0);
                const float* p = &Y[(size_t)yo * kOutW];
                tl[cc] = 16.f + 223.f * std::clamp(p[x0] + (p[x0 + 1] - p[x0]) * fx, 0.f, 1.f);
            }
            const float* pl = ((r + fpC) & 1) == 0 ? &Pr[(size_t)yo * kOutW] : &Pb[(size_t)yo * kOutW];
            for (int j = 0; j < kChromaW; j++) {
                const double Xc = (j + 0.5) * kOutW / kChromaW - 0.5;
                float s = 0; const int c0 = (int)std::lround(Xc) - 6;
                for (int i = 0; i < 12; i++) s += pl[std::clamp(c0 + i, 0, kOutW - 1)];
                tc[j] = 128.f + 222.f * s / 12.f;
            }
            const int rl = kLumaRow0[f] + r, rc = kChromaRow0[f] + r;
            float g[kLumaW], u[kLumaW];
            for (int cc = 0; cc < kLumaW; cc++) { g[cc] = fwdGammaY(tl[cc]); tgt[(size_t)rl * kW + kLumaCol0 + cc] = tl[cc]; }
            solveDe(g, u, kLumaW, [](const float* a, int i) { return (i < 0 || i >= kLumaW) ? 128.f : a[i]; });
            for (int cc = 0; cc < kLumaW; cc++) bb[(size_t)rl * kW + kLumaCol0 + cc] = std::clamp(nlTx(u[cc]), 0.f, 255.f);
            float gc[kChromaW], uc[kChromaW];
            const float* base = bb + (size_t)rc * kW;
            for (int j = 0; j < kChromaW; j++) { gc[j] = fwdGammaC(tc[j]); tgt[(size_t)rc * kW + kChromaCol0 + j] = tc[j]; }
            solveDe(gc, uc, kChromaW, [base](const float* a, int i) { return i >= kChromaW ? 128.f : i < 0 ? base[kChromaCol0 + i] : a[i]; });
            for (int j = 0; j < kChromaW; j++) bb[(size_t)rc * kW + kChromaCol0 + j] = std::clamp(nlTx(uc[j]), 0.f, 255.f);
        }
    }
    o.target = o.baseband;
    for (int f = 0; f < 2; f++)
        for (int r = 0; r < kFieldRows; r++) {
            for (int c = 0; c < kLumaW; c++) o.target[(size_t)(kLumaRow0[f] + r) * kW + kLumaCol0 + c] = tgt[(size_t)(kLumaRow0[f] + r) * kW + kLumaCol0 + c];
            for (int c = 0; c < kChromaW; c++) o.target[(size_t)(kChromaRow0[f] + r) * kW + kChromaCol0 + c] = tgt[(size_t)(kChromaRow0[f] + r) * kW + kChromaCol0 + c];
        }
    return o;
}

void museEmulateRx(const float* frame, float* out) {
    std::vector<float> nl((size_t)kH * kW);
    auto lumaRow = [](int r) { return (r >= 46 && r < 562) || (r >= 608 && r < 1124); };
    auto chromaRow = [](int r) { return (r >= 42 && r < 558) || (r >= 604 && r < 1120); };
    for (int r = 0; r < kH; r++)
        for (int c = 0; c < kW; c++) {
            const float v = frame[(size_t)r * kW + c];
            nl[(size_t)r * kW + c] = ((lumaRow(r) && c >= kLumaCol0) || (chromaRow(r) && c >= kChromaCol0 && c < 105)) ? nlRx(v) : v;
        }
    for (int r = 0; r < kH; r++) {
        const float* a = &nl[(size_t)r * kW];
        for (int c = 0; c < kW; c++) {
            const bool pl = lumaRow(r) && c >= kLumaCol0, pc = chromaRow(r) && c >= kChromaCol0 && c < 105;
            float v = a[c];
            if (pl || pc) {
                auto rd = [&](int i) { return pl ? ((i < kLumaCol0 || i >= kW) ? 128.f : a[i]) : (i >= 105 ? 128.f : a[i]); };
                v = kDe[0] * a[c];
                for (int k = 1; k <= 3; k++) v += kDe[k] * (rd(c - k) + rd(c + k));
                v = pl ? invGammaY(v) : invGammaC(v);
            }
            out[(size_t)r * kW + c] = v;
        }
    }
}

std::vector<float> museInterpolate(const std::vector<float>& bb, double fs) {
    constexpr int kSteps = 256, kHalf = 10;
    static const std::vector<float> tbl = [] {
        std::vector<float> t(2 * kHalf * kSteps + 2);
        for (size_t i = 0; i < t.size(); i++) t[i] = (float)museRrc((double)i / kSteps - kHalf);
        return t;
    }();
    const size_t n = (size_t)std::floor(bb.size() * fs / kPixelHz);
    std::vector<float> o(n);
    const double dt = kPixelHz / fs;
    for (size_t i = 0; i < n; i++) {
        const double t = i * dt;
        const long k0 = (long)std::floor(t) - kHalf + 1;
        float s = 0;
        for (long k = k0; k < k0 + 2 * kHalf; k++) {
            if (k < 0 || k >= (long)bb.size()) continue;
            const double p = (t - k + kHalf) * kSteps;
            const int ip = (int)p; const float fr = (float)(p - ip);
            s += bb[k] * (tbl[ip] + (tbl[ip + 1] - tbl[ip]) * fr);
        }
        o[i] = s;
    }
    return o;
}

std::vector<float> museFmRf(const std::vector<float>& bb, double fs, double devHz, double carrierHz) {
    const std::vector<float> w = museInterpolate(bb, fs);
    std::vector<float> o(w.size());
    double ph = 0;
    for (size_t i = 0; i < w.size(); i++) {
        o[i] = (float)std::cos(ph);
        ph += 2 * kPi * (carrierHz + devHz * (w[i] - 128.0) / 112.0) / fs;
        if (ph > 2 * kPi) ph -= 2 * kPi;
    }
    return o;
}

std::vector<std::complex<float>> museFmIq(const std::vector<float>& bb, double fs, double devHz, double offHz) {
    const std::vector<float> w = museInterpolate(bb, fs);
    std::vector<std::complex<float>> o(w.size());
    double ph = 0;
    for (size_t i = 0; i < w.size(); i++) {
        o[i] = {(float)std::cos(ph), (float)std::sin(ph)};
        ph += 2 * kPi * (offHz + devHz * (w[i] - 128.0) / 112.0) / fs;
        if (ph > 2 * kPi) ph -= 2 * kPi;
    }
    return o;
}

} // namespace dect2::muse
