// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sidewalk receiver on the generator's wide capture (2 Msps): packets per channel, frame types, addresses, carrier offsets, noise, bad rate, clear.
#include "dect2/sidewalk/sidewalk_rx.h"
#include "dect2/sidewalk/sidewalk_tel.h"
#include <cmath>
#include <vector>
#include "dect2/sidewalk/sidewalk.h"
using namespace dect2;
#include "../common/test_util.h"

static SidewalkTelemetry run(double rate, double cfo, double snr, double centre, double secs) {
    SynthConfig c; c.cfoHz = cfo; c.snrDb = snr;
    auto syn = makeSidewalkSynth(c, rate);
    SidewalkReceiver rx; rx.configure(rate); if (centre > 0) rx.setCentreHz(centre);
    std::vector<cf32> b(20000);
    for (size_t n = 0; n < (size_t)(secs * rate); n += b.size()) { syn->generate(b.data(), b.size()); rx.feed(b.data(), b.size()); }
    SidewalkTelemetry t; rx.telemetry(t, 0); return t;
}

int main() {
    for (double cfo : {0.0, 5000.0, -9000.0}) {
        SidewalkTelemetry t = run(2000000.0, cfo, 99, 0, 4.5);
        int bc = 0, dt = 0; for (auto& p : t.packets) { bc += p.beacon; dt += !p.beacon && p.kind == "data"; }
        CHECK(t.blocksOk >= 6 && bc >= 3 && dt >= 3, "cfo %.0f: %llu packets (%d beacons, %d data)", cfo, (unsigned long long)t.blocksOk, bc, dt);
        CHECK(t.channelsListened == 9, "channels listened %d", t.channelsListened);
        if (!t.packets.empty()) { bool a = false; for (auto& p : t.packets) if (p.hasAddr && p.src == 0x0112233445ull && p.seqNum == 7 && p.payloadLen == 40) a = true; CHECK(a, "data frame address/sequence shown"); }
        bool b = false; for (auto& p : t.packets) if (p.beacon && p.gwId == 0x1122334455ull && p.panId == 0x0A0B0C0D0Eull) b = true; CHECK(b, "beacon gateway and PAN shown");
        uint32_t sum = 0; for (auto v : t.perChannel) sum += v; CHECK(sum == t.blocksOk, "per-channel counts add up");
    }
    // known centre: grid numbers
    { SidewalkTelemetry t = run(2000000.0, 0, 99, 902.2e6 + 60 * 200e3, 4.5); bool ok = !t.packets.empty(); for (auto& p : t.packets) ok &= p.channel >= 56 && p.channel <= 64 && std::fabs(p.chanMhz * 1e6 - (902.2e6 + p.channel * 200e3)) < 1; CHECK(ok, "grid channels with a known centre"); }
    { SidewalkTelemetry t = run(2000000.0, 3000, 15, 0, 6.5); CHECK(t.blocksOk >= 6, "15 dB SNR: %llu packets", (unsigned long long)t.blocksOk); }
    { SidewalkTelemetry t = run(1000000.0, 0, 99, 0, 4.5); CHECK(t.blocksOk >= 6, "1 Msps: %llu packets", (unsigned long long)t.blocksOk); }
    { SidewalkReceiver rx; rx.configure(150000.0); CHECK(!rx.ready(), "too low a rate is refused"); }
    return testSummary("sidewalk_engine");
}
