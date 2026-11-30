// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE (Japanese Hi-Vision analogue HDTV) receiver: FM demodulator, line and frame sync, picture decoder (muse_demod.h, muse_sync.h, muse_picture.h).
// The input is the FM channel at the centre (about 32 Msps complex). Pictures are 1122 x 1032 (16:9) RGBA in an AtvFrame, so the TV panel shows them.
// Written to the engine's contract: configure() once the rate is known, feed() from the analysis thread, telemetry() and frame() from the interface thread.
// Decoded: luminance and colour of every frame as if it were moving (no four-field still-picture path), sound (muse_audio.h) mixed to stereo at 48 kHz.
#pragma once
#include "dect2/atv/atv_tel.h"
#include "dect2/common/ring.h"
#include "dect2/engine/mode_tuning.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace dect2 {

struct MuseTelemetry;   // muse_tel.h

class MuseReceiver {
public:
    MuseReceiver();
    ~MuseReceiver();
    void configure(double inputRateHz);
    void setSignalOffset(double hz);
    void setDeviationHz(double hz);                      // FM deviation of 112 levels (default 1.9 MHz)
    bool ready() const;                                  // false when the input rate is too low (below 20 Msps)
    void reset();
    void feed(const cf32* x, size_t n);
    bool telemetry(MuseTelemetry& out, uint64_t lastSeq);
    std::shared_ptr<const AtvFrame> frame(uint64_t& lastSeq);   // newest picture newer than lastSeq, else nullptr. Thread safe.
    void setVolume(float v);                             // 0 .. 1, like the other sound modes
    void setMuted(bool m);
    void setSilent(bool s);                              // decode the sound but do not open the sound device (tests, command line)
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

ModeTuning museTuning();

} // namespace dect2
