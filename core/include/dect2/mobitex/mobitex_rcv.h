// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MOBITEX receiver (receive only): the channel is mixed to 0 Hz and averaged down to 64 kHz (8 samples per symbol at 8 kbit/s),
// the sign of the frequency discriminator summed over one symbol is the bit, and eight frame hunters (mobitex_rx.h), one per
// symbol phase, read those bits. Written to the engine's contract: configure(), feed() never blocks, telemetry() from the interface thread.
#pragma once
#include "dect2/engine/mode_tuning.h"
#include "dect2/common/ring.h"
#include "dect2/engine/mode_synth.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

struct MobitexTelemetry;

class MobitexReceiver {
public:
    MobitexReceiver();
    ~MobitexReceiver();
    void configure(double inputRateHz);
    void setSignalOffset(double hz);
    bool ready() const;
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(MobitexTelemetry& out, uint64_t lastSeq);
    void clearResults();
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning mobitexTuning();
// Test signal: two-block frames every 2 s at 8 kbit/s, 2-FSK +-2 kHz. SynthConfig: snrDb in the 8 kHz channel, the tuning error is fixed at 20 kHz.
std::unique_ptr<ModeSynth> makeMobitexSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2
