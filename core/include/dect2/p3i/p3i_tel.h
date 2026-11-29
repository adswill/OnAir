// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i receiver telemetry, shared by the receiver and the UI. The aircraft are the ones that broadcast openly (P3i has no privacy flag).
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {

struct P3iTrackPoint { float lat = 0, lon = 0; };

struct P3iAircraft {
    uint32_t id = 0;                // 24 bit ICAO address
    int acTypeRaw = 0;              // the type byte as sent (the numbering is not public: shown raw)
    double lat = 0, lon = 0;
    int altM = 0;                   // GNSS altitude, metres
    float speedKt = 0, trackDeg = 0;
    bool hasRange = false; float distKm = 0, bearingDeg = 0;   // from the receiver position
    float levelDb = 0;              // level over the noise floor of the last packet
    uint32_t packets = 0;
    float ageSec = 0;
    std::vector<P3iTrackPoint> track;
};

struct P3iTelemetry {
    // the part every mode has (the engine copies it into RxTelemetry)
    uint64_t seq = 0;
    int state = 0;                  // 0 no signal, 1 syncs but no good packet lately, 2 receiving packets
    double cfoHz = 0;
    float snrDb = 0;
    bool dataValid = false;
    uint64_t blocksOk = 0, blocksBad = 0;   // good packets / syncs that failed the checks
    // this mode's own fields
    double timeSec = 0, inputRate = 0;
    float noiseDb = -120, levelDb = -120;
    uint64_t syncs = 0;
    bool refValid = false; double refLat = 0, refLon = 0;
    float maxRangeKm = 0;
    uint32_t aircraftCount = 0;
    std::vector<P3iAircraft> aircraft;     // most recently heard first
};

inline std::string p3iSummary(const P3iTelemetry& t) {
    char b[120];
    if (t.aircraftCount) { snprintf(b, sizeof b, "%u aircraft, %llu packets", t.aircraftCount, (unsigned long long)t.blocksOk); return b; }
    if (t.state >= 1) return "signal, no packet yet";
    return "listening on 869.525 MHz";
}

} // namespace dect2
