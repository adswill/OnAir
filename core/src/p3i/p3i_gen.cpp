// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/p3i/p3i_gen.h"
#include "dect2/source/source.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <random>

namespace dect2 {

std::vector<cf32> p3iBurst(const P3iTx& tx, double rate, double clockPpm) {
    std::vector<uint8_t> by(10, 0xAA);
    by.push_back(p3i::kSync0); by.push_back(p3i::kSync1);
    uint8_t f[p3i::kAfterSync];
    if (!tx.rawFrame.empty()) { for (int i = 0; i < p3i::kAfterSync; i++) f[i] = i < (int)tx.rawFrame.size() ? tx.rawFrame[i] : 0; }
    else p3i::buildFrame(tx.pkt, f);
    if (tx.badCrc) f[p3i::kAfterSync - 1] ^= 0x10;
    for (uint8_t b : f) by.push_back(b);
    std::vector<int> bits;
    for (uint8_t b : by) for (int k = 7; k >= 0; k--) bits.push_back((b >> k) & 1);
    const double bitRate = p3i::kBitRate * (1.0 + clockPpm * 1e-6);
    const double spb = rate / bitRate;
    const size_t pad = (size_t)(spb * 3);
    const size_t n = (size_t)(spb * bits.size()) + 2 * pad;
    // NRZ -> Gaussian-like smoothing (two cascaded one-bit boxcars approximate BT 0.5 closely enough)
    std::vector<float> nrz(n, 0.f), a(n), b(n);
    for (size_t i = 0; i < n; i++) {
        const double pos = ((double)i - (double)pad) / spb;
        const long k = (long)std::floor(pos);
        nrz[i] = (k >= 0 && k < (long)bits.size()) ? (bits[k] ? 1.f : -1.f) : 0.f;
    }
    const int w = std::max(1, (int)std::lround(spb * 0.6));
    auto box = [&](const std::vector<float>& s, std::vector<float>& d) {
        double acc = 0;
        for (size_t i = 0; i < n; i++) {
            acc += s[i]; if (i >= (size_t)w) acc -= s[i - w];
            d[i] = (float)(acc / w);
        }
    };
    box(nrz, a); box(a, b);
    const double g = std::pow(10.0, tx.gainDb / 20.0);
    std::vector<cf32> y(n);
    double ph = 0;
    for (size_t i = 0; i < n; i++) {
        ph += 2.0 * M_PI * (p3i::kDeviationHz * b[i] + tx.cfoHz) / rate;
        y[i] = cf32((float)(g * std::cos(ph)), (float)(g * std::sin(ph)));
    }
    return y;
}

std::vector<cf32> p3iScene(double rate, double durationSec, const std::vector<P3iTx>& txs, double snrDb, double clockPpm, unsigned seed) {
    const size_t N = (size_t)(rate * durationSec);
    std::vector<cf32> x(N, cf32(0.f, 0.f));
    for (const P3iTx& tx : txs) {
        const std::vector<cf32> b = p3iBurst(tx, rate, clockPpm);
        const size_t s0 = (size_t)(tx.timeSec * rate);
        for (size_t i = 0; i < b.size() && s0 + i < N; i++) x[s0 + i] += b[i];
    }
    if (snrDb > -100) {
        std::mt19937 rng(seed);
        std::normal_distribution<float> nd(0.f, 1.f);
        const double var = std::pow(10.0, -snrDb / 10.0) * rate / 50000.0;
        const float sg = (float)std::sqrt(var / 2.0);
        for (cf32& v : x) v += cf32(nd(rng) * sg, nd(rng) * sg);
    }
    return x;
}

namespace {
// Four made-up aircraft circle around a reference position and each send a packet about once a second (a little jitter, so they do not collide).
class P3iSynth : public ModeSynth {
public:
    P3iSynth(const SynthConfig& cfg, double rate) : rate_(rate), cfo_(cfg.cfoHz), rng_(9), nd_(0.f, 1.f) {
        const bool def = cfg.modeVal[0] == 0 && cfg.modeVal[1] == 0;
        lat0_ = def ? 54.70 : cfg.modeVal[0];
        lon0_ = def ? 25.30 : cfg.modeVal[1];
        const double sig = cfg.snrDb < -100 ? 0.0 : std::sqrt(rate / 50000.0 / std::pow(10.0, cfg.snrDb / 10.0) / 2.0);
        amp_ = sig > 0.4 ? (float)(0.4 / sig) : 0.5f;
        sigma_ = (float)(sig * amp_);
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        const int64_t end = pos_ + (int64_t)n;
        while (scheduledTo_ < end + (int64_t)(rate_ * 0.5)) scheduleSecond();
        for (size_t i = 0; i < n; i++) out[i] = cf32(0.f, 0.f);
        for (auto it = bursts_.begin(); it != bursts_.end();) {
            const int64_t s0 = it->start, s1 = it->start + (int64_t)it->s.size();
            if (s1 <= pos_) { it = bursts_.erase(it); continue; }
            const int64_t a = std::max(s0, pos_), b = std::min(s1, end);
            for (int64_t k = a; k < b; k++) out[(size_t)(k - pos_)] += it->s[(size_t)(k - s0)] * amp_;
            ++it;
        }
        if (sigma_ > 0.f) for (size_t i = 0; i < n; i++) { const float re = nd_(rng_) * sigma_; out[i] += cf32(re, nd_(rng_) * sigma_); }
        pos_ = end;
    }
private:
    struct Burst { int64_t start; std::vector<cf32> s; };
    void scheduleSecond() {
        const double sec0 = (double)scheduledTo_ / rate_;
        static const uint32_t ids[4] = {0x4CA2D1, 0x406F21, 0x3E1A07, 0x400C55};
        for (int i = 0; i < 4; i++) {
            const double t = sec0 + 0.05 + 0.2 * i + 0.03 * (double)(rng_() & 15) / 16.0;
            const double r = 2500.0 + 1200.0 * i, speed = 35.0 + 8.0 * i;   // m, m/s
            const double th = speed / r * t + i;
            const double lat = lat0_ + r * std::cos(th) / 111320.0, lon = lon0_ + r * std::sin(th) / (111320.0 * std::cos(lat0_ * M_PI / 180.0));
            P3iTx tx;
            tx.timeSec = 0; tx.cfoHz = cfo_;
            tx.pkt.icao = ids[i]; tx.pkt.lat = lat; tx.pkt.lon = lon;
            tx.pkt.altM = 600 + 150 * i; tx.pkt.speedKt = (int)(speed * 1.944); tx.pkt.acType = 1 + i;
            tx.pkt.trackDeg = (int)std::fmod(std::fmod((th + M_PI / 2) * 180.0 / M_PI, 360.0) + 360.0, 360.0);
            Burst b; b.start = (int64_t)(t * rate_); b.s = p3iBurst(tx, rate_);
            bursts_.push_back(std::move(b));
        }
        scheduledTo_ += (int64_t)rate_;
    }
    double rate_, cfo_, lat0_, lon0_;
    std::mt19937 rng_;
    std::normal_distribution<float> nd_;
    float amp_ = 0.5f, sigma_ = 0.f;
    int64_t pos_ = 0, scheduledTo_ = 0;
    std::deque<Burst> bursts_;
};
} // namespace

std::unique_ptr<ModeSynth> makeP3iSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate < 400000.0 - 1) return nullptr;
    return std::make_unique<P3iSynth>(cfg, sampleRate);
}

} // namespace dect2
