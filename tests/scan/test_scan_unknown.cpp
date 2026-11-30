// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hunt, unknown candidates and the "any" target: a candidate that fails its proof becomes an unknown Found row (the best guess, shown grey, and
// its evidence) that the Unknown filter counts; "Any signal" tries every registered proof and holds on the first one that proves.
#include "dect2/fastscan/hunt.h"
#include "dect2/fastscan/hunt_ui.h"
#include "scan/hunt_vm.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace dect2;
using namespace dect2::fastscan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

namespace {
const double kRate = 2.56e6;

uint64_t mix(uint64_t x) { x += 0x9E3779B97F4A7C15ULL; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL; x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL; return x ^ (x >> 31); }
double lvl(int d) { return d == 1 ? 3 : d == 0 ? 1 : d == 2 ? -1 : -3; }

// DMR-style 4-level symbols at 4800 symbols/s: the 24-symbol sync word closes every 144-symbol slot (the word tests/fastscan/test_hunt.cpp uses)
double dmrLevel(uint64_t k) {
    static const uint64_t sync = 0x755FD7DF75F7ULL;
    const uint64_t q = k % 144;
    if (q >= 120) return lvl((int)((sync >> (2 * (23 - (q - 120)))) & 3));
    return lvl((int)(mix(7919 + k) & 3));
}
double dmrDeviation(double t) {   // Hz
    const double p = t * 4800.0 - 0.5;
    const long k = (long)std::floor(p);
    const double u = p - (double)k;
    auto L = [](long j) { return dmrLevel((uint64_t)std::max(0L, j)) * 648.0; };
    return L(k) * (1 - u) + L(k + 1) * u;
}

// One carrier at freqHz (DMR-style, or speech-like FM) over complex noise. retune() moves the band; time moves with the samples.
class OneCarrier : public sweep::SweepSource {
public:
    enum Kind { Voice, Dmr };
    OneCarrier(Kind k, double freqHz, uint64_t seed) : kind_(k), freq_(freqHz), rng_(seed) {}
    bool retune(double hz, std::string&) override { fc_ = hz; return true; }
    size_t capture(cf32* out, size_t n) override {
        std::normal_distribution<float> g(0.f, 0.7071f);
        for (size_t i = 0; i < n; i++) out[i] = cf32(g(rng_), g(rng_));
        const double off = freq_ - fc_;
        if (std::fabs(off) < kRate * 0.45) {
            for (size_t i = 0; i < n; i++) {
                const double t = t_ + (double)i / kRate;
                const double dev = kind_ == Dmr ? dmrDeviation(t) : 3000 * (0.5 * std::sin(2 * M_PI * 400 * t) + 0.5 * std::sin(2 * M_PI * 1100 * t));
                phase_ += 2 * M_PI * dev / kRate;
                const std::complex<double> z = std::polar(1.2, phase_) * std::polar(1.0, 2 * M_PI * off * t);
                out[i] += cf32((float)z.real(), (float)z.imag());
            }
        }
        t_ += (double)n / kRate;
        return n;
    }
    double sampleRate() const override { return kRate; }
    void discard(double sec) override { t_ += sec; }
private:
    Kind kind_;
    double freq_, fc_ = 0, t_ = 0, phase_ = 0;
    std::mt19937_64 rng_;
};
}  // namespace

int main() {
    const RadioProfile rtl = radioProfile("rtlsdr");
    std::string e;

    // ---- the Found book: unknown rows, counted by the Unknown filter ----
    {
        huntvm::FoundBook b;
        b.unknown(462.5125e6, "dmr", "DMR sync r=0.61 hits=0, snr 12.0 dB, width 9.0 kHz", 100);
        b.unknown(462.5125e6, "dmr", "DMR sync r=0.63 hits=0, snr 12.4 dB, width 9.0 kHz", 110);   // the same channel: one row, two hits
        b.unknown(124.9e6, "", "carrier only, snr 8.0 dB", 90);
        CHECK(b.rows().size() == 2);
        const huntvm::Row* r = b.find(462.5125e6);
        CHECK(r && !r->proven && r->hits == 2 && r->guess == "dmr" && r->proof.find("r=0.63") != std::string::npos);
        CHECK(huntvm::count(b.rows(), huntvm::Filter::Unknown) == 2 && huntvm::count(b.rows(), huntvm::Filter::Proven) == 0);
        // a later proof on that channel: it becomes proven and leaves the Unknown filter
        b.seen(462.5125e6, "dmr", "BS voice sync", 120);
        CHECK(b.find(462.5125e6)->proven && b.find(462.5125e6)->mode == "dmr" && b.find(462.5125e6)->proof == "BS voice sync");
        CHECK(huntvm::count(b.rows(), huntvm::Filter::Unknown) == 1 && huntvm::count(b.rows(), huntvm::Filter::Proven) == 1);
        // more evidence on a proven channel keeps its proof and counts the hit
        b.unknown(462.5125e6, "", "carrier only", 130);
        CHECK(b.find(462.5125e6)->proof == "BS voice sync" && b.find(462.5125e6)->hits == 4);
    }

    // ---- the registry: "any" is a target and a menu choice, with the longest confirm ----
    {
        const HuntTarget* a = huntTarget("any");
        CHECK(a && a->name == "Any signal");
        bool choice = false;
        for (const auto& c : huntChoices()) if (std::string(c.id) == "any") choice = true;
        CHECK(choice);
        CHECK(a && huntTarget("pocsag") && a->confirmSec >= huntTarget("pocsag")->confirmSec);
    }

    // ---- "any": a DMR carrier proves, noise does not ----
    {
        const size_t n = (size_t)(0.25 * kRate);
        OneCarrier d(OneCarrier::Dmr, 0, 5), nz(OneCarrier::Voice, 50e6, 7);   // nz is 50 MHz away from the tuned centre: noise only
        std::vector<cf32> x(n), y(n);
        d.retune(0, e); d.capture(x.data(), n);
        nz.retune(0, e); nz.capture(y.data(), n);
        const Proof p = proveTarget(*huntTarget("any"), x.data(), n, kRate, 0);
        CHECK(p.ok && p.mode == "dmr");
        const Proof q = proveTarget(*huntTarget("any"), y.data(), n, kRate, 0);
        CHECK(!q.ok && q.mode.empty());
    }

    // ---- a candidate no proof confirms: the evidence is kept, no guess for speech-like FM ----
    {
        const size_t n = (size_t)(0.12 * kRate);
        OneCarrier v(OneCarrier::Voice, 0, 3);
        std::vector<cf32> x(n);
        v.retune(0, e); v.capture(x.data(), n);
        HuntCandidate c; c.offHz = 0; c.snrDb = 14; c.bwHz = 9000;
        const HuntUnknown u = describeUnknown(x.data(), n, kRate, 0, 131.5e6, c);
        CHECK(u.freqHz == 131.5e6 && u.snrDb == 14 && u.bwHz == 9000);
        printf("TMPDBG guess='%s' proof: %s\n", u.guess.c_str(), u.evidence.c_str());   // TEMP DEBUG, remove
        CHECK(u.guess.empty());
        CHECK(u.evidence.find("snr 14.0 dB") != std::string::npos && u.evidence.find("width 9.0 kHz") != std::string::npos);
    }

    // ---- the hunt reports a failed candidate through onUnknown; it does not lock ----
    {
        OneCarrier src(OneCarrier::Voice, 131.5e6, 9);
        HuntConfig cfg;
        cfg.range = {130e6, 133e6};
        cfg.target = "dmr";
        cfg.settleSec = 0.006;
        cfg.maxSec = 2.0;
        std::vector<HuntUnknown> seen;
        cfg.onUnknown = [&](const HuntUnknown& u) { seen.push_back(u); };
        Hunter h(cfg, rtl);
        HuntLock lk;
        const bool got = h.run(src, nullptr, lk, e);
        CHECK(!got && !lk.locked);
        bool near = false;
        for (const HuntUnknown& u : seen) if (std::fabs(u.freqHz - 131.5e6) < 12500 && u.guess.empty() && !u.evidence.empty()) near = true;
        CHECK(near);
    }

    // ---- "any" holds on the carrier it proves and names the mode it proved ----
    {
        OneCarrier src(OneCarrier::Dmr, 441.0e6, 11);
        HuntConfig cfg;
        cfg.range = {440e6, 443e6};
        cfg.target = "any";
        cfg.settleSec = 0.006;
        cfg.maxSec = 6.0;
        Hunter h(cfg, rtl);
        HuntLock lk;
        const bool got = h.run(src, nullptr, lk, e);
        CHECK(got && lk.locked && lk.mode == "dmr");
        CHECK(got && std::fabs(lk.freqHz - 441.0e6) < 12500);
    }

    printf(gFail ? "test_scan_unknown: %d FAILED\n" : "test_scan_unknown: all passed\n", gFail);
    return gFail ? 1 : 0;
}
