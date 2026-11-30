// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Crossfire test signal (150 Hz FSK mode), built only from the public facts in docs/crossfire.md; shared by test_rclink_crossfire and test_crossfire_engine.
#pragma once
#include "rc_test_gen.h"
#include "../common/impair.h"
#include <cmath>
#include <random>
#include <vector>
using namespace dect2;
using namespace rctest;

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
} // namespace
