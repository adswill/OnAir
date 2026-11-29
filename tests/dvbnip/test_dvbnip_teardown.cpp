// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP receiver teardown while its DVB-S2 decoder threads are still delivering frames (the engine stops a mode the same way). The physical layer
// was the first member of the receiver, so it outlived the state its frame callback writes to: a frame decoded during the destructor wrote to freed
// memory (custom_bandwidth_all_4: a segfault on Linux, heap corruption on Windows). Run it with -DDECT2_SANITIZE=ON to see the use after free.
#include "dect2/dvbnip/dvbnip_gen.h"
#include "dect2/dvbnip/dvbnip_rx.h"
#include "dect2/dvbs/dvbs_s2.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

using namespace dect2;
using namespace dect2::dvbnip;

int main() {
    const double fs = 4e6;
    dvbs::DvbsSignalConfig c = nipSignalConfig(GseKind::Lite, fs, dvbs::s2QefEsN0(dvbs::kQpsk, 5, false) + 6.0);
    NipCarousel car(carouselDatagrams(makeTestStream(), AlcParams(), AlcParams()), GseKind::Lite);
    c.tx.gseField = car.field();
    dvbs::DvbsSignal sig(c);
    std::vector<cf32> x((size_t)(2.0 * fs));
    sig.generate(x.data(), x.size());

    int fails = 0, withFrames = 0;
    const int rounds = 24;
    for (int i = 0; i < rounds; i++) {
        uint64_t frames = 0;
        {
            DvbNipReceiver rx;   // not blocking: the decoder threads run behind feed(), as in the engine
            rx.configure(fs);
            for (size_t k = 0; k < x.size(); k += 65536) rx.feed(x.data() + k, std::min<size_t>(65536, x.size() - k));
            // let the decoder threads reach the frames, then destroy the receiver while they still hand them on
            const auto t0 = std::chrono::steady_clock::now();
            for (;;) {
                DvbNipTelemetry t;
                rx.telemetry(t, 0);
                frames = t.gseFrames;
                if (frames > 0 || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(10)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        if (frames > 0) withFrames++;
    }
    std::printf("dvbnip teardown: %d of %d receivers destroyed with frames flowing\n", withFrames, rounds);
    if (withFrames < rounds / 2) { std::printf("FAIL: frames reached only %d of %d receivers before the teardown (the test did not test)\n", withFrames, rounds); fails++; }
    if (fails) std::printf("dvbnip teardown: %d FAILED\n", fails);
    else std::printf("dvbnip teardown: all passed\n");
    return fails ? 1 : 0;
}
