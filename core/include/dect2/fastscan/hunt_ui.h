// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Scan dropdown's logic: the target list, the typed range and the one disabled line that shows the computed step, dwell and confirm.
#pragma once
#include "dect2/fastscan/hunt.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {
namespace fastscan {

struct HuntChoice { const char* id; const char* label; };
inline const std::vector<HuntChoice>& huntChoices() {
    static const std::vector<HuntChoice> v = {
        {"am", "AM voice"}, {"nfm", "FM voice"}, {"wfm", "FM broadcast"}, {kHuntSweepId, "Sweep only (never stops)"}, {kHuntAnyId, "Any signal"},
        {"dmr", "DMR"}, {"p25", "P25"}, {"nxdn", "NXDN"}, {"dpmr", "dPMR"}, {"tetra", "TETRA"}, {"m17", "M17"}, {"ysf", "YSF"}, {"dstar", "D-STAR"},
        {"pocsag", "POCSAG"}, {"flex", "FLEX"}, {"adsb", "ADS-B"}, {"acars", "ACARS"}, {"vdl2", "VDL2"},
        {"lora", "LoRa"}, {"meshtastic", "Meshtastic"}};   // TETRA is offered when picked by hand (not under Any signal); HFDL, Bluetooth LE, APRS and AIS come back once their proofs pass on real signals
    return v;
}
// a range typed as "120-150" (MHz) or "121.5"; false when unreadable
inline bool huntRangeText(const std::string& s, FreqRange& r) {
    double a = 0, b = 0;
    if (std::sscanf(s.c_str(), "%lf-%lf", &a, &b) == 2) { if (a > 0 && b > a) { r.loHz = a * 1e6; r.hiHz = b * 1e6; return true; } return false; }
    if (std::sscanf(s.c_str(), "%lf", &a) == 1 && a > 0) { r.loHz = (a - 0.0125) * 1e6; r.hiHz = (a + 0.0125) * 1e6; return true; }
    return false;
}
inline std::string huntLine(const HuntSetup& s) {
    char b[96];
    std::snprintf(b, sizeof b, "step %.2f MHz, dwell %.1f ms, confirm %.0f ms", s.stepHz / 1e6, s.dwellSec * 1e3, s.confirmSec * 1e3);
    return b;
}
inline bool huntRangeFromView(double viewLoHz, double viewHiHz, FreqRange& r) {
    if (!(viewHiHz > viewLoHz) || viewLoHz <= 0) return false;
    r.loHz = viewLoHz; r.hiHz = viewHiHz; return true;
}

// What the hunt found, shown in the Scan menu: one row per mode and frequency
struct Found { std::string mode; double freqHz = 0, lastSeenSec = 0; int frames = 0; };
class FoundList {
public:
    void seen(const std::string& mode, double freqHz, double now, int frames = 0) {
        for (auto& f : v_) if (f.mode == mode && std::fabs(f.freqHz - freqHz) < 4000) { f.lastSeenSec = now; f.frames += frames; return; }
        v_.push_back({mode, freqHz, now, frames});
    }
    const std::vector<Found>& all() const { return v_; }
    void clear() { v_.clear(); }
private:
    std::vector<Found> v_;
};

}  // namespace fastscan
}  // namespace dect2
