// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TBS Crossfire identification (identification only, no frame is decoded: the frame format is not public). The test signal below is built ONLY from the
// public facts in docs/crossfire.md (150 Hz mode: 2-FSK, shift 42.48 kHz, 85.1 kBd, one hop per 6.666 ms on a 260 kHz grid, 50 uplink + 50 downlink or 100
// shared channels, downlink within 2.6 ms of the uplink). It is NOT a recording and NOT the real frame: the payload is random filler and the preamble,
// sync word and Gaussian filter are assumptions, so a pass proves the identifier works on that description, not on real Crossfire hardware.
//   1. loopback on both bands, shared (race) and paired channel plans, the 112 kHz CE grid
//   2. impairments: carrier offset incl. the 15 kHz difference between units, off-centre capture, clock error, noise sweep (threshold reported)
//   3. never named: other RC link generators (FrSky D8 / D16, FlySky, S-FHSS, SiK), a fixed periodic FSK transmitter, a 9 ms hopper, a hopper off the
//      grid, a 500 kHz LoRa hopper at 150 Hz, noise
// Long sweeps run with ONAIR_TEST_LONG=1.
#include "dect2/rclink/rc_crossfire.h"
#include "dect2/rclink/rc_proto.h"
#include "dect2/rclink/rc_rx.h"
#include "rc_test_gen.h"
#include "../common/impair.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
using namespace dect2;
using namespace dect2::rclink;
using namespace rctest;
#include "../common/test_util.h"

namespace {
struct Plan {
    double f0 = 902.165e6, grid = 260e3;   // first channel, spacing
    int chans = 50;                        // uplink channels (the downlink is chans higher, unless shared)
    bool shared = false;
};
struct Sig {
    Plan plan;
    double seconds = 0.7, periodSec = 1.0 / 150.0, cfo = 0, upMs = 2.7, downMs = 1.8;
    bool hop = true;                       // false: one fixed channel
    bool lora = false;                     // 500 kHz LoRa chirps instead of FSK
    bool randomTimes = false;              // burst times drawn at random instead of the 6.67 ms lattice (a random hopper)
    float amp = 0.4f;
    double rateBd = 85.1e3, devHz = 42.48e3, spacing = 0;   // spacing != 0: override the channel grid (hopper off the grid)
    unsigned seed = 5;
};

// bursts rendered only when they fall inside the capture
void render(std::vector<cf32>& x, double fs, double centre, const Sig& s, float amp) {
    std::mt19937 rng(s.seed);
    const int total = s.plan.shared ? s.plan.chans : 2 * s.plan.chans;
    for (int k = 0; (0.01 + k * s.periodSec) < s.seconds - 0.01; k++) {
        const int up = s.hop ? (int)(rng() % (unsigned)s.plan.chans) : 3;
        const int down = s.plan.shared ? up : up + s.plan.chans;
        (void)total;
        const double t0 = s.randomTimes ? 0.01 + (rng() % 1000000) * 1e-6 * (s.seconds - 0.04) : 0.01 + k * s.periodSec;
        const double t1 = t0 + s.upMs * 1e-3 + 1.0e-3;
        for (int dir = 0; dir < 2; dir++) {
            const int c = dir ? down : up;
            const double f = (s.spacing > 0 ? s.plan.f0 + (rng() % 100000) * s.spacing / 100000.0 * s.plan.chans : s.plan.f0 + c * s.plan.grid) + s.cfo;
            const double off = f - centre;
            if (std::fabs(off) > 3.2e6) continue;
            const double t = dir ? t1 : t0;
            const size_t start = (size_t)(t * fs);
            if (s.lora) {
                lora::Params p; p.sf = 6; p.bwHz = 500e3; p.cr = 5; p.preamble = 6; p.syncWord = 0x12; p.ldro = false; p.crc = false;
                addLora(x, fs, p, std::vector<uint8_t>(8, (uint8_t)(0x40 + k)), t, off, amp);
                continue;
            }
            const int bytes = (int)((dir ? s.downMs : s.upMs) * 1e-3 * s.rateBd / 8);
            std::vector<uint8_t> air(bytes);
            for (auto& b : air) b = (uint8_t)rng();
            air[0] = 0xAA; air[1] = 0xAA; air[2] = 0xAA;
            addGfsk(x, start, toBits(air), s.rateBd, s.devHz, fs, off, amp);
        }
    }
}

RcTelemetry run(RcLinkReceiver& rx, std::vector<cf32>& x, double fs, double centre) {
    rx.configure(fs);
    if (centre > 0) rx.setCenterHz(centre);
    const size_t step = 8192;
    for (size_t i = 0; i < x.size(); i += step) rx.feed(x.data() + i, std::min(step, x.size() - i));
    rx.flush();
    RcTelemetry t;
    rx.telemetry(t, ~0ull);
    return t;
}
int cfFrames(const RcTelemetry& t) { int n = 0; for (const auto& f : t.frames) if (f.proto == Crossfire) n++; return n; }

// returns the number of Crossfire identifications
int trial(const Sig& s, double fs, double centre, double sigma, double ppm = 0, std::string* detail = nullptr, bool knownCentre = true) {
    std::vector<cf32> x((size_t)(s.seconds * fs), cf32(0, 0));
    render(x, fs, centre, s, s.amp);
    if (ppm != 0) x = impair::clock(x, ppm);
    addNoise(x, sigma, 3);
    RcLinkReceiver rx;
    rx.setProtocols(Crossfire);
    const RcTelemetry t = run(rx, x, fs, knownCentre ? centre : 0);
    if (detail) for (const auto& f : t.frames) if (f.proto == Crossfire) { *detail = f.detail; break; }
    return cfFrames(t);
}
} // namespace

int main() {
    const bool longRun = getenv("ONAIR_TEST_LONG") != nullptr;
    const double fs = 8e6;
    // ---- 0. the tracker on exact burst lists
    {
        CrossfireTracker tr;
        std::mt19937 g(1);
        for (int k = 0; k < 60; k++) {
            XfBurst b;
            b.t = 0.01 + k * (1.0 / 150.0) * 1.0001;
            b.freqHz = 915e6 + (int)(g() % 20) * 260e3 + 15e3;
            b.durSec = 2.5e-3; b.bwHz = 170e3; b.devHz = 40e3; b.snrDb = 20;
            tr.add(b);
        }
        const XfLink l = tr.evaluate();
        CHECK(l.ok && std::fabs(l.rateHz - 150.0 / 1.0001) < 0.2 && l.channels >= 4, "tracker: ok %d rate %.3f channels %d", (int)l.ok, l.rateHz, l.channels);
        XfBurst bad; bad.bwHz = 500e3; bad.durSec = 2e-3; bad.devHz = 40e3;
        CHECK(!CrossfireTracker::plausible(bad), "a 500 kHz wide burst is accepted");
    }
    // ---- 1. loopback
    struct Case { const char* name; Sig s; double centre; int band; };
    std::vector<Case> cases;
    { Sig s; cases.push_back({"915 paired (50 up + 50 down)", s, 915.035e6, 915}); }
    { Sig s; s.plan.shared = true; s.plan.chans = 100; cases.push_back({"915 race (100 shared)", s, 915.035e6, 915}); }
    { Sig s; s.plan.f0 = 860.165e6; cases.push_back({"868 paired", s, 873.035e6, 868}); }
    { Sig s; s.plan.f0 = 863.093e6; s.plan.grid = 112e3; s.plan.shared = true; cases.push_back({"868 CE (112 kHz grid, 50 shared)", s, 865.8e6, 868}); }
    { Sig s; s.plan.f0 = 915.165e6; s.plan.shared = true; cases.push_back({"915 AU (915.165 - 927.905, 50 shared)", s, 921.5e6, 915}); }
    for (const Case& c : cases) {
        std::string d;
        const int n = trial(c.s, fs, c.centre, 0.01, 0, &d);
        printf("  %s: %d identification(s): %s\n", c.name, n, d.c_str());
        CHECK(n >= 1, "%s: not identified", c.name);
    }
    {   // the band and the rate are read right
        std::string d;
        trial(cases[0].s, fs, cases[0].centre, 0.01, 0, &d);
        CHECK(d.find("TBS Crossfire, 150 Hz") == 0, "detail: %s", d.c_str());
        std::vector<cf32> x((size_t)(0.7 * fs), cf32(0, 0));
        render(x, fs, 915.035e6, cases[0].s, 0.4f);
        addNoise(x, 0.01, 3);
        RcLinkReceiver rx; rx.setProtocols(Crossfire);
        const RcTelemetry t = run(rx, x, fs, 915.035e6);
        bool ok = false;
        for (const auto& dv : t.devices) if (dv.proto == Crossfire && dv.id == "915 MHz") ok = true;
        CHECK(ok, "915 MHz link not listed");
    }
    // ---- 2. impairments
    struct Imp { double cfo, centreShift, ppm, sigma; };
    std::vector<Imp> imps = {{15e3, 0, 0, 0.01}, {-15e3, 2.0e6, 100, 0.02}, {30e3, -2.5e6, -100, 0.02}, {0, 0, 0, 0.03}};
    if (longRun) for (double cfo : {-40e3, 0.0, 15e3, 60e3}) for (double sh : {-2.8e6, -1e6, 0.0, 1.5e6, 2.8e6}) for (double ppm : {-100.0, 0.0, 100.0}) imps.push_back({cfo, sh, ppm, 0.03});
    for (const Imp& im : imps) {
        Sig s; s.cfo = im.cfo;
        const int n = trial(s, fs, 915.035e6 + im.centreShift, im.sigma, im.ppm);
        printf("  915 cfo %+.0f kHz, capture %+.1f MHz off the band middle, %+.0f ppm, noise %.2f: %d identification(s)\n", im.cfo / 1e3, im.centreShift / 1e6, im.ppm, im.sigma, n);
        CHECK(n >= 1, "cfo %.0f shift %.1f ppm %.0f sigma %.2f: not identified", im.cfo, im.centreShift, im.ppm, im.sigma);
    }
    {   // centre unknown (a file): still identified, band left open
        std::string d;
        const int n = trial(cases[0].s, fs, 915.035e6, 0.01, 0, &d, false);
        CHECK(n >= 1, "centre unknown: %d", n);
    }
    {   // noise sweep. sigma is per I/Q component over the whole 8 MHz capture; a burst fills only about 170 kHz, so the SNR that matters is in that width:
        // inSnr = burst power / noise power in 170 kHz. (The wideband amplitude ratio 20 log(amp/sigma) is far lower and not the receiver's SNR.)
        auto inSnr = [&](double sigma) { return 10 * std::log10(0.4 * 0.4 / (2 * sigma * sigma * 170e3 / fs)); };
        double lastOk = 1e9;
        for (double sigma : {0.02, 0.05, 0.1, 0.2, 0.3, 0.5, 0.7, 1.0, 1.4, 2.0}) {
            Sig s;
            const int n = trial(s, fs, 915.035e6, sigma);
            printf("  noise sigma %.2f: %.1f dB burst power over noise in 170 kHz (wideband amplitude ratio %.1f dB): %d identification(s)\n", sigma, inSnr(sigma), 20 * std::log10(0.4 / sigma), n);
            if (n >= 1) lastOk = sigma;
        }
        printf("  identified down to %.1f dB SNR in the burst width (noise sigma %.2f)\n", inSnr(lastOk), lastOk);
        CHECK(inSnr(lastOk) <= 15.0, "identification stops already at %.1f dB SNR in the burst width", inSnr(lastOk));
    }
    {   // false alarms: noise only, and random (non-periodic) FSK hoppers on the grid at every level down to the noise. Never one identification.
        const int seeds = longRun ? 40 : 12;
        int alarms = 0, runs = 0;
        for (double sigma : {0.02, 0.1, 0.3, 0.5, 1.0, 2.0})
            for (int sd = 0; sd < seeds; sd++) {
                std::vector<cf32> x((size_t)(0.7 * fs), cf32(0, 0));
                addNoise(x, sigma, 100 + (unsigned)sd);
                RcLinkReceiver rx; rx.setProtocols(Crossfire);
                alarms += cfFrames(run(rx, x, fs, 915.035e6)); runs++;
                for (float amp : {0.4f, 0.8f, 2.0f}) {
                    Sig s; s.randomTimes = true; s.amp = amp; s.seed = 40 + (unsigned)sd;
                    alarms += trial(s, fs, 915.035e6, sigma); runs++;
                }
            }
        printf("  false alarms: %d in %d runs (noise only and random hoppers, noise sigma 0.02 .. 2.0)\n", alarms, runs);
        CHECK(alarms == 0, "%d false identifications in %d runs", alarms, runs);
    }
    // ---- 3. never named
    {
        std::vector<std::pair<std::string, Sig>> neg;
        { Sig s; s.hop = false; neg.push_back({"fixed channel, 150 Hz, same FSK", s}); }
        { Sig s; s.periodSec = 0.009; neg.push_back({"hopper on the grid, 9 ms period", s}); }
        { Sig s; s.periodSec = 0.020; neg.push_back({"hopper on the grid, 50 Hz period (fits every third 150 Hz slot)", s}); }
        { Sig s; s.spacing = 1.0; neg.push_back({"150 Hz hopper at random frequencies (off the grid)", s}); }
        { Sig s; s.lora = true; neg.push_back({"500 kHz LoRa hopper at 150 Hz", s}); }
        for (auto& [name, s] : neg) {
            const int n = trial(s, fs, 915.035e6, 0.01);
            printf("  not Crossfire: %s: %d identification(s)\n", name.c_str(), n);
            CHECK(n == 0, "%s was named Crossfire", name.c_str());
        }
        // the other RC generators of rclink, all protocols on
        {
            std::vector<cf32> x((size_t)(0.3 * fs), cf32(0, 0));
            std::mt19937 g(2);
            const uint16_t c8[8] = {1500, 1600, 1700, 1800, 2000, 2200, 2400, 2600};
            for (int k = 0; k < 30; k++) {
                const auto d8 = frskyD8Build(0x4321, (uint8_t)k, c8);
                std::vector<uint8_t> air = {0xAA, 0xAA, 0xAA, 0xAA, 0xD3, 0x91};
                air.insert(air.end(), d8.begin(), d8.end());
                addGfsk(x, (size_t)((0.005 + k * 0.009) * fs), toBits(air), 31044, 31700, fs, ((int)(g() % 40) - 20) * 150e3, 0.4f);
            }
            for (int k = 0; k < 20; k++) {
                const uint16_t ch[4] = {1520, 1300, 1900, 1100};
                const auto p = sfhssBuild(0xBC11, k % 30, 11, 2, ch);
                std::vector<uint8_t> air = {0xAA, 0xAA, 0xAA, 0xAA, 0xD3, 0x91};
                air.insert(air.end(), p.begin(), p.end());
                addGfsk(x, (size_t)((0.006 + k * 0.0135) * fs), toBits(air), 128143, 38086, fs, ((int)(g() % 40) - 20) * 150e3, 0.4f);
            }
            for (int k = 0; k < 20; k++) {
                const uint16_t fc[8] = {1500, 1400, 1300, 1200, 1100, 1000, 1700, 1900};
                const auto fp = flyskyBuild(0x11223344, fc);
                std::vector<uint8_t> fa = {0xAA, 0xAA, 0x54, 0x75, 0xC5, 0x2A};
                fa.insert(fa.end(), fp.begin(), fp.end());
                addGfsk(x, (size_t)((0.007 + k * 0.0133) * fs), toBits(fa), 500e3, 186e3, fs, ((int)(g() % 20) - 10) * 250e3, 0.4f);
            }
            addNoise(x, 0.01, 4);
            RcLinkReceiver rx; rx.setProtocols(Crossfire | Frsky | Flysky | Sfhss | Sik | Elrs | Reticulum);
            const RcTelemetry t = run(rx, x, fs, 915.035e6);
            printf("  FrSky D8 + S-FHSS + FlySky traffic: %d Crossfire identification(s), %zu frames\n", cfFrames(t), t.frames.size());
            CHECK(cfFrames(t) == 0, "other RC links named Crossfire: %d", cfFrames(t));
        }
        std::vector<cf32> x((size_t)(0.7 * fs), cf32(0, 0));
        addNoise(x, 0.05, 13);
        RcLinkReceiver rx; rx.setProtocols(Crossfire);
        const RcTelemetry t = run(rx, x, fs, 915.035e6);
        CHECK(t.frames.empty(), "%zu frames from noise", t.frames.size());
    }
    return testSummary("rclink crossfire");
}
