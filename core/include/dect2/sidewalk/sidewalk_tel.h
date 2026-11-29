// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Amazon Sidewalk (sub-GHz FSK) telemetry, shared by the receiver and the UI. Payloads are encrypted: metadata only.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {

constexpr size_t kSidewalkPacketsMax = 100;
constexpr size_t kSidewalkEventsMax = 60;
constexpr size_t kSidewalkHist = 120;

struct SidewalkPacketRow {
    int64_t utc = 0;
    double timeSec = 0;
    int channel = -1;          // grid channel 0..128 (-1 when the centre frequency is unknown)
    double chanMhz = 0;
    float rssiDb = -200;       // burst power, dB re full scale
    float cfoHz = 0;
    std::string kind;          // "beacon", "data", "network data", "ack"
    bool beacon = false;
    uint64_t gwId = 0, panId = 0;       // beacon
    uint32_t hopSeed = 0; int hopSeq = 0;
    bool hasAddr = false;
    uint64_t src = 0, dst = 0; int srcFmt = 0, dstFmt = 0;   // formats: 0 cloud, 1 global device id
    uint32_t seqNum = 0; int payloadLen = 0;
    int crcVariant = 0;
};
struct SidewalkEvent { int64_t utc = 0; double timeSec = 0; std::string text; };

struct SidewalkTelemetry {
    uint64_t seq = 0;
    int state = 0;               // 0 nothing heard, 1 packets decoded
    double cfoHz = 0;
    float snrDb = 0;
    float levelDb = -200;
    bool dataValid = false;
    uint64_t blocksOk = 0, blocksBad = 0;
    double timeSec = 0, inputRate = 0;
    int channelsListened = 0;
    std::vector<uint32_t> perChannel;     // packets per listened channel
    std::vector<int> channelIds;          // grid channel of each entry (-1 unknown)
    std::vector<SidewalkPacketRow> packets;   // newest first
    std::vector<SidewalkEvent> events;
    std::vector<float> levelHist;
};

inline std::string sidewalkSummary(const SidewalkTelemetry& t) {
    char b[160];
    if (t.state == 0) return "Sidewalk: no packet yet";
    snprintf(b, sizeof b, "Sidewalk: %llu packets on %d channels", (unsigned long long)t.blocksOk, t.channelsListened);
    return b;
}

} // namespace dect2
