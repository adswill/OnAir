// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TBS Crossfire identification (868 / 915 MHz long range RC link). Identification and measurement only: the over-the-air frame format is not
// published, so no bit of a Crossfire packet is decoded here. See docs/crossfire.md.
//
// Public facts used (sources in docs/crossfire.md): the 150 Hz mode is 2-FSK (shift 42.48 kHz, 85.1 kBd) with one hop every 6.666 ms on a 260 kHz grid
// (50 uplink + 50 downlink channels, or 100 shared channels in the race modes), the downlink answering within 2.6 ms of the uplink; the 868 and 915 MHz
// bands span 860.165 - 885.905 MHz and 902.165 - 927.905 MHz (g3gg0, "FPV analysis of TBS Crossfire"); modes of 4, 50 and 150 Hz and the two
// bands (TBS Crossfire manual). The 50 Hz and 4 Hz modes use LoRa; their parameters are not public, so they are not identified.
//
// The tracker is fed one entry per FSK burst (from rclink::BurstFinder) and says "Crossfire" only when three independent facts agree over about half a
// second: the bursts sit on a 6.67 ms timing lattice, they sit on a 260 kHz frequency lattice over at least four different channels, and each has the
// right width, length and FSK shift. A link that fails any one of them (another hopper, a fixed periodic transmitter, LoRa, noise) is never named.
#pragma once
#include <deque>
#include <string>
#include <vector>

namespace dect2 {
namespace rclink {

struct XfBurst {
    double t = 0;         // seconds since the start of the stream: switch-on of the burst
    double freqHz = 0;    // absolute (or relative to the capture's middle) carrier of the burst, refined to a few kHz
    double durSec = 0;    // length of the burst
    double bwHz = 0;      // occupied width the burst finder measured
    double devHz = 0;     // measured FSK shift (outer level, from the discriminator)
    float snrDb = 0;
};

struct XfLink {
    bool ok = false;
    double periodSec = 0, rateHz = 0;      // measured hop period and its inverse (about 150 Hz)
    double devHz = 0, meanDurSec = 0, snrDb = 0;
    int bursts = 0;                        // bursts that fit the timing lattice
    int channels = 0;                      // distinct 260 kHz channels they used
    double spanHz = 0;                     // widest frequency distance between them
    double gridHz = 0;                     // 260 kHz (868 / 915 plans) or 112 kHz (868 CE plan)
    double latticeR = 0;                   // frequency lattice strength 0..1
    bool paired = false;                   // a second burst train follows the first by 0.5 .. 4 ms (uplink / downlink)
    int band = 0;                          // 868, 915 or 0 (centre not known)
};

constexpr double kXfGridHz = 260e3, kXfGridCeHz = 112e3, kXfPeriodSec = 1.0 / 150.0, kXfDevHz = 42.48e3;

class CrossfireTracker {
public:
    void reset() { q_.clear(); lastEval_ = -1; }
    void setCentreHz(double hz) { centre_ = hz; }
    // false: the burst does not look like a Crossfire FSK burst at all (width, length, shift)
    bool add(const XfBurst& b);
    // called by add(); the best explanation of the last 0.8 s
    XfLink evaluate() const;
    static bool plausible(const XfBurst& b);
private:
    std::deque<XfBurst> q_;
    double lastEval_ = -1, centre_ = 0;
};

} // namespace rclink
} // namespace dect2
