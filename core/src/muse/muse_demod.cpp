// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/muse/muse_demod.h"
#include "dect2/muse/muse_gen.h"
#include "dect2/muse/muse_proto.h"
#include <algorithm>
#include <cmath>

namespace dect2::muse {

namespace {
constexpr double kPi = 3.14159265358979323846;
using cf = std::complex<float>;

std::vector<float> lowpass(int ntaps, double cutoffHz, double fs) {   // Hamming-windowed sinc, unit DC gain
    std::vector<float> h(ntaps);
    const double fc = cutoffHz / fs, m = (ntaps - 1) / 2.0;
    double s = 0;
    for (int i = 0; i < ntaps; i++) {
        const double x = i - m, sinc = std::fabs(x) < 1e-9 ? 2 * fc : std::sin(2 * kPi * fc * x) / (kPi * x);
        const double w = 0.54 - 0.46 * std::cos(2 * kPi * i / (ntaps - 1));
        h[i] = (float)(sinc * w); s += h[i];
    }
    for (auto& v : h) v = (float)(v / s);
    return h;
}

// Causal FIR with optional decimation: y(g) = sum_j h[j] x[g - j], g = 0, dec, 2 dec, ... (x before the start is zero).
template <class T> struct StreamFir {
    std::vector<float> h; int dec = 1;
    std::vector<T> buf; long base = 0, next = 0;
    void init(std::vector<float> taps, int d) { h = std::move(taps); dec = d; buf.assign(h.size() - 1, T{}); base = -(long)(h.size() - 1); next = 0; }
    void run(const T* in, size_t n, std::vector<T>& out) {
        buf.insert(buf.end(), in, in + n);
        const long last = base + (long)buf.size() - 1, nt = (long)h.size();
        for (; next <= last; next += dec) {
            T acc{};
            for (long j = 0; j < nt; j++) acc += h[j] * buf[next - j - base];
            out.push_back(acc);
        }
        const long keep = next - (nt - 1);   // oldest input still needed
        if (keep > base) { buf.erase(buf.begin(), buf.begin() + (keep - base)); base = keep; }
    }
};
} // namespace

struct MuseDemod::Impl {
    Input kind; double fs, dev, carrier, fsOut; int dec;
    StreamFir<cf> pre; StreamFir<float> post, rrc;
    cf lo[5]; size_t lop = 0; cf prev{1.f, 0.f};
    double delaySamples = 0;
    std::vector<cf> z, f1; std::vector<float> fm, f2;
};

MuseDemod::MuseDemod(Input kind, double fs, double devHz, double carrierHz) : d_(new Impl) {
    Impl& s = *d_;
    s.kind = kind; s.fs = fs; s.dev = devHz; s.carrier = carrierHz;
    s.dec = kind == Input::Rf ? 2 : 1;
    s.fsOut = fs / s.dec;
    for (int k = 0; k < 5; k++) s.lo[k] = cf((float)std::cos(2 * kPi * k * carrierHz / fs), -(float)std::sin(2 * kPi * k * carrierHz / fs));   // valid for carrier = fs / 5
    const double preCut = std::min(12e6, 0.45 * fs);
    s.pre.init(lowpass(41, preCut, fs), s.dec);
    s.post.init(lowpass(65, std::min(9.8e6, 0.45 * s.fsOut), s.fsOut), 1);
    const int n = (int)std::ceil(10 * s.fsOut / kPixelHz);
    std::vector<float> g(2 * n + 1);
    for (int i = -n; i <= n; i++) g[i + n] = (float)(museRrc(i * kPixelHz / s.fsOut) * kPixelHz / s.fsOut);
    s.rrc.init(g, 1);
    s.delaySamples = 20.0 / s.dec + 0.5 + 32 + n;
}
MuseDemod::~MuseDemod() = default;
double MuseDemod::outRate() const { return d_->fsOut; }
double MuseDemod::delay() const { return d_->delaySamples; }

void MuseDemod::process(const float* rf, size_t n, std::vector<float>& out) {
    Impl& s = *d_;
    s.z.resize(n);
    for (size_t i = 0; i < n; i++) { s.z[i] = rf[i] * s.lo[s.lop]; if (++s.lop == 5) s.lop = 0; }
    s.f1.clear(); s.pre.run(s.z.data(), n, s.f1);
    s.fm.resize(s.f1.size());
    const float k = (float)(s.fsOut / (2 * kPi) / s.dev * 112.0);
    for (size_t i = 0; i < s.f1.size(); i++) { s.fm[i] = 128.f + k * std::arg(s.f1[i] * std::conj(s.prev)); s.prev = s.f1[i]; }
    s.f2.clear(); s.post.run(s.fm.data(), s.fm.size(), s.f2);
    s.rrc.run(s.f2.data(), s.f2.size(), out);
}

void MuseDemod::process(const cf* iq, size_t n, std::vector<float>& out) {
    Impl& s = *d_;
    s.f1.clear(); s.pre.run(iq, n, s.f1);
    s.fm.resize(s.f1.size());
    const float k = (float)(s.fsOut / (2 * kPi) / s.dev * 112.0);
    for (size_t i = 0; i < s.f1.size(); i++) { s.fm[i] = 128.f + k * std::arg(s.f1[i] * std::conj(s.prev)); s.prev = s.f1[i]; }
    s.f2.clear(); s.post.run(s.fm.data(), s.fm.size(), s.f2);
    s.rrc.run(s.f2.data(), s.f2.size(), out);
}

} // namespace dect2::muse
