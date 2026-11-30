// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan bench: synthetic sweeps of one band through the hunt's stage 1 (huntLook) and stage 2 (proveTarget). The band holds the confusers a
// real site has: an SMPS comb of 12 lines, 3 steady spurs, two broadband noise bursts, TETRA next to DMR, a weak AM voice, an NFM voice and a
// POCSAG burst. For every sweep and every target mode, the proof may hold only on that mode's own carrier, and every real signal must be held
// at least once. The signal model is the one in tests/fastscan/test_hunt.cpp (copied here, keep the two in step).
// Each sweep is a window of one pre-rendered band at a random start; the windows overlap, so the noise is not fresh per sweep.
#include "dect2/fastscan/hunt.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace dect2;
using namespace dect2::fastscan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static uint64_t mix(uint64_t x) { x += 0x9E3779B97F4A7C15ULL; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL; x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL; return x ^ (x >> 31); }

// Signal model (from tests/fastscan/test_hunt.cpp)
struct Sig {
    enum Kind { Dmr, Tetra, Pocsag, Am, Spur, FmVoice, NoiseBurst } kind = Spur;
    double freqHz = 0, amp = 1.2, tStart = 0, tEnd = 1e9, baud = 1200;
    uint64_t seed = 1;
    double phase = 0;   // FM integrator
    // the symbol / bit value k
    int sym(uint64_t k) const { return (int)(mix(seed * 7919 + k) & 3); }
    static double lvl(int d) { return d == 1 ? 3 : d == 0 ? 1 : d == 2 ? -1 : -3; }
    double dmrLevel(uint64_t k) const {
        static const uint64_t sync = 0x755FD7DF75F7ULL;
        const uint64_t q = k % 144;
        if (q >= 120) return lvl((int)((sync >> (2 * (23 - (q - 120)))) & 3));
        return lvl(sym(k));
    }
    int pocBit(uint64_t b) const {
        if (b < 576) return (int)((b + 1) & 1);
        const uint64_t q = (b - 576) % 544;
        if (q < 32) return (int)((0x7CD215D8u >> (31 - q)) & 1);
        return (int)(mix(seed * 31 + b) & 1);
    }
    void add(cf32* out, size_t n, double t0, double rate, double offHz) {
        for (size_t i = 0; i < n; i++) {
            const double t = t0 + (double)i / rate;
            if (t < tStart || t >= tEnd) continue;
            const double tt = t - tStart;
            std::complex<double> z(0, 0);
            const double w = 2 * M_PI * offHz * t;
            switch (kind) {
            case Dmr: case Pocsag: {
                const double sr = kind == Dmr ? 4800.0 : baud;
                const double x = tt * sr - 0.5;
                const long k = (long)std::floor(x);
                const double u = x - (double)k;
                auto L = [&](long j) { j = std::max(0L, j); return kind == Dmr ? dmrLevel((uint64_t)j) * 648.0 : (pocBit((uint64_t)j) ? 4500.0 : -4500.0); };
                const double f = L(k) * (1 - u) + L(k + 1) * u;
                phase += 2 * M_PI * f / rate;
                z = std::polar(amp, phase);
                break;
            }
            case Tetra: {
                const double x = tt * 18000.0 - 0.5;
                const long k = (long)std::floor(x);
                const double u = x - (double)k;
                auto S = [&](long j) { j = std::max(0L, j); const int d = sym((uint64_t)j); return std::complex<double>((d & 1) ? 1 : -1, (d & 2) ? 1 : -1) * 0.7071; };
                z = (S(k) * (1 - u) + S(k + 1) * u) * amp;
                break;
            }
            case Am: z = amp * (1.0 + 0.7 * (0.5 * std::sin(2 * M_PI * 700 * tt) + 0.5 * std::sin(2 * M_PI * 1700 * tt + 1))); break;
            case Spur: z = amp; break;
            case FmVoice:
                phase += 2 * M_PI * 3000 * (0.5 * std::sin(2 * M_PI * 400 * tt) + 0.5 * std::sin(2 * M_PI * 1100 * tt)) / rate;
                z = std::polar(amp, phase);
                break;
            case NoiseBurst: {
                if (std::fmod(tt, 0.24) > 0.04) break;
                for (int j = 0; j < 40; j++) {
                    const double fj = -5000 + 250.0 * j, a = 0.5 + (double)(mix(seed + j) & 255) / 255.0, ph = (double)(mix(seed * 3 + j) & 1023) / 1024 * 2 * M_PI;
                    z += std::polar(a * amp * 0.25, 2 * M_PI * fj * tt + ph);
                }
                break;
            }
            }
            const std::complex<double> o = z * std::polar(1.0, w);
            out[i] += cf32((float)o.real(), (float)o.imag());
        }
    }
};

// A simulated radio: a band with signals and complex noise (from tests/fastscan/test_hunt.cpp)
class SimSource : public sweep::SweepSource {
public:
    SimSource(std::vector<Sig> s, double rate, uint64_t seed) : sigs_(std::move(s)), rate_(rate), rng_(seed) {}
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
    std::vector<Sig> sigs_;
    double rate_, fc_ = 0;
    std::mt19937_64 rng_;
};

namespace {

constexpr double kRate = 2.56e6;      // the rate test_hunt uses
constexpr double kCentre = 443.0e6;   // band centre; every signal sits within +-1 MHz of it
constexpr int kSweeps = 2000;
constexpr double kBandSec = 1.5;      // pre-rendered band; a sweep is a window of it
constexpr double kWinSec = 0.9;       // one look: the proofs need this much (test_hunt uses 0.9 s)
constexpr double kMaxStartSec = 0.5;  // the POCSAG sync word starts at 0.48 s of the band: windows start before it
constexpr double kThresholdDb = 10;   // HuntConfig default
constexpr int kKeep = 4;              // the hunt keeps the best four candidates per look

// The mode targets and where their real carrier sits (offset from the centre). Each mode is hunted in turn on the same band.
struct ModeCase { const char* id; double realOffHz; };
const ModeCase kModes[] = {{"dmr", 87.5e3}, {"pocsag", 250e3}, {"am", -700e3}};
constexpr size_t kNumModes = sizeof(kModes) / sizeof(kModes[0]);

// The band: real signals (DMR, POCSAG, weak AM) and confusers (comb, spurs, noise bursts, TETRA, NFM)
std::vector<Sig> makeBand() {
    std::vector<Sig> v;
    auto add = [&](Sig::Kind k, double off, double amp, uint64_t seed, double baud = 1200) {
        Sig s;
        s.kind = k; s.freqHz = kCentre + off; s.amp = amp; s.seed = seed; s.baud = baud;
        v.push_back(s);
    };
    for (int i = 0; i < 12; i++) add(Sig::Spur, -600e3 + 100e3 * i, 0.5, 100 + i);   // SMPS comb: 12 lines, 100 kHz apart
    add(Sig::Spur, -850e3, 0.8, 1);
    add(Sig::Spur, 750e3, 0.8, 2);
    add(Sig::Spur, 950e3, 0.8, 3);
    add(Sig::NoiseBurst, -350e3, 1.0, 4);
    add(Sig::NoiseBurst, 650e3, 1.0, 5);
    add(Sig::Tetra, 62.5e3, 1.0, 6);      // next to DMR (confuser for the DMR hunt)
    add(Sig::FmVoice, 450e3, 1.0, 7);     // NFM voice: no hunt target, never held
    add(Sig::Pocsag, 250e3, 1.0, 8, 1200);
    add(Sig::Dmr, 87.5e3, 1.0, 9);
    add(Sig::Am, -700e3, 0.6, 10);        // weak AM voice
    return v;
}

struct ModeStats {
    int sweeps = 0, heldSweeps = 0;
    long cands = 0, falseCands = 0;
    long holds = 0, trueHolds = 0, falseHolds = 0;
    std::vector<double> latMs;            // per held sweep: look time + stage 1 and 2 compute time
};

double medianOf(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

}  // namespace

int main() {
    // pre-render the band once: a sweep is a window of it
    const size_t nBand = (size_t)(kBandSec * kRate);
    const size_t nWin = (size_t)(kWinSec * kRate);
    const size_t maxStart = (size_t)(kMaxStartSec * kRate);
    std::vector<cf32> iqBand(nBand);
    {
        SimSource src(makeBand(), kRate, 2026);
        std::string err;
        CHECK(src.retune(kCentre, err));
        CHECK(src.capture(iqBand.data(), nBand) == nBand);
    }

    ModeStats st[kNumModes];
    std::mt19937_64 rng(42);
    for (int sw = 0; sw < kSweeps; sw++) {
        const size_t start = (size_t)(rng() % maxStart);
        const cf32* win = iqBand.data() + start;
        for (size_t m = 0; m < kNumModes; m++) {
            const HuntTarget* t = huntTarget(kModes[m].id);
            CHECK(t != nullptr);
            if (!t) continue;
            ModeStats& s = st[m];
            s.sweeps++;
            const double tgtHz = kCentre + kModes[m].realOffHz;
            const auto t0 = std::chrono::steady_clock::now();

            // stage 1: candidates by power and width; snap to the raster and keep the best few, as the hunt does
            auto cands = huntLook(win, nWin, kRate, *t, t->bwHz, kThresholdDb);
            std::vector<HuntCandidate> keep;
            for (auto c : cands) {
                const double fs = std::round((kCentre + c.offHz) / t->rasterHz) * t->rasterHz;
                c.offHz = fs - kCentre;
                keep.push_back(c);
                if ((int)keep.size() >= kKeep) break;
            }
            s.cands += (long)keep.size();

            // stage 2: the mode's own proof on each candidate; a hold away from the target's carrier is a false hold
            bool held = false;
            for (const auto& c : keep) {
                const bool atTarget = std::fabs(kCentre + c.offHz - tgtHz) <= t->bwHz;
                if (!atTarget) s.falseCands++;
                const Proof pr = proveTarget(*t, win, nWin, kRate, c.offHz);
                if (!pr.ok) continue;
                s.holds++;
                if (atTarget) { s.trueHolds++; held = true; }
                else s.falseHolds++;
            }
            if (held) {
                s.heldSweeps++;
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                s.latMs.push_back(kWinSec * 1000.0 + ms);
            }
        }
    }

    for (size_t m = 0; m < kNumModes; m++) {
        const ModeStats& s = st[m];
        const double rate = s.cands ? (double)s.falseCands / (double)s.cands : 0.0;
        printf("%-7s sweeps %d  held in %d  true holds %ld  false holds %ld  lock latency median %.1f ms  candidates %ld  false-candidate rate %.3f\n",
               kModes[m].id, s.sweeps, s.heldSweeps, s.trueHolds, s.falseHolds, medianOf(s.latMs), s.cands, rate);
        CHECK(s.falseHolds == 0);      // no hold on the comb, spurs, noise bursts, TETRA, NFM or another mode
        CHECK(s.trueHolds >= 1);       // the real signal is held at least once
    }
    printf(gFail ? "scan_bench: FAILED (%d)\n" : "scan_bench: PASS\n", gFail);
    return gFail ? 1 : 0;
}
