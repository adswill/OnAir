// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MOBITEX telemetry, shared by the receiver and the UI. The first members are copied into RxTelemetry (top bar).
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {

constexpr size_t kMobitexFramesMax = 100;
constexpr size_t kMobitexHist = 120;

struct MobitexFrameRow {
    int64_t utc = 0;           // when it was received
    double timeSec = 0;
    uint16_t sync = 0;         // the sync word the frame came with (learned from the signal)
    int base = 0, blocks = 0, crcOk = 0;
    std::string hex, ascii;    // the data of all blocks as decoded (a block with a bad CRC included)
};

struct MobitexTelemetry {
    uint64_t seq = 0;
    int state = 0;             // 0 nothing heard, 1 blocks decoded
    float levelDb = -200;
    bool dataValid = false;
    uint64_t blocksOk = 0;     // blocks whose CRC-16 checked out
    uint64_t blocksBad = 0;
    double timeSec = 0, inputRate = 0;
    double cfoHz = 0;          // not measured yet (stays 0), kept so the generic telemetry copy compiles
    float snrDb = 0;           // not measured yet (stays 0)
    std::vector<MobitexFrameRow> frames;   // newest first
    std::vector<uint16_t> learned;         // sync words seen in good frames
    std::vector<float> levelHist;
};

inline std::string mobitexSummary(const MobitexTelemetry& t) {
    char b[200];
    if (t.state == 0) return "MOBITEX: no frame yet";
    const MobitexFrameRow* g = t.frames.empty() ? nullptr : &t.frames[0];
    if (g) snprintf(b, sizeof b, "MOBITEX: %llu blocks ok, base %d, %zu sync words", (unsigned long long)t.blocksOk, g->base, t.learned.size());
    else snprintf(b, sizeof b, "MOBITEX: %llu blocks ok", (unsigned long long)t.blocksOk);
    return b;
}

} // namespace dect2
