// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// P25 adaptive re-centring: the test signal (as test_p25_sens: makeModeSynth, 8-bit rounding, tuned to the channel) with the carrier 3 kHz
// off. Once a frame decodes, the residual carrier error is moved into the oscillator ahead of the fixed channel filter (the pass band does
// not widen). The adaptive run must decode at least as many blocks as the AFC-only run; the unshifted reference must decode.
#include "dect2/engine/mode_synth.h"
#include "dect2/p25/p25_rx.h"
#include "dect2/p25/p25_tel.h"
#include "../common/test_util.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace dect2;

namespace {

// blocks decoded from the P25 test signal at this carrier offset and SNR, with the adaptive re-centring on or off
uint64_t blocks(bool adapt, double cfoHz, double snrDb, double secs) {
    const double off = p25Tuning().tuneOffsetHz;
    SynthConfig sc;
    sc.mode = 52; sc.snrDb = snrDb; sc.cfoHz = cfoHz;
    auto g = makeModeSynth(52, sc, 250000);
    P25Receiver rx;
    rx.setSilent(true);
    rx.setAdaptiveChannel(adapt);
    rx.configure(250000);
    rx.setSignalOffset(-off);
    std::vector<cf32> buf((size_t)(250000 * 0.05));
    for (double s = 0; s < secs; s += (double)buf.size() / 250000) {
        if (g) g->generate(buf.data(), buf.size());
        for (auto& v : buf) v = cf32(std::round(v.real() * 127) / 127, std::round(v.imag() * 127) / 127);
        rx.feed(buf.data(), buf.size());
    }
    P25Telemetry t;
    rx.telemetry(t, 0);
    return t.blocksOk;
}

}  // namespace

int main() {
    const uint64_t ref = blocks(true, 0, 30, 20);
    const uint64_t fixed3 = blocks(false, 3000, 8, 20), adapt3 = blocks(true, 3000, 8, 20);
    const uint64_t fixedM3 = blocks(false, -3000, 8, 20), adaptM3 = blocks(true, -3000, 8, 20);
    printf("p25 adaptive: 30 dB reference %llu blocks, +3 kHz 8 dB AFC only %llu / adaptive %llu, -3 kHz %llu / %llu\n",
           (unsigned long long)ref, (unsigned long long)fixed3, (unsigned long long)adapt3, (unsigned long long)fixedM3, (unsigned long long)adaptM3);
    CHECK(ref >= 300, "reference: %llu blocks", (unsigned long long)ref);
    CHECK(adapt3 >= fixed3 && adaptM3 >= fixedM3, "adaptive >= AFC only: +3 kHz %llu vs %llu, -3 kHz %llu vs %llu", (unsigned long long)adapt3,
          (unsigned long long)fixed3, (unsigned long long)adaptM3, (unsigned long long)fixedM3);
    return testSummary("p25 adaptive channel");
}
