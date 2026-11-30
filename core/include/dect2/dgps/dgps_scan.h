// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DGPS band scan: the channel plan (283.5 to 325 kHz in 0.5 kHz steps), the dwell on each channel and the list of stations heard.
// Pure logic, no GUI and no receiver: app/dgps/dgps_ui.cpp steps the radio and feeds the list.
#pragma once
#include <cmath>
#include <vector>

namespace dect2::dgps::scan {

struct Plan {
    double loKhz = 283.5, hiKhz = 325.0, stepKhz = 0.5;
    // A frame is up to 31 data words plus the 2-word header: 33 x 30 bits is about 5 s at 200 bit/s. The dwell covers the bit sync and a whole frame.
    double dwellSec = 6.0;
};

inline bool valid(const Plan& p) { return p.stepKhz > 0 && p.hiKhz >= p.loKhz && p.dwellSec > 0; }

// Channels from lo to hi, both ends included (0 for a plan that cannot run)
inline int stepCount(const Plan& p) {
    if (!valid(p)) return 0;
    return (int)std::floor((p.hiKhz - p.loKhz) / p.stepKhz + 1e-6) + 1;
}

// Centre of channel i in kHz
inline double channelKhz(const Plan& p, int i) { return p.loKhz + i * p.stepKhz; }

// The channel after i, wrapping back to the bottom of the band
inline int nextStep(int i, int count) { return count > 0 ? (i + 1) % count : 0; }

// True once the dwell that began at startSec has lasted dwellSec
inline bool dwellDone(double startSec, double nowSec, double dwellSec) { return nowSec - startSec >= dwellSec; }

// The beacon's frequency: the channel it was heard on plus the carrier offset measured there (the offset is from the nominal frequency)
inline double beaconKhz(double channelKhz, double cfoHz) { return channelKhz + cfoHz / 1000.0; }

struct Heard {
    int stationId = 0;
    double khz = 0;             // frequency of the strongest hearing
    float levelDb = -200;       // strongest hearing, dBFS
    int bitRate = 0;            // bit rate of the strongest hearing
    int hits = 0;              // dwells that heard the station
    long long lastUnix = 0;     // last time it was heard (UTC seconds)
};

// One row per station. A later hearing counts as a hit and sets the last-heard time; a stronger one also moves the frequency, level and bit rate.
inline void noteHeard(std::vector<Heard>& list, int stationId, double khz, float levelDb, int bitRate, long long unixTime) {
    for (Heard& h : list) {
        if (h.stationId != stationId) continue;
        h.hits++;
        h.lastUnix = unixTime;
        if (levelDb > h.levelDb) { h.levelDb = levelDb; h.khz = khz; h.bitRate = bitRate; }
        return;
    }
    Heard h;
    h.stationId = stationId; h.khz = khz; h.levelDb = levelDb; h.bitRate = bitRate; h.hits = 1; h.lastUnix = unixTime;
    list.push_back(h);
}

}  // namespace dect2::dgps::scan
