// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hunt: the setup derived from the mode, the hop-rate model, the stage-2 proofs (POCSAG sync word at 512/1200/2400, DMR sync, AM carrier plus
// modulation) and a synthetic band with the target plus confusers (TETRA next to DMR, spurs, noise bursts, FM voice): the scanner must lock
// only on the target. The false-lock rate and the lock latency are printed.
#include "dect2/fastscan/hunt.h"
#include "dect2/fastscan/handoff.h"
#include "dect2/fastscan/preroll_feed.h"
#include "dect2/m17/m17_proto.h"
#include "dect2/fusion/fusion_proto.h"
#include "dect2/dstar/dstar_proto.h"
#include "dect2/pager/pager_proto.h"
#include "dect2/tetra/tetra_phy.h"
#include "dect2/dpmr/dpmr_proto.h"
#include "dect2/hfdl/hfdl_proto.h"
#include "dect2/vdl2/vdl2_proto.h"
#include "dect2/mesh/mesh_lora.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>

using namespace dect2;
using namespace dect2::fastscan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static uint64_t mix(uint64_t x) { x += 0x9E3779B97F4A7C15ULL; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL; x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL; return x ^ (x >> 31); }

struct Sig {
    enum Kind { Dmr, Tetra, Pocsag, Am, Spur, FmVoice, NoiseBurst, Aprs, Ais, SyncSym, AdsbPpm } kind = Spur;
    double freqHz = 0, amp = 1.2, tStart = 0, tEnd = 1e9, baud = 1200;
    uint64_t seed = 1;
    double phase = 0;   // FM integrator
    double aph = 0;     // AFSK audio phase
    std::vector<uint8_t> line;   // NRZI line level per symbol (Aprs, Ais)
    std::vector<double> symLevels;   // symbol levels (SyncSym: 4FSK +-1/+-3 or GMSK +-1)
    double devHz = 600;          // FM deviation per unit of level (SyncSym)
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
            case SyncSym: {
                const size_t k = (size_t)(tt * baud);
                if (k >= symLevels.size()) break;
                phase += 2 * M_PI * symLevels[k] * devHz / rate;
                z = std::polar(amp, phase);
                break;
            }
            case Aprs: case Ais: {
                const size_t k = (size_t)(tt * baud);
                if (k >= line.size()) break;
                if (kind == Aprs) {   // AFSK 1200 / 2200 Hz audio into a 3 kHz deviation FM
                    aph += 2 * M_PI * (line[k] ? 1200.0 : 2200.0) / rate;
                    phase += 2 * M_PI * 3000.0 * std::sin(aph) / rate;
                } else {              // GMSK-like: +-2400 Hz deviation
                    phase += 2 * M_PI * (line[k] ? 2400.0 : -2400.0) / rate;
                }
                z = std::polar(amp, phase);
                break;
            }
            case Spur: z = amp; break;
            case AdsbPpm: {   // 1090 MHz pulse position: a pulse of amp on each chip of 'line' (baud chips per second)
                const size_t k = (size_t)(tt * baud);
                if (k >= line.size() || !line[k]) break;
                z = amp;
                break;
            }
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

// A simulated radio: a band with signals and complex noise; time moves with the samples and the settle time.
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

static Sig mk(Sig::Kind k, double f, uint64_t seed, double baud = 1200) { Sig s; s.kind = k; s.freqHz = f; s.seed = seed; s.baud = baud; return s; }

// A packet signal: 'frames' HDLC flags, then 120 payload bits, NRZI coded into the line levels (a 0 bit toggles the level)
static Sig mkHdlc(Sig::Kind k, double f, uint64_t seed, double baud, int frames) {
    Sig s = mk(k, f, seed, baud);
    std::vector<int> data;
    for (int i = 0; i < frames; i++) for (int b = 0; b < 8; b++) data.push_back((0x7E >> b) & 1);
    for (int i = 0; i < 120; i++) data.push_back((int)(mix(seed * 97 + i) & 1));
    int level = 1;
    for (int bit : data) { if (bit == 0) level ^= 1; s.line.push_back((uint8_t)level); }
    return s;
}

int main() {
    const RadioProfile rtl = radioProfile("rtlsdr");

    // ---- setup logic ----
    {
        const HuntTarget* dmr = huntTarget("dmr");
        const HuntTarget* am = huntTarget("am");
        CHECK(dmr && am && !huntTarget("nope"));
        const HuntSetup a = huntSetup({118e6, 137e6}, *am, 0, rtl, 0.006);
        CHECK(a.hops == 10);                                  // 19 MHz over a 1.92 MHz usable span
        CHECK(std::fabs(a.channelHz - 25000) < 1);
        CHECK(a.dwellSec >= 0.0015 && a.dwellSec < 0.004);
        CHECK(std::fabs(a.settleSec - 0.006) < 1e-9);
        const HuntSetup b = huntSetup({440e6, 440.2e6}, *dmr, 0, rtl, 0.006);
        CHECK(b.hops == 1);                                   // a range inside one hop
        CHECK(std::fabs(b.confirmSec - 0.12) < 1e-9);
        const HuntSetup c = huntSetup({440e6, 450e6}, *dmr, 25000, rtl, 0.006);
        CHECK(std::fabs(c.channelHz - 25000) < 1);            // the user's wider bandwidth sets the channel
        const HuntSetup hf = huntSetup({440e6, 450e6}, *dmr, 0, radioProfile("hackrf"), -1);
        CHECK(hf.hops < b.hops + 5 && hf.sweepSec < c.sweepSec);
        // bench: the hop rate of the fast path against normal streaming
        for (const auto& r : radioProfiles()) {
            const double fast = fastHopSec(r, r.nativeSweep ? r.nativeRetuneSec : 0.006, 16384, 0.0015);
            const double slow = fastHopSec(r, 0.006, 262144, 0.0015);
            printf("hop bench %-34s fast path %6.1f hops/s (%.1f ms), 256 KiB blocks %6.1f hops/s\n", r.name.c_str(), 1 / fast, fast * 1e3, 1 / slow);
        }
        CHECK(1 / fastHopSec(rtl, 0.006, 16384, 0.0015) > 80);
        CHECK(1 / fastHopSec(rtl, 0.006, 262144, 0.0015) < 20);
        const HuntSetup rt = huntSetup({118e6, 137e6}, *am, 0, rtl, 0.006);
        printf("RTL-SDR airband sweep %d hops %.0f ms\n", rt.hops, rt.sweepSec * 1e3);
        CHECK(rt.sweepSec < 0.100);
    }

    const double R = 2.56e6;
    // ---- proofs on their own ----
    {
        int pocOk = 0;
        for (double baud : {512.0, 1200.0, 2400.0}) {
            std::vector<Sig> v = {mk(Sig::Pocsag, 2000, 5, baud)};
            SimSource s(v, R, 11);
            std::vector<cf32> x((size_t)((baud < 600 ? 1.5 : 0.9) * R));   // 512 baud: the preamble alone is 1.1 s
            std::string e0; s.retune(0, e0);
            s.capture(x.data(), x.size());
            const Proof p = proveTarget(*huntTarget("pocsag"), x.data(), x.size(), R, 2000);
            printf("pocsag %4.0f baud: %s\n", baud, p.what.c_str());
            if (p.ok) pocOk++;
        }
        CHECK(pocOk == 3);
        // nothing but a DMR signal: no POCSAG sync; nothing but POCSAG: no DMR sync
        std::vector<Sig> v = {mk(Sig::Dmr, 0, 3)};
        SimSource s(v, R, 12);
        std::vector<cf32> x((size_t)(0.9 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        CHECK(!proveTarget(*huntTarget("pocsag"), x.data(), x.size(), R, 0).ok);
        CHECK(proveTarget(*huntTarget("dmr"), x.data(), (size_t)(0.12 * R), R, 0).ok);
    }

    // ---- APRS (AFSK) and AIS (GMSK): HuntAprsProof, HuntAisProof, HuntNoiseNoProof ----
    {
        std::vector<Sig> v = {mkHdlc(Sig::Aprs, 2000, 7, 1200, 24)};
        SimSource s(v, R, 31);
        std::vector<cf32> x((size_t)(0.6 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("aprs"), x.data(), x.size(), R, 2000);
        printf("aprs: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        std::vector<Sig> v = {mkHdlc(Sig::Ais, 2000, 8, 9600, 24)};
        SimSource s(v, R, 32);
        std::vector<cf32> x((size_t)(0.6 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("ais"), x.data(), x.size(), R, 2000);
        printf("ais: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        int falseProof = 0, trials = 8;
        for (int i = 0; i < trials; i++) {
            std::vector<Sig> v = i % 2 ? std::vector<Sig>{mk(Sig::Dmr, 0, 50 + i)} : std::vector<Sig>{};   // noise, or DMR alone
            SimSource s(v, R, 60 + i);
            std::vector<cf32> x((size_t)(0.4 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            if (proveTarget(*huntTarget("aprs"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("ais"), x.data(), x.size(), R, 0).ok) falseProof++;
        }
        printf("noise and DMR taken for APRS/AIS: false proofs %d of %d\n", falseProof, trials * 2);
        CHECK(falseProof == 0);
    }
    // ---- M17 (4FSK), YSF (C4FM) and D-STAR (GMSK): HuntM17Proof, HuntYsfProof, HuntDstarProof, HuntSyncNoiseNoProof ----
    // a symbol stream with the mode's sync word at every frame period, random symbols between
    auto framed = [](const std::vector<double>& pat, size_t period, size_t nSym, uint64_t seed, const std::vector<double>& alpha) {
        std::vector<double> s(nSym);
        for (size_t i = 0; i < nSym; i++) s[i] = alpha[mix(seed * 131 + i) % alpha.size()];
        for (size_t f = 0; f + pat.size() <= nSym; f += period) for (size_t j = 0; j < pat.size(); j++) s[f + j] = pat[j];
        return s;
    };
    int8_t m17p[8], ysfp[fusion::kSyncDibits];
    m17::syncSymbols(m17::kSyncLsf, m17p);
    fusion::syncLevels(ysfp);
    std::vector<double> m17Pat(m17p, m17p + 8), ysfPat(ysfp, ysfp + fusion::kSyncDibits), dstarPat;
    for (int i = 0; i < 24; i++) dstarPat.push_back(dstar::kDataSync[i] ? 1 : -1);
    const std::vector<double> alpha4 = {-3, -1, 1, 3}, alpha2 = {-1, 1};
    {
        Sig g = mk(Sig::SyncSym, 2000, 41, 4800);
        g.symLevels = framed(m17Pat, 192, (size_t)(0.6 * 4800), 41, alpha4);
        g.devHz = 600;
        SimSource s({g}, R, 41);
        std::vector<cf32> x((size_t)(0.4 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("m17"), x.data(), x.size(), R, 2000);
        printf("m17: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        Sig g = mk(Sig::SyncSym, 2000, 42, 4800);
        g.symLevels = framed(ysfPat, 480, (size_t)(0.6 * 4800), 42, alpha4);
        g.devHz = 600;
        SimSource s({g}, R, 42);
        std::vector<cf32> x((size_t)(0.4 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("ysf"), x.data(), x.size(), R, 2000);
        printf("ysf: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        Sig g = mk(Sig::SyncSym, 2000, 43, 4800);
        g.symLevels = framed(dstarPat, 2016, (size_t)(1.0 * 4800), 43, alpha2);   // one data sync every 420 ms
        g.devHz = 1200;
        SimSource s({g}, R, 43);
        std::vector<cf32> x((size_t)(0.5 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("dstar"), x.data(), x.size(), R, 2000);
        printf("dstar: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        int falseProof = 0, trials = 6;
        for (int i = 0; i < trials; i++) {
            SimSource s({}, R, 70 + i);   // noise only
            std::vector<cf32> x((size_t)(0.5 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            if (proveTarget(*huntTarget("m17"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("ysf"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("dstar"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("flex"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("tetra"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("dpmr"), x.data(), x.size(), R, 0).ok) falseProof++;
        }
        printf("noise taken for M17/YSF/D-STAR/FLEX/TETRA/dPMR: false proofs %d of %d\n", falseProof, trials * 6);
        CHECK(falseProof == 0);
    }

    // ---- FLEX (4FSK sync marker), TETRA (pi/4-DQPSK training sequence 1) and dPMR (frame sync 1): HuntFlexProof, HuntTetraProof,
    // HuntTetraNotDmr, HuntDpmrProof ----
    {
        std::vector<double> flexPat, tetraPat, dpmrPat;
        for (int i = 0; i < 16; i++) {
            const int d = (int)((pager::kFlexMarker >> (30 - 2 * i)) & 3);   // dibit, first sent is the top one
            flexPat.push_back(d == 1 ? 3 : d == 0 ? 1 : d == 2 ? -1 : -3);
        }
        uint64_t tb = 0;
        for (int i = 0; i < 22; i++) tb = (tb << 1) | tetra::kTrainN[i];
        for (int i = 0; i < 11; i++) {
            const int d = (int)((tb >> (2 * (10 - i))) & 3);
            tetraPat.push_back(d == 1 ? 3 : d == 0 ? 1 : d == 2 ? -1 : -3);
        }
        for (int i = 0; i < dpmr::kFsLong; i++) dpmrPat.push_back(dpmr::kFs1[i]);
        const std::vector<double> alpha4 = {-3, -1, 1, 3};
        {
            Sig g = mk(Sig::SyncSym, 2000, 51, 1600);
            g.symLevels = framed(flexPat, 1000, (size_t)(0.6 * 1600), 51, alpha4);
            g.devHz = 800;
            SimSource s({g}, R, 51);
            std::vector<cf32> x((size_t)(0.6 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            const Proof p = proveTarget(*huntTarget("flex"), x.data(), x.size(), R, 2000);
            printf("flex: %s\n", p.what.c_str());
            CHECK(p.ok);
        }
        {
            Sig g = mk(Sig::SyncSym, 2000, 52, 18000);
            g.symLevels = framed(tetraPat, 255, (size_t)(0.3 * 18000), 52, alpha4);
            g.devHz = 2250;   // one level is pi/4 per symbol at 18 ksym/s
            SimSource s({g}, R, 52);
            std::vector<cf32> x((size_t)(0.3 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            const Proof p = proveTarget(*huntTarget("tetra"), x.data(), x.size(), R, 2000);
            printf("tetra: %s\n", p.what.c_str());
            CHECK(p.ok);
        }
        {   // a DMR carrier (4800 symbol/s, its own sync) must not lock the TETRA hunt
            Sig g = mk(Sig::Dmr, 2000, 53, 4800);
            SimSource s({g}, R, 53);
            std::vector<cf32> x((size_t)(0.5 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            const Proof p = proveTarget(*huntTarget("tetra"), x.data(), x.size(), R, 2000);
            printf("tetra on dmr: %s\n", p.what.c_str());
            CHECK(!p.ok);
        }
        {
            Sig g = mk(Sig::SyncSym, 2000, 54, 2400);
            g.symLevels = framed(dpmrPat, 192, (size_t)(0.6 * 2400), 54, alpha4);
            g.devHz = 800;
            SimSource s({g}, R, 54);
            std::vector<cf32> x((size_t)(0.6 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            const Proof p = proveTarget(*huntTarget("dpmr"), x.data(), x.size(), R, 2000);
            printf("dpmr: %s\n", p.what.c_str());
            CHECK(p.ok);
        }
    }

    // ---- Bluetooth LE (advertising access address, GFSK 1 Mbit/s) and ADS-B (1090 MHz preamble): HuntBleProof, HuntAdsbProof,
    // HuntBleAdsbNoiseNoProof ----
    unsigned aaPat[32];
    {
        int j = 0;
        for (unsigned byte : {0xD6u, 0xBEu, 0x89u, 0x8Eu}) for (int b = 0; b < 8; b++) aaPat[j++] = ((byte >> b) & 1) ? 1 : 0;
    }
    {
        Sig g = mk(Sig::SyncSym, 2000, 61, 1000000);
        g.symLevels.resize(20000);
        for (size_t i = 0; i < g.symLevels.size(); i++) g.symLevels[i] = (mix(61 * 131 + i) & 1) ? 1.0 : -1.0;
        for (size_t p0 : {2000u, 12000u}) for (size_t j = 0; j < 32; j++) g.symLevels[p0 + j] = aaPat[j] ? 1.0 : -1.0;
        g.devHz = 250e3;   // GFSK: +-250 kHz at 1 Mbit/s
        SimSource s({g}, R, 61);
        std::vector<cf32> x((size_t)(0.03 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("ble"), x.data(), x.size(), R, 2000);
        printf("ble: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    // a 240-chip message (preamble, then 112 PPM bits: a 1 is pulse-then-gap, a 0 gap-then-pulse) at each start, 2 Msps chips
    auto adsbLine = [](size_t total, std::vector<size_t> starts, uint64_t seed) {
        static const int pre[16] = {1, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0};
        std::vector<uint8_t> l(total, 0);
        for (size_t st : starts) {
            size_t c = st;
            for (int i = 0; i < 16; i++) l[c++] = (uint8_t)pre[i];
            for (int b = 0; b < 112; b++) { const int bit = (int)(mix(seed * 977 + st + b) & 1); l[c++] = (uint8_t)bit; l[c++] = (uint8_t)!bit; }
        }
        return l;
    };
    {
        Sig g = mk(Sig::AdsbPpm, 2000, 62, 2000000);
        g.amp = 5.0;
        g.line = adsbLine(40000, {5000, 20000}, 62);   // two messages: the two-hit proof
        SimSource s({g}, R, 62);
        std::vector<cf32> x((size_t)(0.02 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("adsb"), x.data(), x.size(), R, 2000);
        printf("adsb: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        Sig g = mk(Sig::AdsbPpm, 2000, 63, 2000000);
        g.amp = 10.0;
        g.line = adsbLine(40000, {5000}, 63);   // one strong message: the single-hit proof
        SimSource s({g}, R, 63);
        std::vector<cf32> x((size_t)(0.02 * R));
        std::string e; s.retune(0, e); s.capture(x.data(), x.size());
        const Proof p = proveTarget(*huntTarget("adsb"), x.data(), x.size(), R, 2000);
        printf("adsb strong: %s\n", p.what.c_str());
        CHECK(p.ok);
    }
    {
        int falseProof = 0, trials = 8;
        for (int i = 0; i < trials; i++) {
            SimSource s({}, R, 80 + i);   // noise only
            std::vector<cf32> x((size_t)(0.1 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            if (proveTarget(*huntTarget("ble"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("adsb"), x.data(), x.size(), R, 0).ok) falseProof++;
        }
        printf("noise taken for BLE/ADS-B: false proofs %d of %d\n", falseProof, trials * 2);
        CHECK(falseProof == 0);
    }

    // ---- TETRA taken for DMR: the proof must not pass ----
    {
        int falseProof = 0, trials = 40;
        for (int i = 0; i < trials; i++) {
            std::vector<Sig> v = {mk(Sig::Tetra, 500.0 * (i % 7) - 1500, 100 + i)};
            SimSource s(v, R, 200 + i);
            s.t_ = 0.013 * i;
            std::vector<cf32> x((size_t)(0.12 * R));
            std::string e; s.retune(0, e); s.capture(x.data(), x.size());
            if (proveTarget(*huntTarget("dmr"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("p25"), x.data(), x.size(), R, 0).ok) falseProof++;
            if (proveTarget(*huntTarget("nxdn"), x.data(), x.size(), R, 0).ok) falseProof++;
        }
        printf("TETRA taken for DMR/P25/NXDN: false proofs %d of %d trials\n", falseProof, trials * 3);
        CHECK(falseProof == 0);
    }

    // ---- a synthetic band: the target plus confusers ----
    struct Scn { const char* target; Sig::Kind kind; double freq, baud; double lo, hi; };
    const Scn scn[] = {
        {"dmr", Sig::Dmr, 443.0875e6, 0, 440e6, 444e6},
        {"pocsag", Sig::Pocsag, 443.2e6, 1200, 440e6, 444e6},
        {"am", Sig::Am, 123.45e6, 0, 118e6, 126e6},
    };
    for (const Scn& sc : scn) {
        const int trials = 12;
        int wrong = 0, missed = 0, locked = 0;
        double latSum = 0, latMax = 0;
        long falseCand = 0, cand = 0;
        for (int tr = 0; tr < trials; tr++) {
            const bool targetPresent = tr % 4 != 3;   // one trial in four has only confusers: any lock is false
            const double base = sc.lo;
            std::vector<Sig> v;
            const bool air = std::string(sc.target) == "am";
            v.push_back(mk(Sig::Tetra, base + 0.5125e6, 40 + tr));
            v.back().freqHz = air ? base + 0.50e6 : base + 0.5125e6;
            v.push_back(mk(Sig::Spur, base + 0.9e6, 1)); v.back().amp = 0.8;
            v.push_back(mk(Sig::Spur, base + 1.2125e6 + 12500 * (tr % 3), 2)); v.back().amp = 0.9;
            v.push_back(mk(Sig::NoiseBurst, base + 1.5e6, 3 + tr)); v.back().tStart = 0.002 * tr;
            v.push_back(mk(Sig::FmVoice, base + 1.7e6, 4 + tr)); v.back().amp = 1.0;
            v.push_back(mk(Sig::FmVoice, base + 2.2e6, 14 + tr)); v.back().amp = 1.0;
            // confusers of the other digital modes
            if (std::string(sc.target) == "dmr") v.push_back(mk(Sig::Pocsag, base + 3.2e6, 8 + tr, 1200));
            if (std::string(sc.target) == "pocsag") v.push_back(mk(Sig::Dmr, base + 3.0875e6, 9 + tr));
            if (air) v.push_back(mk(Sig::Pocsag, base + 3.0e6, 9 + tr));
            if (targetPresent) {
                Sig t = mk(sc.kind, sc.freq + 12500 * (tr % 5) * (air ? 2 : 1) - (air ? 0 : 0), 77 + tr, sc.baud);
                t.tStart = 0.011 * tr;
                v.push_back(t);
            }
            const double want = targetPresent ? v.back().freqHz : 0;
            SimSource src(v, R, 1000 + tr);
            HuntConfig cfg;
            cfg.range = {sc.lo, sc.hi};
            cfg.target = sc.target;
            cfg.settleSec = 0.006;
            cfg.maxSec = 4.0;
            Hunter h(cfg, rtl);
            HuntLock lk;
            std::string err;
            const bool got = h.run(src, nullptr, lk, err);
            falseCand += h.stats().falseCandidates;
            cand += h.stats().candidates;
            if (got) {
                locked++;
                if (!targetPresent || std::fabs(lk.freqHz - want) > 7000) { wrong++; printf("  wrong lock tr=%d at %.4f MHz, target %.4f\n", tr, lk.freqHz / 1e6, want / 1e6); }
                else { latSum += h.stats().lockLatencySec; latMax = std::max(latMax, h.stats().lockLatencySec); }
                CHECK(!lk.preroll.empty());
            } else if (targetPresent) missed++;
        }
        const int withTarget = trials - trials / 4;
        printf("hunt %-6s trials %d: false locks %d (%.1f%%), missed %d, mean lock latency %.0f ms (max %.0f ms), candidates %ld, rejected %ld\n",
               sc.target, trials, wrong, 100.0 * wrong / trials, missed, locked > wrong ? 1e3 * latSum / (locked - wrong) : 0.0, latMax * 1e3, cand, falseCand);
        CHECK(wrong == 0);
        CHECK(missed == 0);
        CHECK(locked == withTarget);
    }
    // ---- end to end, airband 118-137: sweep -> proof -> park (pre-roll first) -> listen -> carrier drops -> hang -> back to the sweep ----
    {
        std::vector<Sig> v;
        v.push_back(mk(Sig::Spur, 119.3e6, 1)); v.back().amp = 0.8;
        v.push_back(mk(Sig::FmVoice, 127.5e6, 4)); v.back().amp = 1.0;
        v.push_back(mk(Sig::Am, 131.725e6, 77));
        SimSource src(v, R, 4242);
        HuntConfig cfg;
        cfg.range = {118e6, 137e6};
        cfg.target = "am";
        cfg.settleSec = 0.006;
        cfg.maxSec = 4.0;
        Hunter h(cfg, rtl);
        HuntLock lk;
        std::string err;
        const bool got = h.run(src, nullptr, lk, err);
        CHECK(got);
        CHECK(got && std::fabs(lk.freqHz - 131.725e6) < 7000);
        CHECK(got && !lk.preroll.empty());
        printf("airband e2e: locked %.4f MHz after %.0f ms, pre-roll %.0f ms\n", lk.freqHz / 1e6, h.stats().lockLatencySec * 1e3, 1e3 * (double)lk.preroll.size() / R);
        if (got) {
            const auto pre = prerollForDecoder(lk.preroll, lk.rateHz, lk.offHz, 240e3);
            CHECK(!pre.empty());
            Handoff ho;   // default hang 1.5 s
            CHECK(ho.hangSec == 1.5);
            ho.start();
            double t = 0;
            ho.candidate(t, lk.freqHz, 0.1);
            CHECK(ho.proof(t, "am", pre) == Handoff::Park);
            CHECK(ho.state() == Handoff::Parked && ho.takePreroll().size() == pre.size());
            for (; t < 2.0; t += 0.05) CHECK(ho.tick(t, true) == Handoff::None);          // listening while the carrier is there
            const double drop = t;
            for (; t < drop + 1.0; t += 0.05) CHECK(ho.tick(t, false) == Handoff::None);  // hang: nothing happens, no retune
            CHECK(ho.state() == Handoff::Hang);
            CHECK(ho.tick(t, true) == Handoff::None && ho.state() == Handoff::Parked);   // the reply on the same frequency is still heard
            const double drop2 = t;
            Handoff::Act act = Handoff::None;
            for (; t < drop2 + 3.0 && act == Handoff::None; t += 0.05) act = ho.tick(t, false);
            CHECK(act == Handoff::Resume && ho.state() == Handoff::Sweeping);
            CHECK(t - drop2 >= 1.5 && t - drop2 < 1.65);   // back to the sweep right after the hang
        }
    }

    // the headline line for the gate
    {
        const int trials = 12;
        int wrong = 0;
        for (int tr = 0; tr < trials; tr++) {
            std::vector<Sig> v = {mk(Sig::Tetra, 440.5125e6, 500 + tr), mk(Sig::Tetra, 441.4375e6, 600 + tr), mk(Sig::Spur, 441.0e6, 9)};
            SimSource src(v, R, 3000 + tr);
            HuntConfig cfg;
            cfg.range = {440e6, 442e6};
            cfg.target = "dmr";
            cfg.settleSec = 0.006;
            cfg.maxSec = 2.0;
            Hunter h(cfg, rtl);
            HuntLock lk;
            std::string err;
            if (h.run(src, nullptr, lk, err)) wrong++;
        }
        printf("TETRA-as-DMR false locks: %d of %d scans (0 expected)\n", wrong, trials);
        CHECK(wrong == 0);
    }
    printf(gFail ? "hunt: %d FAILED\n" : "hunt: all passed\n", gFail);
    // ---- ACARS (VHF AM with 2400 bit/s MSK audio: SYN SYN SOH), VDL2 (D8PSK training sequences), HFDL (the 127-symbol A sequence at
    // 1440 Hz above the dial): HuntAcarsProof, HuntVdl2Proof, HuntHfdlProof, each with a noise-only capture that must not prove ----
    {
        const double RA = 2e6, bps = 2400.0;
        std::vector<int> bits;
        for (unsigned byte : {0x16u, 0x16u, 0x01u}) for (int b = 0; b < 8; b++) bits.push_back((byte >> b) & 1);
        for (int i = 0; i < 40; i++) bits.push_back((int)(mix(71 * 977 + i) & 1));
        const size_t spb = (size_t)std::lround(RA / bps);
        std::vector<cf32> x(bits.size() * spb);
        double ph = 0;
        int prev = 0;
        for (size_t bi = 0; bi < bits.size(); bi++) {
            const double f = bits[bi] == prev ? 2400.0 : 1200.0;   // MSK: 2400 Hz when the bit repeats, 1200 Hz when it changes
            prev = bits[bi];
            for (size_t j = 0; j < spb; j++) { ph += 2 * M_PI * f / RA; x[bi * spb + j] = cf32((float)(1.0 + 0.5 * std::sin(ph)), 0.f); }
        }
        const Proof p = proveTarget(*huntTarget("acars"), x.data(), x.size(), RA, 0);
        printf("acars: %s\n", p.what.c_str());
        CHECK(p.ok);
        std::mt19937 rng(71);
        std::normal_distribution<float> nd(0.f, 1.f);
        std::vector<cf32> nz(x.size());
        for (auto& v : nz) v = cf32(nd(rng), nd(rng));
        CHECK(!proveTarget(*huntTarget("acars"), nz.data(), nz.size(), RA, 0).ok);
    }
    {
        const double RA = 2e6, symR = 10500.0;
        const int nSym = 400;
        std::vector<double> phs(nSym);
        for (int i = 0; i < nSym; i++) phs[(size_t)i] = (double)(mix(83 * 997 + i) & 7) * M_PI / 4;
        for (int st : {20, 220}) for (int q = 0; q < 16; q++) phs[(size_t)(st + q)] = dect2::kVdl2PreamblePhase[q] * M_PI / 4;
        std::vector<cf32> x((size_t)(nSym / symR * RA));
        for (size_t i = 0; i < x.size(); i++) {
            const size_t s = (size_t)(i * symR / RA);
            x[i] = s < (size_t)nSym ? cf32((float)std::cos(phs[s]), (float)std::sin(phs[s])) : cf32(0.f, 0.f);
        }
        const Proof p = proveTarget(*huntTarget("vdl2"), x.data(), x.size(), RA, 0);
        printf("vdl2: %s\n", p.what.c_str());
        CHECK(p.ok);
        std::mt19937 rng(83);
        std::normal_distribution<float> nd(0.f, 1.f);
        std::vector<cf32> nz(x.size());
        for (auto& v : nz) v = cf32(nd(rng), nd(rng));
        CHECK(!proveTarget(*huntTarget("vdl2"), nz.data(), nz.size(), RA, 0).ok);
    }
    {
        const double RA = 2e6, carrier = dect2::kHfdlCarrierHz, baud = dect2::kHfdlBaud;
        const auto& ref = dect2::hfdlPreambleRef(0);
        // the proof needs 8 symbols of capture after the 127-symbol A sequence (proveHfdl), so the capture carries 16 symbols of silence
        const size_t n = (size_t)((127 + 16) / baud * RA);
        std::vector<cf32> x(n);
        for (size_t i = 0; i < n; i++) {
            const double t = (double)i / RA;
            const size_t q = (size_t)(t * baud);
            const double v = q < 127 ? ref[q] : 0.0;
            x[i] = cf32((float)(v * std::cos(2 * M_PI * carrier * t)), (float)(v * std::sin(2 * M_PI * carrier * t)));
        }
        const Proof p = proveTarget(*huntTarget("hfdl"), x.data(), x.size(), RA, 0);
        printf("hfdl: %s\n", p.what.c_str());
        CHECK(p.ok);
        std::mt19937 rng(91);
        std::normal_distribution<float> nd(0.f, 1.f);
        std::vector<cf32> nz(x.size());
        for (auto& v : nz) v = cf32(nd(rng), nd(rng));
        CHECK(!proveTarget(*huntTarget("hfdl"), nz.data(), nz.size(), RA, 0).ok);
    }

    // ---- LoRa (SF9 at 125 kHz) and Meshtastic (SF11 at 250 kHz, sync 0x2B after 16 preamble up-chirps): HuntLoraProof, HuntMeshtasticProof.
    // Frames are built with the same chirp model as the proof (wrapped up-chirps, symbol m starts at -BW/2 + m BW / 2^SF); noise must not prove ----
    {
        const double R = 2e6;
        auto chirpSymbols = [&](int sf, double bw, const std::vector<int>& syms) {
            std::vector<cf32> x;
            const double M = std::ldexp(1.0, sf), T = M / bw;
            const size_t L = (size_t)std::lround(M * R / bw);
            double ph = 0;
            for (int m : syms)
                for (size_t k = 0; k < L; k++) {
                    double f = -bw / 2 + m * bw / M + (bw / T) * ((double)k / R);
                    f = std::fmod(f + bw / 2, bw); if (f < 0) f += bw;
                    x.push_back(cf32((float)std::cos(ph), (float)std::sin(ph)));
                    ph += 2 * M_PI * (f - bw / 2) / R;
                }
            return x;
        };
        std::mt19937 rng(97);
        std::normal_distribution<float> nd(0.f, 1.f);
        auto noiseLike = [&](const std::vector<cf32>& ref) {
            std::vector<cf32> nz(ref.size());
            for (auto& v : nz) v = cf32(nd(rng), nd(rng));
            return nz;
        };
        // SF9 at 125 kHz: eight up-chirps, then data symbols
        std::vector<int> loraSyms(8, 0);
        for (int i = 0; i < 12; i++) loraSyms.push_back((int)(mix(5 * 131 + i) % 512));
        const auto lx = chirpSymbols(9, 125e3, loraSyms);
        const Proof lp = proveTarget(*huntTarget("lora"), lx.data(), lx.size(), R, 0);
        printf("lora: %s\n", lp.what.c_str());
        CHECK(lp.ok);
        CHECK(!proveTarget(*huntTarget("lora"), noiseLike(lx).data(), lx.size(), R, 0).ok);

        // Meshtastic: sixteen up-chirps, the two sync symbols of 0x2B (lora::syncSymbol), then data
        std::vector<int> mesh(16, 0);
        mesh.push_back(lora::syncSymbol(0x2B, 0, 11));
        mesh.push_back(lora::syncSymbol(0x2B, 1, 11));
        for (int i = 0; i < 8; i++) mesh.push_back((int)(mix(7 * 211 + i) % 2048));
        const auto mx = chirpSymbols(11, 250e3, mesh);
        const Proof mp = proveTarget(*huntTarget("meshtastic"), mx.data(), mx.size(), R, 0);
        printf("meshtastic: %s\n", mp.what.c_str());
        CHECK(mp.ok);
        CHECK(!proveTarget(*huntTarget("meshtastic"), noiseLike(mx).data(), mx.size(), R, 0).ok);
    }
    return gFail ? 1 : 0;
}
