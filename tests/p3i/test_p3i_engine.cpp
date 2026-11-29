// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i receiver on the engine's test signal (four made-up aircraft, a packet each per second): packets, aircraft, fields, carrier offsets, noise,
// the receiver position, results save / load, clear, and a rate that is too low.
#include "dect2/p3i/p3i_gen.h"
#include "dect2/p3i/p3i_rx.h"
#include "dect2/p3i/p3i_tel.h"
#include "dect2/source/source.h"
#include <cmath>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static P3iTelemetry run(double rate, double cfo, double snr, double secs, bool ref = true, P3iReceiver* keep = nullptr) {
    SynthConfig c; c.cfoHz = cfo; c.snrDb = snr;
    auto syn = makeP3iSynth(c, rate);
    P3iReceiver local; P3iReceiver& rx = keep ? *keep : local;
    rx.configure(rate);
    if (ref) rx.setReference(54.70, 25.30);
    std::vector<cf32> b(20000);
    for (size_t n = 0; n < (size_t)(secs * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
    P3iTelemetry t; rx.telemetry(t, 0); return t;
}

int main() {
    for (double cfo : {0.0, 5000.0, -9000.0}) {
        const P3iTelemetry t = run(1000000.0, cfo, 99, 3.5);
        CHECK(t.aircraftCount == 4 && t.blocksOk >= 8, "cfo %.0f: %u aircraft, %llu packets", cfo, t.aircraftCount, (unsigned long long)t.blocksOk);
        bool ids = true, pos = true;
        for (uint32_t id : {0x4CA2D1u, 0x406F21u, 0x3E1A07u, 0x400C55u}) {
            bool f = false;
            for (const auto& a : t.aircraft) if (a.id == id) { f = true; pos &= a.hasRange && a.distKm > 1.5f && a.distKm < 8.f && a.altM >= 600 && a.altM <= 1050 && a.speedKt > 60; }
            ids &= f;
        }
        CHECK(ids && pos, "cfo %.0f: the four made-up aircraft with ranges and altitudes", cfo);
    }
    { const P3iTelemetry t = run(1000000.0, 3000, 99, 3.5, false); bool nr = true; for (const auto& a : t.aircraft) nr &= !a.hasRange; CHECK(t.aircraftCount == 4 && nr, "no position set: no ranges"); }
    { const P3iTelemetry t = run(2000000.0, 0, 99, 3.5); CHECK(t.aircraftCount == 4, "2 Msps: %u aircraft", t.aircraftCount); }
    { const P3iTelemetry t = run(500000.0, 0, 99, 3.5); CHECK(t.aircraftCount == 4, "0.5 Msps: %u aircraft", t.aircraftCount); }
    { const P3iTelemetry t = run(1000000.0, 2000, 18, 5.5); CHECK(t.blocksOk >= 10, "18 dB SNR: %llu packets", (unsigned long long)t.blocksOk); }
    { P3iReceiver rx; rx.configure(150000.0); CHECK(!rx.ready(), "too low a rate is refused"); }
    {   // results file: save, load into a fresh receiver, clear
        P3iReceiver rx; const P3iTelemetry t = run(1000000.0, 0, 99, 3.5, true, &rx);
        const std::string blob = rx.saveResults();
        P3iReceiver rx2; rx2.configure(1000000.0);
        CHECK(rx2.loadResults(blob), "results load");
        P3iTelemetry l; rx2.telemetry(l, 0);
        CHECK(l.aircraftCount == t.aircraftCount && l.blocksOk == t.blocksOk, "loaded %u aircraft, %llu packets (saved %u, %llu)", l.aircraftCount, (unsigned long long)l.blocksOk, t.aircraftCount, (unsigned long long)t.blocksOk);
        CHECK(!rx2.loadResults("not a results blob"), "damaged blob refused");
        rx2.clearResults(); P3iTelemetry z; rx2.telemetry(z, 0); CHECK(z.aircraftCount == 0 && z.blocksOk == 0, "clear");
    }
    return testSummary("p3i_engine");
}
