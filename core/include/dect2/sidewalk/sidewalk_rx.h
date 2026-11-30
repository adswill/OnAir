// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sidewalk receiver (receive only): every 200 kHz channel inside the capture is mixed to 0 Hz and averaged to 200 kHz; every 0.25 s the buffer is
// searched for GFSK frames on all channels at once (sidewalk::demodulate). Engine contract: configure(), feed() never blocks, telemetry() from the interface thread.
// Needs a sample rate that is a multiple of 200 kHz, at least 400 kHz. Call setCentreHz() with the tuned centre so channels get their grid numbers.
#pragma once
#include "dect2/engine/mode_tuning.h"
#include "dect2/engine/mode_synth.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

struct SidewalkTelemetry;

class SidewalkReceiver {
public:
    SidewalkReceiver();
    ~SidewalkReceiver();
    void configure(double inputRateHz);
    void setSignalOffset(double hz);      // unused: the whole capture is searched
    void setCentreHz(double hz);          // tuned centre frequency of the capture (0 = unknown: channels counted from the centre)
    bool ready() const;
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(SidewalkTelemetry& out, uint64_t lastSeq);
    void clearResults();
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning sidewalkTuning();
// Test signal: a beacon and a data frame per second on hopping channels. SynthConfig: snrDb in the 200 kHz channel, cfoHz the carrier error.
std::unique_ptr<ModeSynth> makeSidewalkSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2
