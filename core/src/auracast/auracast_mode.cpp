// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast: the engine's tuning entry and the built-in test signal.
#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_rx.h"
#include "dect2/source/source.h"
#include <algorithm>
#include <random>

namespace dect2 {

ModeTuning auracastTuning() {
    ModeTuning t;
    t.stdMode = 904;
    t.id = "auracast";
    t.name = "Auracast";
    t.minMhz = 2400; t.maxMhz = 2484; t.defMhz = 2440;   // the middle of the band: 16 MHz take in eight of the 2 MHz channels
    t.sampleRate = 16000000;
    t.basebandHz = 0;
    t.bandwidthMhz = 16;
    t.minSampleRate = 8000000;
    t.tuneOffsetHz = 0;
    return t;
}

namespace {
// A looping 0.2 s capture (ten advertising intervals) of one broadcast on RF channels 16 (2438 MHz) and 18 (2442 MHz), for a centre of 2440 MHz
class AuracastSynth : public ModeSynth {
public:
    AuracastSynth(const SynthConfig& s, double rate) : rate_(rate) {
        auracast::GenConfig g;
        g.rate = rate; g.centerHz = 2440e6; g.seconds = 0.2; g.snrDb = std::min(s.snrDb, 99.0); g.cfoHz = s.cfoHz;
        g.advChannel = 16; g.syncChannel = 18;
        g.name = "OnAir SDR Auracast";
        sig_ = auracast::makeCapture(g);
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        if (sig_.empty()) { std::fill(out, out + n, cf32(0, 0)); return; }
        for (size_t i = 0; i < n; i++) { out[i] = sig_[pos_]; if (++pos_ >= sig_.size()) pos_ = 0; }
    }
private:
    double rate_; std::vector<cf32> sig_; size_t pos_ = 0;
};
} // namespace

std::unique_ptr<ModeSynth> makeAuracastSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate < 8e6) return nullptr;
    return std::make_unique<AuracastSynth>(cfg, sampleRate);
}

} // namespace dect2
