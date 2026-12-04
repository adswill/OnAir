// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// A live sound-card input that opens "deaf" (#736: a radio's USB codec on macOS that delivers nothing, or only exact zeros, for seconds to
// minutes after the stream starts, as the radio's own CAT open resets the codec). The audio source feeds this every block it reads; it says
// when the device should be closed and opened again. Pure logic on a caller-given clock, so a test can run it on a made-up timeline.
#pragma once
#include <cstdint>

namespace dect2 {

class AudioStallWatch {
public:
    static constexpr int64_t kStallMs = 1500;      // no frame at all for this long: the callback has stopped
    static constexpr int64_t kZeroMs = 2000;       // only exact zeros for this long from the start: the codec is not up yet
    static constexpr int kMaxReopens = 4;          // then the input is left alone (a truly silent line must not be reopened for ever)

    void reset(int64_t nowMs) { since_ = nowMs; lastFrame_ = nowMs; seenSignal_ = false; }

    // frames: frames read this time (0 = none ready); nonZero: any sample of them was not exactly 0. True = reopen the device now (the watch
    // is reset itself).
    bool update(int64_t nowMs, int frames, bool nonZero) {
        if (frames > 0) lastFrame_ = nowMs;
        if (frames > 0 && nonZero) { seenSignal_ = true; reopens_ = 0; return false; }
        if (reopens_ >= kMaxReopens) return false;
        const bool stalled = nowMs - lastFrame_ >= kStallMs;
        const bool zeros = !seenSignal_ && nowMs - since_ >= kZeroMs;
        if (!stalled && !zeros) return false;
        reopens_++;
        reset(nowMs);
        return true;
    }
    int reopens() const { return reopens_; }

private:
    int64_t since_ = 0, lastFrame_ = 0;
    bool seenSignal_ = false;
    int reopens_ = 0;
};

} // namespace dect2
