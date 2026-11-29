// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// MUSE generator -> FM (real RF and IQ) -> demodulator -> baseband; emulated receiver stages recover the picture targets; noise sweep.
#include "dect2/muse/muse_demod.h"
#include "dect2/muse/muse_gen.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2::muse;

static float cubic(const std::vector<float>& v, double p) {
    const long i = (long)std::floor(p); const float t = (float)(p - i);
    auto g = [&](long k) { return v[(size_t)std::clamp(k, 0L, (long)v.size() - 1)]; };
    const float a = g(i - 1), b = g(i), c = g(i + 1), d = g(i + 2);
    return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}
// Sample the demodulated waveform at the symbols of the middle of three concatenated frames.
static std::vector<float> sampleMiddle(const std::vector<float>& w, double fs, double delay) {
    const size_t N = (size_t)kH * kW;
    std::vector<float> o(N);
    for (size_t k = 0; k < N; k++) o[k] = cubic(w, (double)(N + k) * fs / kPixelHz + delay);
    return o;
}
struct Cmp { double rms, snr; int maxErr; };
static Cmp compare(const std::vector<float>& ref, const std::vector<float>& got) {
    double e = 0, s = 0;
    for (size_t i = 0; i < ref.size(); i++) { const double d = got[i] - ref[i], r = ref[i] - 128.0; e += d * d; s += r * r; }
    return {std::sqrt(e / ref.size()), 10 * std::log10(s / std::max(e, 1e-9)), 0};
}
static int syncBad(const std::vector<float>& b) {   // lines whose HD sync edge has the wrong polarity or is weaker than 100 levels
    int bad = 0;
    for (int r = 0; r < kH; r++) {
        const float* v = &b[(size_t)r * kW];
        const float d = (v[7] + v[8] + v[9]) / 3 - (v[1] + v[2] + v[3]) / 3;
        const float s = r == 0 ? 1.f : r == 1 ? -1.f : (r % 2 == 0 ? -1.f : 1.f);
        if (d * s < 100.f) bad++;
    }
    return bad;
}

int main() {
    int fails = 0;
    const MusePicture pic = museTestPicture();
    Control c; c.motionInfo = 1; c.still = 1; c.hMotion = 5;
    const MuseFrameOut fr = museGenerateFrame(pic, c);

    // 1. receiver stages recover the target (emphasis, non-linearity and gamma inverted)
    std::vector<float> dec(fr.baseband.size());
    museEmulateRx(fr.baseband.data(), dec.data());
    double worst = 0, mse = 0; size_t cnt = 0;
    for (size_t i = 0; i < dec.size(); i++) { const double d = std::fabs(dec[i] - fr.target[i]); worst = std::max(worst, d); mse += d * d; cnt++; }
    std::printf("stages: max error %.3f, rms %.4f levels\n", worst, std::sqrt(mse / cnt));
    if (worst > 1.5) { fails++; std::printf("FAIL: stage inversion\n"); }
    float lo = 255, hi = 0;
    for (float v : fr.baseband) { lo = std::min(lo, v); hi = std::max(hi, v); }
    std::printf("baseband range %.1f .. %.1f, sync bad lines %d\n", lo, hi, syncBad(fr.baseband));
    if (syncBad(fr.baseband) != 0) { fails++; std::printf("FAIL: generator sync\n"); }
    // control rows decode from the generated baseband
    { const float* rows[5]; for (int i = 0; i < 5; i++) rows[i] = &fr.baseband[(size_t)(kCtrlRow0[0] + i) * kW + kCtrlCol0];
      const Control d = controlFromBits(controlDecodeBits(rows));
      if (d.motionInfo != 1 || d.hMotion != 5 || d.still != 1) { fails++; std::printf("FAIL: control rows\n"); } }

    std::vector<float> three;
    for (int i = 0; i < 3; i++) three.insert(three.end(), fr.baseband.begin(), fr.baseband.end());

    // 2. real RF at 62.5 Msps
    const std::vector<float> rf = museFmRf(three);
    MuseDemod dr(MuseDemod::Input::Rf, 62.5e6);
    std::vector<float> w;
    dr.process(rf.data(), rf.size(), w);
    const std::vector<float> got = sampleMiddle(w, dr.outRate(), dr.delay());
    const Cmp a = compare(fr.baseband, got);
    std::printf("RF  62.5 Msps: baseband rms error %.3f levels, SNR %.1f dB, sync bad lines %d\n", a.rms, a.snr, syncBad(got));
    if (a.rms > 6.0 || syncBad(got) != 0) { fails++; std::printf("FAIL: RF loop\n"); }

    // 3. complex IQ at 40.5 Msps
    const std::vector<std::complex<float>> iq = museFmIq(three, 40.5e6);
    MuseDemod di(MuseDemod::Input::Iq, 40.5e6);
    std::vector<float> w2;
    di.process(iq.data(), iq.size(), w2);
    const std::vector<float> got2 = sampleMiddle(w2, di.outRate(), di.delay());
    const Cmp b = compare(fr.baseband, got2);
    std::printf("IQ  40.5 Msps: baseband rms error %.3f levels, SNR %.1f dB, sync bad lines %d\n", b.rms, b.snr, syncBad(got2));
    if (b.rms > 6.0 || syncBad(got2) != 0) { fails++; std::printf("FAIL: IQ loop\n"); }

    // 4. streaming in odd blocks gives the same result
    { MuseDemod ds(MuseDemod::Input::Rf, 62.5e6); std::vector<float> ws; size_t p = 0, step = 1237;
      while (p < rf.size()) { const size_t n = std::min(step, rf.size() - p); ds.process(rf.data() + p, n, ws); p += n; step = step * 3 % 40009 + 11; }
      double d = 0; for (size_t i = 0; i < std::min(ws.size(), w.size()); i++) d = std::max(d, (double)std::fabs(ws[i] - w[i]));
      std::printf("streaming vs one block: max difference %.5f\n", d);
      if (d > 0.01 || ws.size() != w.size()) { fails++; std::printf("FAIL: streaming\n"); } }

    // 5. FM noise sweep (real RF, carrier-to-noise in 20 MHz)
    std::mt19937 rng(1); std::normal_distribution<float> nd(0.f, 1.f);
    double prevSnr = 1e9;
    for (int cnr = 40; cnr >= 15; cnr -= 5) {
        const float sig = (float)std::sqrt(0.5 * 31.25e6 / (20e6 * std::pow(10.0, cnr / 10.0)));
        std::vector<float> nz(rf); for (auto& v : nz) v += sig * nd(rng);
        MuseDemod dn(MuseDemod::Input::Rf, 62.5e6); std::vector<float> wn;
        dn.process(nz.data(), nz.size(), wn);
        const Cmp x = compare(fr.baseband, sampleMiddle(wn, dn.outRate(), dn.delay()));
        std::printf("CNR %2d dB: baseband SNR %.1f dB (rms error %.2f levels)\n", cnr, x.snr, x.rms);
        if (cnr == 40 && x.snr < 25.0) { fails++; std::printf("FAIL: SNR at 40 dB CNR\n"); }
        if (x.snr > prevSnr + 1.0) { fails++; std::printf("FAIL: SNR not monotone\n"); }
        prevSnr = x.snr;
    }
    std::printf(fails ? "muse_gen: FAILED\n" : "muse_gen: ok\n");
    return fails ? 1 : 0;
}
