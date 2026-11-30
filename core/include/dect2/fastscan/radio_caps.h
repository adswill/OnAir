// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What each radio family can do in a sweep: usable bandwidth, hop latency, samples to throw away after a retune, whether the firmware can sweep
// by itself, the tuning range. The sweep planner derives its hop width, overlap and DC handling from this table. The numbers are planning values
// from the radios' documented limits; the scanner replaces the settle with a measured one at the start of a scan. Pure code.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace fastscan {

enum class DcMode { None, Interpolate, OffsetMask };   // none: low-IF or no DC spike; interpolate over the DC bins; tune off-centre and mask the DC bin

struct SweepCaps {
    std::string id, name;
    double maxIfBwHz = 2.4e6;       // widest analogue IF / hardware filter bandwidth
    double maxRateHz = 2.4e6;       // fastest rate worth scanning at (host link limit included)
    double usableFrac = 0.70;       // share of the rate kept per hop
    double hopLatencySec = 0.012;   // tune command to a stable synthesiser
    double settleSec = 0.012;       // typical retune plus pipeline flush before clean samples
    uint32_t discardSamples = 0;    // samples dropped after a retune (0: derived from settleSec x rate)
    double minDwellSec = 0.002;     // shortest useful capture per hop
    bool quickTune = false;         // the driver can retune in a fast path during a scan (SweepSource::retuneFast)
    bool timedTune = false;         // the driver's retune takes a known, fixed time (no settle polling needed)
    double edgeOverlapFrac = 0.0;   // neighbouring hops share this fraction of the hop width at each seam
    bool hwSweep = false;           // the radio's firmware retunes by itself
    double hwHopLatencySec = 0.0004;
    DcMode dc = DcMode::Interpolate;
    double dcFrac = 0.02;           // width of the DC region as a fraction of the rate
    double minHz = 0, maxHz = 6e9;  // tuning range
    double directMaxHz = 0;         // HF direct sampling (RX-888): bands wholly below this are one capture, no retune, no seams; 0: none
};

const std::vector<SweepCaps>& allSweepCaps();
const SweepCaps& sweepCapsById(const std::string& id);                         // unknown id: the generic row
// The row for a board / device name (as DeviceInfo carries it); maxRateHz > 0 lowers the rate to what the unit offers.
SweepCaps sweepCapsForBoard(const std::string& board, double maxRateHz);
inline uint32_t discardSamplesFor(const SweepCaps& c, double rateHz) {
    return c.discardSamples ? c.discardSamples : (uint32_t)(c.settleSec * rateHz + 0.5);
}
// SDRplay scan mode (source_sdrplay.cpp): a retune on a radio opened for scanning changes the frequency only. The gain
// is set when the radio opens, so a hop sends just the frequency update. False: the hop must also send the gain.
inline bool sdrplayHopUpdatesGain(bool liveRetune, bool scanMode) { return !(liveRetune && scanMode); }
// Full-range time estimate for one pass over spanHz from the caps: hops x (latency + one dwell), in seconds.
double estimateFullRangeSec(const SweepCaps& c, double spanHz, double dwellSec);

}  // namespace fastscan
}  // namespace dect2
