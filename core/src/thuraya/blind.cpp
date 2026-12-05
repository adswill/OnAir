// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/thuraya/blind.h"
#include "dect2/dsp/fftutil.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>

namespace dect2::blind {
namespace {

// the power spectrum of y (Hann window), length a power of two
std::vector<double> powerSpectrum(std::vector<cf32> y) {
    const size_t n = y.size();
    for (size_t i = 0; i < n; i++) y[i] *= (float)(0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)n));
    Fft f((int)n);
    f.forward(y.data());
    std::vector<double> p(n);
    for (size_t i = 0; i < n; i++) p[i] = std::norm(y[i]);
    return p;
}

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + (long)v.size() / 2, v.end());
    return v[v.size() / 2];
}

struct Peak { double hz = 0; double ratio = 0; };

// the strongest bin of p between lo and hi Hz (signed, bins wrapped), as the sum of it and its two neighbours (a line between bins counts
// in full) over the median of the bins within refHz of it (its own five left out): a line stands out of the local spectrum, a smooth
// spectral shape does not. Noise alone gives about 10-12 dB at the best of a few thousand bins.
Peak peak(const std::vector<double>& p, double rate, double lo, double hi, double refHz) {
    const long n = (long)p.size();
    const double bin = rate / (double)n;
    auto at = [&](long k) { return p[(size_t)(((k % n) + n) % n)]; };
    Peak best;
    long bk = 0;
    double bv = -1;
    for (long k = (long)std::ceil(lo / bin); k <= (long)std::floor(hi / bin); k++)
        if (at(k) > bv) { bv = at(k); bk = k; }
    if (bv < 0) return best;
    const long rw = std::max(16L, (long)(refHz / bin));
    std::vector<double> ref;
    for (long k = bk - rw; k <= bk + rw; k++) if (std::labs(k - bk) > 2) ref.push_back(at(k));
    const double med = std::max(median(ref), 1e-30);
    const double a = at(bk - 1), b = at(bk), c = at(bk + 1);
    const double den = a - 2 * b + c;
    const double d = den != 0 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0;
    best.hz = (bk + d) * bin;
    best.ratio = (a + b + c) / med;
    return best;
}

// the strongest bin within halfHz of f, its own +-3 bins left out, over the bin at f: a line of the modulation stands alone, a comb of
// lines at the frame rate (known symbols repeated in every burst of a TDMA carrier, or the bursts going on and off) has neighbours of
// about its own strength. *spacing: the nearest neighbour of at least half the strongest one's power (the comb's spacing, the frame rate).
double neighbour(const std::vector<double>& p, double rate, double f, double halfHz, double* spacing = nullptr) {
    const long n = (long)p.size();
    const double bin = rate / (double)n;
    auto at = [&](long k) { return p[(size_t)(((k % n) + n) % n)]; };
    const long c = std::lround(f / bin), w = (long)(halfHz / bin);
    double top = 0;
    for (long k = c - w; k <= c + w; k++) if (std::labs(k - c) > 3) top = std::max(top, at(k));
    if (spacing) {
        *spacing = 0;
        for (long d = 4; d <= w && *spacing == 0; d++)
            for (long k : {c - d, c + d})
                if (at(k) >= 0.5 * top && at(k) >= at(k - 1) && at(k) >= at(k + 1)) {
                    const double a = at(k - 1), b = at(k), e = at(k + 1), den = a - 2 * b + e;
                    const double fk = (double)k + (den != 0 ? std::clamp(0.5 * (a - e) / den, -0.5, 0.5) : 0.0);
                    *spacing = std::fabs(fk * bin - f);
                    break;
                }
    }
    return top / std::max(std::max(at(c), std::max(at(c - 1), at(c + 1))), 1e-30);
}

std::vector<cf32> power(const std::vector<cf32>& x, int k) {
    std::vector<cf32> y(x.size());
    for (size_t i = 0; i < x.size(); i++) {
        std::complex<double> v = x[i], r = 1;
        for (int j = 0; j < k; j++) r *= v;
        y[i] = cf32((float)r.real(), (float)r.imag());
    }
    return y;
}

}  // namespace

Result measure(const std::vector<cf32>& xin, double rate, double widthHz) { return measure(std::vector<std::vector<cf32>>{xin}, rate, widthHz); }

Result measure(const std::vector<std::vector<cf32>>& blocks, double rate, double widthHz) {
    Result r;
    size_t n = 1, shortest = SIZE_MAX;
    for (const auto& b : blocks) shortest = std::min(shortest, b.size());
    if (blocks.empty()) return r;
    while (n * 2 <= shortest) n *= 2;
    if (n < 4096) return r;
    std::vector<std::vector<cf32>> xs;
    for (const auto& b : blocks) {
        std::vector<cf32> x(b.begin(), b.begin() + (long)n);
        double pw = 0;   // unit power, so the powers of x stay in range
        for (auto v : x) pw += std::norm(v);
        const float g = (float)(1.0 / std::sqrt(std::max(pw / (double)n, 1e-30)));
        for (auto& v : x) v *= g;
        xs.push_back(std::move(x));
    }
    // the spectrum of f(block), averaged over the blocks (lines add, the noise floor only smooths)
    auto avgSpectrum = [&](auto f) {
        std::vector<double> acc;
        for (const auto& b : xs) {
            const auto p = powerSpectrum(f(b));
            if (acc.empty()) acc = p; else for (size_t i = 0; i < n; i++) acc[i] += p[i];
        }
        return acc;
    };
    const double nyq = rate / 2;
    // 1) the symbol rate: a line in the spectrum of |x|^2 between 0.4 and 1.8 times the width
    {
        const auto p = avgSpectrum([&](const std::vector<cf32>& b) {
            std::vector<cf32> e(n);
            double m = 0;
            for (size_t i = 0; i < n; i++) m += std::norm(b[i]);
            m /= (double)n;
            for (size_t i = 0; i < n; i++) e[i] = cf32((float)(std::norm(b[i]) - m), 0.f);
            return e;
        });
        const double lo = 0.4 * widthHz, hi = std::min(1.8 * widthHz, 0.95 * nyq);
        const Peak pk = peak(p, rate, lo, hi, 0.1 * widthHz);
        r.rateDb = (float)(10 * std::log10(std::max(pk.ratio, 1e-9)));
        if (pk.ratio > 80) { r.rateFound = true; r.symRate = pk.hz; }
    }
    // 2) the order: the lowest power with a line (search where k x a carrier offset of up to 0.15 x the width can put it)
    const double offMax = std::max(0.15 * widthHz, 200.0);
    for (int k : {2, 4, 8}) {
        const auto p = avgSpectrum([&](const std::vector<cf32>& b) { return power(b, k); });
        const double span = std::min(k * offMax, 0.95 * nyq);
        const Peak pk = peak(p, rate, -span, span, 0.1 * widthHz);
        double sp = 0;
        const double nb = pk.ratio > 100 ? neighbour(p, rate, pk.hz, 2000, &sp) : 0;
        if (pk.ratio > 100 && nb >= 0.25 && sp > 0 && r.frameHz == 0) r.frameHz = sp;   // a comb: the carrier is framed
        if (pk.ratio > 100 && nb < 0.25) {
            r.order = k; r.offHz = pk.hz / k; r.orderDb = (float)(10 * std::log10(pk.ratio));
            if (k == 4 && r.rateFound) {   // pi/4-QPSK: twin lines in x^4, the symbol rate apart (4 x the offset +- half the rate)
                const double tol = 0.03 * r.symRate;
                Peak side[2];
                for (int i = 0; i < 2; i++) {
                    const double c = pk.hz + (i ? 1.0 : -1.0) * r.symRate;
                    side[i] = peak(p, rate, c - tol, c + tol, 0.1 * widthHz);
                }
                // the strongest x^4 line of QPSK sits at 4 x the offset with weaker lines on both sides; of pi/4-QPSK, two equal lines a rate
                // apart, and on the far side of each only the much weaker ones
                const Peak& best = side[0].ratio > side[1].ratio ? side[0] : side[1];
                const Peak& other = side[0].ratio > side[1].ratio ? side[1] : side[0];
                if (best.ratio > 100 && best.ratio > pk.ratio / 4 && other.ratio < best.ratio / 10) { r.pi4 = true; r.offHz = (pk.hz + best.hz) / 8; }
            }
            break;
        }
        if (k == 2) {   // MSK / GMSK: two lines in x^2 (2 x offset +- half the rate); |x|^2 is flat, so no rate line is expected
            const double s2 = std::min(2 * offMax + 1.2 * widthHz, 0.95 * nyq);
            const Peak a = peak(p, rate, -s2, s2, 0.1 * widthHz);
            if (a.ratio > 100 && neighbour(p, rate, a.hz, 2000) < 0.25) {
                const double lo = 0.3 * widthHz, hi = 1.6 * widthHz;
                Peak b;
                const Peak b1 = peak(p, rate, a.hz + lo, std::min(a.hz + hi, 0.95 * nyq), 0.1 * widthHz);
                const Peak b2 = peak(p, rate, std::max(a.hz - hi, -0.95 * nyq), a.hz - lo, 0.1 * widthHz);
                b = b1.ratio > b2.ratio ? b1 : b2;
                if (b.ratio > 100 && b.ratio > a.ratio / 6 && neighbour(p, rate, b.hz, 2000) < 0.25) {
                    const double sp = std::fabs(a.hz - b.hz);
                    // a shaped pi/2-BPSK carrier also has the |x|^2 line at that rate; MSK, constant in amplitude, has none
                    if (r.rateFound && std::fabs(r.symRate / sp - 1) < 0.03) r.pi2 = true;
                    else r.msk = true;
                    r.order = 2; r.symRate = sp; r.rateFound = true;
                    r.offHz = (a.hz + b.hz) / 4; r.orderDb = (float)(10 * std::log10(std::min(a.ratio, b.ratio)));
                    break;
                }
            }
        }
    }
    // 3) APSK (4 + 12 rings, as GMR-1 3G packet bursts use): the outer ring's 12 points at pi/12 + k pi/6 all go to pi in x^12, while
    // x^4 and x^8 hold only the weak inner ring's line
    if (r.order == 0 && r.rateFound) {
        const auto p = avgSpectrum([&](const std::vector<cf32>& b) { return power(b, 12); });
        const double span = std::min(12 * offMax, 0.95 * nyq);
        const Peak pk = peak(p, rate, -span, span, 0.1 * widthHz);
        // bursts (TDMA) split the line into a comb at the frame rate: here that still means APSK, as long as no lower power showed a comb
        // (known symbols repeated in every burst would have)
        double sp = 0;
        const double nb = pk.ratio > 100 ? neighbour(p, rate, pk.hz, 2000, &sp) : 1;
        if (pk.ratio > 100 && (nb < 0.25 || r.frameHz == 0)) {
            r.order = 12; r.apsk = true; r.offHz = pk.hz / 12; r.orderDb = (float)(10 * std::log10(pk.ratio));
            if (nb >= 0.25 && sp > 0) r.frameHz = sp;
        }
    }
    return r;
}

std::string text(const Result& r) {
    char rs[64] = "";
    if (r.rateFound) {
        if (r.symRate >= 1e6) snprintf(rs, sizeof rs, "%.3f Msymbol/s", r.symRate / 1e6);
        else if (r.symRate >= 1e4) snprintf(rs, sizeof rs, "%.2f ksymbol/s", r.symRate / 1e3);
        else snprintf(rs, sizeof rs, "%.0f symbol/s", r.symRate);
    }
    std::string mod;
    if (r.msk) mod = "MSK or GMSK";
    else if (r.pi2) mod = "pi/2-BPSK";
    else if (r.pi4) mod = "pi/4-QPSK";
    else if (r.order == 2) mod = "BPSK";
    else if (r.order == 4) mod = "QPSK (or square QAM)";
    else if (r.order == 8) mod = "8PSK (or pi/4-QPSK)";
    else if (r.apsk) mod = "16APSK or 32APSK (a 4 + 12 ring constellation)";
    std::string t = "measured from the signal: ";
    char fr[96] = "";
    if (r.frameHz > 0) snprintf(fr, sizeof fr, "; framed: a pattern repeats every %.1f ms (TDMA bursts, or a broadcast schedule)", 1000.0 / r.frameHz);
    if (!mod.empty() && r.rateFound) t += mod + " at " + rs;
    else if (!mod.empty()) t += mod + ", symbol rate not found";
    else if (r.rateFound && r.frameHz > 0) t += std::string(rs) + ", modulation not read";
    else if (r.rateFound) t += std::string(rs) + ", no phase line (16QAM / 16APSK or higher, FSK, or too weak)";
    else if (r.frameHz == 0) return "measured from the signal: no symbol-rate or phase line (noise-like: OFDM, spread spectrum, analogue, or too weak)";
    else t += "no symbol-rate line";
    return t + fr;
}

} // namespace dect2::blind
