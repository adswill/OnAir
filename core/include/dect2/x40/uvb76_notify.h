// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// UVB-76 notifier: turns the detector's buzz on/off state into two events. "Buzz stopped" comes once the buzz train has been silent for more
// than stopSec; a gap between two buzzes is not a stop (hysteresis). "Voice started" comes once one transmission has been on for more than
// voiceSec: a buzz lasts about half its period, a voice message far longer. A voice that pauses for longer than stopSec counts as a new one.
// Header only: the decoder feeds it, the app shows the alert.
#pragma once

namespace dect2::x40 {

enum class Uvb76Event { None, BuzzStopped, VoiceStarted };

class Uvb76Notifier {
public:
    explicit Uvb76Notifier(double stopSec = 5.0, double voiceSec = 4.0) : stopSec_(stopSec), voiceSec_(voiceSec) {}
    double stopSec() const { return stopSec_; }

    // t: time in seconds; on: the detector's buzz state for this block. Call every block, also while silent, so the silence is timed.
    Uvb76Event update(double t, bool on) {
        if (on) {
            if (!runOpen_) { runOpen_ = true; runStart_ = t; }
            lastOn_ = t;
            if (state_ == State::Quiet) state_ = State::Buzz;
            if (state_ == State::Buzz && t - runStart_ > voiceSec_) { state_ = State::Voice; return Uvb76Event::VoiceStarted; }
            return Uvb76Event::None;
        }
        runOpen_ = false;
        if (state_ != State::Quiet && t - lastOn_ > stopSec_) {
            const bool wasBuzz = state_ == State::Buzz;
            state_ = State::Quiet;
            return wasBuzz ? Uvb76Event::BuzzStopped : Uvb76Event::None;
        }
        return Uvb76Event::None;
    }

private:
    enum class State { Quiet, Buzz, Voice };
    double stopSec_, voiceSec_;
    State state_ = State::Quiet;
    bool runOpen_ = false;
    double runStart_ = 0, lastOn_ = 0;
};

} // namespace dect2::x40
