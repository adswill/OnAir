// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// End to end: the real Hunter on a synthetic band (a 50 kHz comb, two steady spurs, two AM carriers, a noise burst in one pass, and a louder
// noise floor above 102 MHz). The learned stage 1 must keep the comb and the spurs out of the candidates, let the AM carriers through, and
// give the louder part of the band a higher learned threshold.
#include "dect2/fastscan/hunt.h"
#include "dect2/scan/learnwire.h"
#include <cmath>
#include <complex>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace dect2;
using namespace dect2::fastscan;

namespace {

struct Tone { double hz; double amp; bool am; };

// A radio that makes its band from tones and noise. Noise is quiet below 102 MHz and 20 times louder above; pass 3 carries a 10 dB burst.
class Band : public sweep::SweepSource {
public:
    Band(std::vector<Tone> tones, int retuneLimit, int hops) : tones_(std::move(tones)), limit_(retuneLimit), hops_(hops) {}
    bool retune(double c, std::string& err) override {
        if (n_ >= limit_) { err = "end of test"; return false; }
        centre_ = c;
        n_++;
        return true;
    }
    size_t capture(cf32* out, size_t n) override {
        const int pass = (n_ - 1) / hops_;
        const double na = (centre_ >= 102e6 ? 0.02 : 0.001) * (pass == 3 ? 3.16 : 1.0);
        for (size_t i = 0; i < n; i++, k_++) {
            const double t = (double)k_ / rate_;
            std::complex<double> v(0, 0);
            for (const Tone& tn : tones_) {
                if (std::fabs(tn.hz - centre_) > 0.45 * rate_) continue;
                const double w = tn.am ? 1 + 0.5 * std::sin(2 * M_PI * 1000 * t) : 1;
                v += tn.amp * w * std::polar(1.0, 2 * M_PI * (tn.hz - centre_) * t);
            }
            v += std::complex<double>(na * (2 * u() - 1), na * (2 * u() - 1));
            out[i] = cf32((float)v.real(), (float)v.imag());
        }
        return n;
    }
    double sampleRate() const override { return rate_; }

private:
    double u() { seed_ = seed_ * 6364136223846793005ULL + 1442695040888963407ULL; return (double)(seed_ >> 11) / 9007199254740992.0; }
    std::vector<Tone> tones_;
    int limit_, hops_;
    int n_ = 0;
    double centre_ = 0, rate_ = 2.4e6;
    size_t k_ = 0;
    unsigned long long seed_ = 12345;
};

int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); failures++; } } while (0)

int64_t key(double hz) { return (int64_t)std::lround(hz); }

}  // namespace

int main() {
    const RadioProfile rp = radioProfile("");
    FreqRange r;
    r.loHz = 100e6;
    r.hiHz = 104e6;
    const int hops = huntSetup(r, *huntTarget("dmr"), 0, rp).hops;
    CHECK(hops >= 2, "the test range needs at least two hops");

    std::vector<Tone> tones;
    for (int k = 0; k < 6; k++) tones.push_back({100.30e6 + k * 50e3, 0.05, false});   // the comb
    tones.push_back({100.90e6, 0.05, false});                                          // steady spurs
    tones.push_back({101.20e6, 0.05, false});
    tones.push_back({100.20e6, 0.03, true});                                           // AM carriers
    tones.push_back({101.50e6, 0.03, true});

    HuntConfig cfg;
    cfg.range = r;
    cfg.target = "dmr";          // no proof: every hit stays a candidate and is reported as a false one
    cfg.thresholdDb = 10;
    cfg.maxSec = 1e9;
    cfg.epochS = 1.7e9;
    scan::ScanLearn L;
    scan::SpurParams sp;
    sp.maxBins = 6;              // a pure tone's -20 dB width is a few bins here
    L.spurs = scan::SpurDb(sp);
    cfg.learn = &L;
    cfg.learnedGate = true;

    // run 1: eight full passes, the source then ends
    {
        Band src(tones, 8 * hops, hops);
        HuntLock lock;
        std::string err;
        Hunter h(cfg, rp);
        const bool got = h.run(src, nullptr, lock, err);
        CHECK(!got, "no proof on a synthetic band with a dmr target");
        CHECK(L.learn.sweeps() == 8, "one learning sweep per full pass");
        CHECK(L.learn.bins() == (size_t)hops * kLookBins, "the noise model covers every bin of the pass");
    }
    // comb lines never become candidates
    for (int k = 0; k < 6; k++) CHECK(L.locks.record(key(100.30e6 + k * 50e3)) == nullptr, "a comb line became a candidate");
    // the AM carriers pass stage 1 and are reported as candidates that did not prove
    const scan::LockRecord* am1 = L.locks.record(key(100.20e6));
    const scan::LockRecord* am2 = L.locks.record(key(101.50e6));
    CHECK(am1 && am1->emptyOpens >= 1, "the 100.20 MHz AM carrier did not pass stage 1");
    CHECK(am2 && am2->emptyOpens >= 1, "the 101.50 MHz AM carrier did not pass stage 1");
    // steady spurs are learned, and a learned spur is no candidate
    CHECK(L.spurs.isSpur(100.90e6), "the 100.90 MHz spur was not learned");
    CHECK(L.spurs.isSpur(101.20e6), "the 101.20 MHz spur was not learned");
    const scan::LockRecord* s1 = L.locks.record(key(100.90e6));
    const int s1Before = s1 ? s1->emptyOpens : 0;

    // run 2: three more passes on the same learning state; the spur must not open again
    {
        Band src(tones, 3 * hops, hops);
        HuntLock lock;
        std::string err;
        Hunter h(cfg, rp);
        h.run(src, nullptr, lock, err);
    }
    const scan::LockRecord* s1b = L.locks.record(key(100.90e6));
    CHECK((s1b ? s1b->emptyOpens : 0) == s1Before, "the learned spur opened again");

    // learned thresholds adapt: the loud part of the band has a higher threshold than the quiet part
    const size_t quietBin = 0 * kLookBins + kLookBins / 2;
    const size_t loudBin = (size_t)(hops - 1) * kLookBins + kLookBins / 2;
    CHECK(L.learn.thresholdDb(loudBin) > L.learn.thresholdDb(quietBin) + 10.0f, "the learned threshold did not adapt to the louder noise");

    // DBGHUNT temporary: final state of every tone
    for (const Tone& tn : tones) {
        const scan::LockRecord* rr = L.locks.record(key(tn.hz));
        std::fprintf(stderr, "DBGHUNT final %.4f MHz am %d spur %d empty %d\n", tn.hz / 1e6, (int)tn.am, (int)L.spurs.isSpur(tn.hz), rr ? rr->emptyOpens : -1);
    }
    if (failures == 0) std::printf("test_scan_learnwire: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
