// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS telemetry, shared by the receiver and the UI. The first members are copied into RxTelemetry (history plot, top bar).
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {

constexpr size_t kLrfhssPacketsMax = 100;
constexpr size_t kLrfhssHist = 120;

struct LrfhssPacketRow {
    int64_t utc = 0;
    double timeSec = 0;
    double freqHz = 0;           // header carrier relative to the dial
    float levelDb = 0;           // tone level re full scale
    int seqId = 0, cr = 0, grid = 0, headers = 0, len = 0, ocwKhz = 0, hopCount = 0;
    std::string hops;            // channel indices of the hops, e.g. "12 40 7 ..."
    bool lorawan = false;
    int mtype = -1, fport = -1;
    uint32_t devAddr = 0;
    uint16_t fcnt = 0;
    std::string summary, hex;    // payload stays encrypted
};

struct LrfhssTelemetry {
    uint64_t seq = 0;
    int state = 0;
    double cfoHz = 0;
    float snrDb = 0, levelDb = -200;
    bool dataValid = false;
    uint64_t blocksOk = 0, blocksBad = 0;   // packets with good CRC-16; headers heard whose payload failed
    double timeSec = 0, inputRate = 0;
    int ocwKhz = 0;              // setting (0 automatic)
    std::vector<LrfhssPacketRow> packets;   // newest first
    std::vector<float> levelHist;
};

inline std::string lrfhssSummary(const LrfhssTelemetry& t) {
    char b[160];
    if (t.state == 0) return "LR-FHSS: no packet yet";
    snprintf(b, sizeof b, "LR-FHSS: %llu packets, %llu failed", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    return b;
}

} // namespace dect2
