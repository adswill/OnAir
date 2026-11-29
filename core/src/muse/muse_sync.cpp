// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/muse/muse_sync.h"
#include <algorithm>
#include <cmath>

namespace dect2::muse {

namespace {
constexpr int kChain = 8;                 // lines chained when acquiring
constexpr double kAlpha = 0.3, kBeta = 0.02;
constexpr int kMaxMiss = 64;
constexpr float kMinD = 0.35f * kSyncAmp;     // weakest edge still accepted
constexpr float kStrongD = 0.55f * kSyncAmp;  // edge strong enough to trust its polarity
}

struct MuseSync::Impl {
    double fs, T, L;                      // samples per pixel, per line
    std::vector<float> buf; int64_t base = 0;   // buf[0] is absolute sample `base`
    std::vector<MuseSyncFrame> out;
    MuseSyncStats st;
    enum { Acquire, Track } mode = Acquire;
    double searchStart = 0;
    // tracker
    double ph = 0, P = 0;
    int misses = 0;
    int prevSign = 0; bool prevStrong = false;
    int row = -1;                          // row of the line just measured, -1 = unknown
    struct Pending { bool has = false; double ph = 0; int row = -1; } pend;
    bool active = false; int rowsDone = 0; std::vector<float> fr; double frStart = 0;

    explicit Impl(double f) : fs(f), T(f / kPixelHz), L(480.0 * f / kPixelHz) { P = L; }
    int64_t end() const { return base + (int64_t)buf.size(); }

    float get(double p) const {   // cubic (Catmull-Rom); caller keeps p inside [base+1, end-3]
        const int64_t i = (int64_t)std::floor(p); const float t = (float)(p - i);
        const float* q = &buf[(size_t)(i - base)];
        const float a = q[-1], b = q[0], c = q[1], d = q[2];
        return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
    }
    float detector(double t) const {   // mean of columns 7..9 minus mean of columns 1..3 around a crossing at t
        float s = 0;
        for (int o = 2; o <= 4; o++) s += get(t + o * T) - get(t - o * T);
        return s / 3.f;
    }
    void trim(double keepFrom) {
        const int64_t cut = std::min<int64_t>((int64_t)std::floor(keepFrom) - 4, end() - 8);
        if (cut > base + 65536) { buf.erase(buf.begin(), buf.begin() + (cut - base)); base = cut; }
    }
    // Refine a crossing near t with the zero crossing of the middle ramp (columns 4..6).
    double refine(double t) const {
        const float mid = 0.5f * ((get(t + 3 * T) + get(t + 2 * T) + get(t + 4 * T)) / 3.f + (get(t - 3 * T) + get(t - 2 * T) + get(t - 4 * T)) / 3.f);
        double x = t;
        for (int it = 0; it < 3; it++) {
            const float v = get(x) - mid, sl = (get(x + 0.5 * T) - get(x - 0.5 * T)) / (float)T;
            if (std::fabs(sl) < 1e-3f) break;
            x -= v / sl;
            if (std::fabs(x - t) > 1.5 * T) return t;
        }
        return x;
    }
    // Strongest edge within +-4 pixels of pred. Returns false when none is strong enough.
    bool measure(double pred, double& t, float& d) const {
        double bt = pred; float bd = 0;
        for (double x = pred - 1.5 * T; x <= pred + 1.5 * T; x += 0.25 * T) { const float v = detector(x); if (std::fabs(v) > std::fabs(bd)) { bd = v; bt = x; } }
        if (std::fabs(bd) < kMinD) return false;
        // parabola on |D| for a sub-step estimate, then the ramp zero crossing
        const float a = std::fabs(detector(bt - 0.5 * T)), b = std::fabs(bd), c = std::fabs(detector(bt + 0.5 * T));
        const float den = a - 2 * b + c;
        if (den < -1e-3f) bt += 0.5 * T * std::clamp(0.5f * (a - c) / den, -1.f, 1.f);
        t = refine(bt); d = bd;
        return true;
    }

    bool acquire() {
        const double need = searchStart + (kChain + 1) * L + 12 * T;
        if ((double)end() < need) return false;
        if (searchStart < (double)base + 14 * T) searchStart = (double)base + 14 * T;
        double best = 0; double bn = searchStart; float minD = 0;
        for (double n = searchStart; n < searchStart + L; n += 1.0) {
            float sum = 0, mn = 1e9f;
            for (int k = 0; k < kChain; k++) { const float v = detector(n + k * L); sum += (k & 1) ? -v : v; mn = std::min(mn, std::fabs(v)); }
            const double sc = std::fabs(sum) / kChain;
            if (sc > best) { best = sc; bn = n; minD = mn; }
        }
        if (best < 0.6 * kSyncAmp || minD < kMinD) { searchStart += L; trim(searchStart); return true; }
        const double t0 = refine(bn);
        mode = Track; ph = t0 - L; P = L; misses = 0; row = -1; prevSign = 0; prevStrong = false;
        pend.has = false; active = false;
        st.locked = true; st.locks++;
        if (st.lockSample < 0) st.lockSample = (int64_t)std::llround(t0);
        return true;
    }

    void finishFrame() {
        MuseSyncFrame f; f.levels = fr;
        auto mean = [&](int r, int c0, int c1) { double s = 0; for (int c = c0; c <= c1; c++) s += f.levels[(size_t)r * kW + c]; return s / (c1 - c0 + 1); };
        const double m0 = mean(0, 19, 258), m1 = mean(1, 19, 258), m2 = 0.5 * (mean(562, 127, 382) + mean(1124, 127, 382));
        const double mx[3] = {m1, m2, m0}, ty[3] = {16, 128, 239};
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (int i = 0; i < 3; i++) { sx += mx[i]; sy += ty[i]; sxx += mx[i] * mx[i]; sxy += mx[i] * ty[i]; }
        const double den = 3 * sxx - sx * sx;
        if (m0 - m1 > 60 && den > 1.0) {
            f.gain = (float)((3 * sxy - sx * sy) / den); f.offset = (float)((sy - f.gain * sx) / 3); f.levelsOk = true;
            for (auto& v : f.levels) v = f.gain * v + f.offset;
        }
        auto mean2 = [&](int r) { double s = 0; for (int c = 312; c <= 477; c++) s += f.levels[(size_t)r * kW + c]; return s / 166; };
        f.pulseOk = mean2(0) - mean2(1) > 100;
        for (int fld = 0; fld < 2; fld++) {
            const float* rows[5];
            for (int i = 0; i < 5; i++) rows[i] = &f.levels[(size_t)(kCtrlRow0[fld] + i) * kW + kCtrlCol0];
            f.ctrl[fld] = controlFromBits(controlDecodeBits(rows));
        }
        f.startSample = (uint64_t)std::max(0.0, frStart); f.endSample = (uint64_t)std::max(0.0, pend.ph);
        out.push_back(std::move(f)); st.frames++;
    }
    void storeLine(double p0, double p1, int r) {   // resample [p0, p1] (crossing to next crossing) into row r
        if (r < 0) return;
        if (r == 0) { active = true; rowsDone = 0; frStart = p0; fr.assign((size_t)kH * kW, 128.f); }
        if (!active || r != rowsDone) { active = false; return; }
        const double step = (p1 - p0) / kW;
        float* o = &fr[(size_t)r * kW];
        for (int j = 0; j < kW; j++) o[j] = get(p0 + (j - 5) * step);
        rowsDone++;
        if (r == kH - 1) { finishFrame(); active = false; }
    }

    bool track() {
        const double pred = ph + P;
        if ((double)end() < pred + P + 12 * T) return false;
        double t = pred; float d = 0;
        const bool ok = measure(pred, t, d);
        int sign;
        if (ok) {
            const double e = t - pred;
            ph = pred + kAlpha * e; P = std::clamp(P + kBeta * e, L * 0.998, L * 1.002);
            misses = 0; sign = d > 0 ? 1 : -1;
        } else {
            ph = pred; misses++; sign = -prevSign;
        }
        const bool strong = ok && std::fabs(d) > kStrongD;
        // frame anchor: the only equal-polarity pair is rows 1 and 2
        if (prevSign != 0 && sign == prevSign && strong && prevStrong) {
            if (row >= 0 && (row + 1) % kH != 2) { st.reanchors++; if (st.anchorLog.size() < 8) st.anchorLog.push_back({st.lines, row}); active = false; pend.row = pend.has ? 1 : -1; }
            row = 2;
        } else if (row >= 0) row = (row + 1) % kH;
        if (pend.has) storeLine(pend.ph, ph, pend.row);
        pend.has = true; pend.ph = ph; pend.row = row;
        prevSign = sign; prevStrong = strong;
        st.lines++; if (!ok) st.missed++;
        st.periodRatio = P / L;
        trim(ph - 8 * T);
        if (misses > kMaxMiss) { mode = Acquire; st.locked = false; searchStart = ph; active = false; pend.has = false; }
        return true;
    }
};

MuseSync::MuseSync(double fs) : d_(std::make_unique<Impl>(fs)) {}
MuseSync::~MuseSync() = default;
void MuseSync::reset() { d_ = std::make_unique<Impl>(d_->fs); }
void MuseSync::process(const float* x, size_t n) {
    auto& d = *d_;
    d.buf.insert(d.buf.end(), x, x + n);
    for (;;) { if (!(d.mode == Impl::Acquire ? d.acquire() : d.track())) break; }
}
std::vector<MuseSyncFrame> MuseSync::take() { std::vector<MuseSyncFrame> o; o.swap(d_->out); return o; }
MuseSyncStats MuseSync::stats() const { return d_->st; }

} // namespace dect2::muse
