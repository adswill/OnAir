// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Level advice for the APRS / Packet receiver: which hint, if any, applies to the audio the 1200 baud demodulator gets.
// Pure decisions only; the panel turns each kind into its own translated sentence (tr() needs literal strings).
#pragma once
#include <cmath>
#include <vector>

namespace dect2 {

enum class AfskHintKind { TooLow, Clipping, Twist };

struct AfskHint {
    AfskHintKind kind;
    float twistDb = 0;   // Twist only: the 1200 minus 2200 Hz balance, dB (the sign is not shown; the size is)
};

// levelDb: average power, dBFS (-200 = nothing measured yet). peakDbfs: largest sample, dBFS (-200 = none yet).
// twistDb: 1200 minus 2200 Hz tone balance, dB. fmAudioInput: the input is FM audio from a sound card, so the level is audio level.
inline std::vector<AfskHint> afskAdvice(float levelDb, float peakDbfs, float twistDb, bool fmAudioInput) {
    std::vector<AfskHint> out;
    if (fmAudioInput && levelDb > -150.f && levelDb < -40.f) out.push_back({AfskHintKind::TooLow});
    if (fmAudioInput && peakDbfs > -1.f) out.push_back({AfskHintKind::Clipping});
    if (std::fabs(twistDb) > 6.f) out.push_back({AfskHintKind::Twist, twistDb});
    return out;
}

} // namespace dect2
