// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hunt on AM airband (#767): a steady voice transmission of 30 s (a Volmet) at medium level must be found, a short push-to-talk burst must be
// found, and an unmodulated constant carrier (a birdie) must not. The hunt runs with the learned state the app uses (spur database, noise model).
#include "dect2/fastscan/hunt.h"
#include "dect2/scan/learnwire.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace dect2;
using namespace dect2::fastscan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static uint64_t mix(uint64_t x) { x += 0x9E3779B97F4A7C15ULL; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL; x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL; return x ^ (x >> 31); }

// one AM carrier: voice = band-limited audio (300..3000 Hz tones with a syllabic envelope and pauses) at the given depth; else unmodulated
struct AmSig {
    double freqHz = 0, amp = 0.5, depth = 0.6, tStart = 0, tEnd = 1e9;
    bool voice = true;
    uint64_t seed = 1;
    double audio(double t) const {
        double a = 0;
        for (int k = 0; k < 24; k++) {
            const double f = 300.0 + 2700.0 * (double)(mix(seed * 131 + k) & 1023) / 1024.0;
            const double ph = 2 * M_PI * (double)(mix(seed * 17 + k) & 1023) / 1024.0;
            a += std::sin(2 * M_PI * f * t + ph);
        }
        a /= 6.0;   // rms 0.58 of full scale ~ peak about 1 for the sum
        const double syl = 0.5 + 0.5 * std::sin(2 * M_PI * 3.5 * t + 0.3 * std::sin(2 * M_PI * 0.37 * t));   // syllables
        const double word = std::fmod(t, 2.3) < 1.9 ? 1.0 : 0.0;                                            // pauses between phrases
        return std::max(-1.0, std::min(1.0, a * syl * word));
    }
    void add(cf32* out, size_t n, double t0, double rate, double offHz) const {
        for (size_t i = 0; i < n; i++) {
            const double t = t0 + (double)i / rate;
            if (t < tStart || t >= tEnd) continue;
            const double env = voice ? amp * (1.0 + depth * audio(t - tStart)) : amp;
            const std::complex<double> o = std::polar(env, 2 * M_PI * offHz * t);
            out[i] += cf32((float)o.real(), (float)o.imag());
        }
    }
};

class SimSource : public sweep::SweepSource {
public:
    SimSource(std::vector<AmSig> s, double rate, uint64_t seed) : sigs_(std::move(s)), rate_(rate), rng_(seed) {}
    bool retune(double hz, std::string&) override { fc_ = hz; return true; }
    size_t capture(cf32* out, size_t n) override {
        std::normal_distribution<float> g(0.f, 0.7071f);
        for (size_t i = 0; i < n; i++) out[i] = cf32(g(rng_), g(rng_));
        for (auto& s : sigs_) {
            const double off = s.freqHz - fc_;
            if (std::fabs(off) < rate_ * 0.45) s.add(out, n, t_, rate_, off);
        }
        t_ += (double)n / rate_;
        return n;
    }
    double sampleRate() const override { return rate_; }
    void discard(double sec) override { t_ += sec; }
    double t_ = 0;
private:
    std::vector<AmSig> sigs_;
    double rate_, fc_ = 0;
    std::mt19937_64 rng_;
};

// One hunt run like the app's: a single Hunter sweeps until it locks (or maxSec), with the learned state when 'learn' is set.
static bool huntRun(SimSource& src, bool learn, double maxSec, HuntLock& lk, double* lockSec) {
    HuntConfig cfg;
    cfg.range = {118e6, 126e6};
    cfg.target = "am";
    cfg.settleSec = 0.006;
    cfg.maxSec = maxSec;
    scan::ScanLearn L;
    if (learn) { cfg.learn = &L; cfg.epochS = 1.7e9; }
    Hunter h(cfg, radioProfile("rtlsdr"));
    std::string err;
    const bool got = h.run(src, nullptr, lk, err);
    *lockSec = h.stats().lockLatencySec;
    return got;
}

int main() {
    const double R = 2.56e6;
    const double fVol = 121.725e6, fBirdie = 123.9e6, fPtt = 124.8e6;
    for (int learn = 0; learn < 2; learn++) {
        // (a) a Volmet: 30 s of speech with pauses between phrases, medium level, 30..80 % depth; the hunt starts inside a pause.
        //     (b) an unmodulated carrier is on the whole time and must never be the lock.
        for (double amp : {0.35, 0.5, 1.2}) {
            for (double depth : {0.3, 0.8}) {
                AmSig v; v.freqHz = fVol; v.amp = amp; v.depth = depth; v.seed = 5; v.tStart = -1.95; v.tEnd = 28;
                AmSig b; b.freqHz = fBirdie; b.amp = amp; b.voice = false;
                SimSource src({v, b}, R, 77);
                HuntLock lk; double at = 0;
                const bool got = huntRun(src, learn, 30, lk, &at);
                printf("learn %d amp %.2f depth %.1f: %s %.4f MHz after %.2f s  %s\n", learn, amp, depth, got ? "locked" : "no lock", lk.freqHz / 1e6, at, lk.proof.c_str());
                CHECK(got);
                CHECK(got && std::fabs(lk.freqHz - fVol) < 7000);
            }
        }
        // (b) alone: nothing may lock in 60 s
        for (double amp : {0.35, 1.2}) {
            AmSig b; b.freqHz = fBirdie; b.amp = amp; b.voice = false;
            SimSource src({b}, R, 78);
            HuntLock lk; double at = 0;
            const bool got = huntRun(src, learn, 60, lk, &at);
            printf("learn %d birdie amp %.2f: %s\n", learn, amp, got ? "LOCKED" : "ignored");
            CHECK(!got);
        }
        // (c) short push-to-talk bursts (1 s of speech, 4 s apart) next to the birdie: the burst is found
        for (double amp : {0.35, 1.2}) {
            std::vector<AmSig> sigs;
            AmSig b; b.freqHz = fBirdie; b.amp = amp; b.voice = false; sigs.push_back(b);
            for (int k = 0; k < 8; k++) { AmSig x; x.freqHz = fPtt; x.amp = amp; x.depth = 0.6; x.seed = 9 + k; x.tStart = 1.0 + 4.0 * k; x.tEnd = x.tStart + 1.0; sigs.push_back(x); }
            SimSource src(sigs, R, 79);
            HuntLock lk; double at = 0;
            const bool got = huntRun(src, learn, 30, lk, &at);
            printf("learn %d ptt amp %.2f: %s %.4f MHz after %.2f s\n", learn, amp, got ? "locked" : "no lock", lk.freqHz / 1e6, at);
            CHECK(got && std::fabs(lk.freqHz - fPtt) < 7000);
        }
    }
    printf("%s\n", gFail ? "FAILED" : "ok");
    return gFail ? 1 : 0;
}
