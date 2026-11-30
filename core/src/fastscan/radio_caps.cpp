// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/fastscan/radio_caps.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace dect2 {
namespace fastscan {

const std::vector<SweepCaps>& allSweepCaps() {
    static const std::vector<SweepCaps> v = [] {
        std::vector<SweepCaps> t;
        auto add = [&](const char* id, const char* name, double bw, double rate, double usable, double lat, double settle, double dwell, double ov,
                       bool hw, DcMode dc, double dcFrac, double lo, double hi) {
            SweepCaps c; c.id = id; c.name = name; c.maxIfBwHz = bw; c.maxRateHz = rate; c.usableFrac = usable; c.hopLatencySec = lat; c.settleSec = settle;
            c.minDwellSec = dwell; c.edgeOverlapFrac = ov; c.hwSweep = hw; c.dc = dc; c.dcFrac = dcFrac; c.minHz = lo; c.maxHz = hi;
            t.push_back(c);
        };
        //  id         name                          IFbw   rate    usable lat     settle  dwell   ovl   hw     dc                   dcFrac lo     hi
        add("rtlsdr",  "RTL-SDR (R820T/E4000)",      2.4e6, 2.56e6, 0.75,  0.006,  0.015,  0.002,  0.0,  false, DcMode::Interpolate, 0.02,  24e6,   1766e6);
        add("airspy",  "Airspy R2 / Mini",           8e6,   10e6,   0.80,  0.006,  0.008,  0.001,  0.0,  false, DcMode::None,        0.0,   24e6,   1800e6);
        add("hackrf",  "HackRF One / Pro",           20e6,  20e6,   0.75,  0.0003, 0.010,  0.0005, 0.0,  true,  DcMode::Interpolate, 0.02,  1e6,    6000e6);
        add("sdrplay", "SDRplay RSP (8 MHz zero-IF)", 8e6,  8e6,    0.85,  0.004,  0.006,  0.001,  0.0,  false, DcMode::None,        0.0,   1e3,    2000e6);
        add("pluto",   "PlutoSDR (USB 2)",           4e6,   4e6,    0.75,  0.002,  0.006,  0.002,  0.0,  false, DcMode::Interpolate, 0.02,  70e6,   6000e6);
        add("bladerf", "bladeRF",                    28e6,  20e6,   0.80,  0.0005, 0.002,  0.0005, 0.05, false, DcMode::Interpolate, 0.02,  47e6,   6000e6);
        add("lime",    "LimeSDR",                    30e6,  20e6,   0.80,  0.0002, 0.0005, 0.0005, 0.05, false, DcMode::Interpolate, 0.02,  100e3,  3800e6);
        add("usrp",    "USRP (UHD)",                 40e6,  20e6,   0.80,  0.0015, 0.003,  0.0005, 0.05, false, DcMode::Interpolate, 0.02,  70e6,   6000e6);
        add("airspyhf", "Airspy HF+",                0.6e6, 0.768e6, 0.80, 0.001,  0.003,  0.002,  0.0,  false, DcMode::None,        0.0,   500,    260e6);
        add("rx888",   "RX-888 MkII",                8e6,   64e6,   0.75,  0.001,  0.003,  0.001,  0.0,  false, DcMode::Interpolate, 0.02,  10e3,   1750e6);
        t.back().directMaxHz = 32e6;   // half the 64 Msps ADC clock: the HF input covers 0 to this in one capture; above it the VHF tuner (8 MHz IF)
        add("generic", "Other radio",                2.4e6, 2.4e6,  0.70,  0.015,  0.020,  0.002,  0.0,  false, DcMode::Interpolate, 0.02,  1e6,    6000e6);
        for (auto& c : t) if (c.id == "bladerf") c.quickTune = true;   // the driver's scanBegin / retuneFast use libbladeRF's quick retune
        return t;
    }();
    return v;
}

const SweepCaps& sweepCapsById(const std::string& id) {
    for (const auto& c : allSweepCaps()) if (c.id == id) return c;
    return allSweepCaps().back();
}

SweepCaps sweepCapsForBoard(const std::string& boardIn, double maxRate) {
    std::string b;
    for (char c : boardIn) b += (char)std::tolower((unsigned char)c);
    auto has = [&](const char* s) { return b.find(s) != std::string::npos; };
    std::string id = "generic";
    if (has("hackrf")) id = "hackrf";
    else if (has("rtl")) id = "rtlsdr";
    else if (has("rx888")) id = "rx888";
    else if (has("airspyhf") || has("airspy hf")) id = "airspyhf";
    else if (has("airspy")) id = "airspy";
    else if (has("sdrplay") || has("rsp")) id = "sdrplay";
    else if (has("pluto")) id = "pluto";
    else if (has("blade")) id = "bladerf";
    else if (has("lime")) id = "lime";
    else if (has("usrp") || has("b2")) id = "usrp";
    SweepCaps c = sweepCapsById(id);
    if (maxRate > 0 && c.maxRateHz > maxRate) c.maxRateHz = maxRate;
    return c;
}

double estimateFullRangeSec(const SweepCaps& c, double spanHz, double dwellSec) {
    const double hopHz = c.maxRateHz * c.usableFrac * (1.0 - c.edgeOverlapFrac);
    if (!(hopHz > 0) || !(spanHz > 0)) return 0;
    const double hops = std::ceil(spanHz / hopHz);
    const double lat = c.hwSweep ? c.hwHopLatencySec : c.settleSec;
    return hops * (lat + std::max(dwellSec, c.minDwellSec));
}

}  // namespace fastscan
}  // namespace dect2
