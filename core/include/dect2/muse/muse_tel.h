// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE receiver telemetry, shared by the receiver and the UI. The first members are copied into RxTelemetry: keep them and their meaning.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace dect2 {

struct MuseTelemetry {
    uint64_t seq = 0;
    int state = 0;               // 0 searching, 1 line sync (lines chained), 2 frames decoded (frame anchor and reference levels found)
    double cfoHz = 0;            // carrier offset from the centre of the input (not measured: 0)
    float snrDb = 0;             // picture quality indicator: 0 .. 40 from the share of missed lines and the level fit
    bool dataValid = false;      // pictures are coming out
    uint64_t blocksOk = 0, blocksBad = 0;   // frames decoded with the reference levels and frame pulses found / without

    uint64_t lines = 0, missed = 0, frames = 0, locks = 0, reanchors = 0;
    float syncQuality = 0;       // 0..1: share of lines that were found where expected
    double lineErrPpm = 0;       // tracked line period against 480 pixels at 16.2 MHz (includes the radio's clock error)
    bool levelsOk = false, pulseOk = false;
    int fieldMotion = -1;        // control signal of the last frame: motion information of field 0 (-1 unknown)
    double inputRate = 0;
    int audioMode = 0;           // sound found: 0 none, 1 mode A (4 ch, 32 kHz), 2 mode B (2 ch, 48 kHz)
    int audioChannels = 0, audioRate = 0;
    uint64_t audioErrors = 0;    // sound rows the BCH could not repair, plus lost blocks
};

inline std::string museSummary(const MuseTelemetry& t) {
    char b[200];
    if (t.state == 0) snprintf(b, sizeof b, "MUSE: no signal");
    else snprintf(b, sizeof b, "MUSE: %s  sync %.0f%%  line clock %+.0f ppm  frames ok %llu bad %llu", t.state == 2 ? "locked" : "line sync", t.syncQuality * 100, t.lineErrPpm,
                  (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    return b;
}

} // namespace dect2
