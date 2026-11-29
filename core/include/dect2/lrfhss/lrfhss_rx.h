// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS receiver (receive only). A per-symbol FFT finds narrow carriers, sync word + header are decoded on each, and the hop pattern in the
// header says where and when every payload fragment is; they are demodulated from a short sample history and combined (soft Viterbi).
// Engine contract: configure(), feed() never blocks, telemetry() from the interface thread.
#pragma once
#include "dect2/common/ring.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/lrfhss/lrfhss_tel.h"
#include "dect2/engine/mode_synth.h"
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

class LrfhssReceiver {
public:
    LrfhssReceiver();
    ~LrfhssReceiver();
    void configure(double inputRateHz);     // 500 kHz or more (2 MHz for the 1523 kHz channel width)
    void setSignalOffset(double hz);
    void setOcwKhz(int khz);                // 0 automatic (137, 336, 1523 tried), else the operating channel width
    bool ready() const;
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(LrfhssTelemetry& out, uint64_t lastSeq);
    void clearResults();
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning lrfhssTuning();   // stdMode 905 (family 903)
// Test signal: a LoRaWAN uplink sent as LR-FHSS every few seconds (four different frames in turn). SynthConfig: snrDb in 488 Hz (one symbol rate),
// cfoHz the carrier offset; modeOpt[0] the code rate (0 1/3, 1 2/3, 2 1/2, 3 5/6), modeOpt[1] the channel width in kHz (0 = 137; 137, 336 or 1523).
std::unique_ptr<ModeSynth> makeLrfhssSynth(const SynthConfig& cfg, double sampleRate);

} // namespace dect2
