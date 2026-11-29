// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TBS Crossfire as its own mode: the receiver the engine runs for it (the RC link receiver with only the Crossfire identifier on) at the mode's
// minimum capture rate of 6 Msps and at the default 8 Msps, with a carrier offset, an off-centre capture, a clock error and noise; nothing else is
// ever named from the same signal; clear. The signal is the one of test_rclink_crossfire (public facts only, not a recording).
#include "dect2/engine/mode_tuning.h"
#include "dect2/rclink/rc_proto.h"
#include "dect2/rclink/rc_rx.h"
#include "../rclink/xf_test_gen.h"
#include <cmath>
#include <cstdio>
#include <string>
using namespace dect2;
using namespace dect2::rclink;
#include "../common/test_util.h"

namespace {
RcTelemetry hear(double fs, double centre, const Sig& s, double sigma, double ppm, bool knownCentre = true) {
    std::vector<cf32> x((size_t)(s.seconds * fs), cf32(0, 0));
    render(x, fs, centre, s, s.amp);
    if (ppm != 0) x = impair::clock(x, ppm);
    addNoise(x, sigma, 3);
    RcLinkReceiver rx;
    rx.setProtocols(Crossfire);      // what the engine sets for this mode
    rx.configure(fs);
    if (knownCentre) rx.setCenterHz(centre);
    for (size_t i = 0; i < x.size(); i += 8192) rx.feed(x.data() + i, std::min<size_t>(8192, x.size() - i));
    rx.flush();
    RcTelemetry t;
    rx.telemetry(t, ~0ull);
    return t;
}
int xfCount(const RcTelemetry& t) { int n = 0; for (const auto& f : t.frames) if (f.proto == Crossfire) n++; return n; }
int otherCount(const RcTelemetry& t) { int n = 0; for (const auto& f : t.frames) if (f.proto != Crossfire) n++; return n; }
} // namespace

int main() {
    const ModeTuning mt = crossfireTuning();
    CHECK(mt.stdMode == 908 && mt.minSampleRate == 6e6 && mt.sampleRate == 8e6 && mt.minMhz == 860 && mt.maxMhz == 930 && mt.defMhz == 915, "tuning");
    CHECK(modeTuningById("crossfire") && modeTuningById("crossfire")->stdMode == 908 && modeTuning(908), "tuning table");
    Sig s;
    for (double fs : {6e6, 8e6}) {
        const RcTelemetry t = hear(fs, 915.035e6, s, 0.01, 0);
        CHECK(xfCount(t) >= 1, "%.0f Msps: not identified", fs / 1e6);
        bool band = false; for (const auto& d : t.devices) if (d.proto == Crossfire && d.id == "915 MHz") band = true;
        CHECK(band, "%.0f Msps: 915 MHz link not listed", fs / 1e6);
        CHECK(otherCount(t) == 0, "%.0f Msps: something else was named", fs / 1e6);
        std::printf("  %.0f Msps: %d identification(s), %llu bursts\n", fs / 1e6, xfCount(t), (unsigned long long)t.bursts);
    }
    {   // impairments at the minimum rate: the 15 kHz unit difference, an off-centre capture, +-100 ppm, noise
        struct Imp { double cfo, shift, ppm, sigma; };
        for (const Imp& i : {Imp{15e3, 0, 0, 0.01}, Imp{-15e3, 1.0e6, 100, 0.02}, Imp{30e3, -1.0e6, -100, 0.02}}) {
            Sig q = s; q.cfo = i.cfo;
            const RcTelemetry t = hear(6e6, 915.035e6 + i.shift, q, i.sigma, i.ppm);
            CHECK(xfCount(t) >= 1, "6 Msps cfo %.0f kHz shift %.1f MHz %.0f ppm: not identified", i.cfo / 1e3, i.shift / 1e6, i.ppm);
        }
    }
    {   // the 868 plan, and a capture whose centre is not known (the link is named, the band is not)
        Sig q; q.plan.f0 = 860.165e6;
        const RcTelemetry t = hear(6e6, 873.035e6, q, 0.01, 0);
        bool band = false; for (const auto& d : t.devices) if (d.proto == Crossfire && d.id == "868 MHz") band = true;
        CHECK(xfCount(t) >= 1 && band, "6 Msps 868 plan: %d identifications, band listed %d", xfCount(t), (int)band);
        const RcTelemetry u = hear(6e6, 915.035e6, s, 0.01, 0, false);
        CHECK(xfCount(u) >= 1, "6 Msps, centre unknown: not identified");
    }
    {   // noise alone, and a clear
        std::vector<cf32> x((size_t)(0.7 * 6e6), cf32(0, 0));
        addNoise(x, 0.1, 9);
        RcLinkReceiver rx; rx.setProtocols(Crossfire); rx.configure(6e6);
        for (size_t i = 0; i < x.size(); i += 8192) rx.feed(x.data() + i, std::min<size_t>(8192, x.size() - i));
        rx.flush();
        RcTelemetry t; rx.telemetry(t, ~0ull);
        CHECK(xfCount(t) == 0, "noise: %d identifications", xfCount(t));
        const RcTelemetry h = hear(6e6, 915.035e6, s, 0.01, 0);
        CHECK(!h.devices.empty(), "a link to clear");
        RcLinkReceiver r2; r2.setProtocols(Crossfire); r2.configure(6e6); r2.setCenterHz(915.035e6);
        std::vector<cf32> y((size_t)(s.seconds * 6e6), cf32(0, 0)); render(y, 6e6, 915.035e6, s, s.amp); addNoise(y, 0.01, 3);
        for (size_t i = 0; i < y.size(); i += 8192) r2.feed(y.data() + i, std::min<size_t>(8192, y.size() - i));
        r2.flush(); r2.clearResults();
        RcTelemetry c; r2.telemetry(c, 0);
        CHECK(c.devices.empty() && c.frames.empty() && c.blocksOk == 0, "clear: %zu links left", c.devices.size());
    }
    return testSummary("crossfire_engine");
}
