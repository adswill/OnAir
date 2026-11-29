// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// P3i test signal (in memory only, nothing is transmitted).
#pragma once
#include "p3i_proto.h"
#include "dect2/common/ring.h"
#include "dect2/engine/mode_synth.h"
#include <memory>
#include <vector>

namespace dect2 {

struct P3iTx {
    double timeSec = 0.01;
    p3i::Packet pkt;
    std::vector<uint8_t> rawFrame;     // 31 bytes after the sync, sent as they are when not empty (bad CRC tests, other protocols)
    double gainDb = 0;
    double cfoHz = 0;                  // carrier offset of this transmitter from the scene centre
    bool badCrc = false;
};

// One burst: preamble 0xAA x10, sync b4 2b, frame; GFSK +-10 kHz, Gaussian-like BT 0.5. clockPpm: this transmitter's bit clock error.
std::vector<cf32> p3iBurst(const P3iTx& tx, double rate, double clockPpm = 0);
// Radio samples: bursts plus white noise. snrDb: a 0 dB burst's power over the noise in 50 kHz (< -100: no noise).
std::vector<cf32> p3iScene(double rate, double durationSec, const std::vector<P3iTx>& txs, double snrDb, double clockPpm = 0, unsigned seed = 1);

// Engine test signal: four made-up aircraft circling around a reference position (SynthConfig: snrDb in 50 kHz, cfoHz, modeVal[0..1] = latitude, longitude; 0, 0: 54.70, 25.30).
std::unique_ptr<ModeSynth> makeP3iSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2
