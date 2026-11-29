// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast (Bluetooth LE Audio broadcast) telemetry, shared by the receiver and the interface: the broadcasts heard and what is known of each.
#pragma once
#include "dect2/auracast/auracast.h"
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {

struct AuracastBroadcast {
    uint8_t advA[6] = {}; int sid = -1;
    std::string address;                   // "C6:55:44:33:22:11"
    bool hasId = false; uint32_t broadcastId = 0;
    std::string name;
    bool hasPublic = false; bool encrypted = false; bool standardQuality = false, highQuality = false;
    std::string programInfo, language;
    bool hasBase = false; auracast::Base base;
    int codingFormat = 0xFF, samplingHz = 0, octets = 0; double frameMs = 0; int numBis = 0, presentationDelayUs = 0;
    bool hasSync = false; auracast::SyncInfo sync;
    bool hasBig = false; bool bigEncrypted = false; std::vector<uint8_t> bigInfo;
    float rssiDbfs = -200;
    int channel = -1;                      // RF channel index the announcement was heard on
    double firstSec = 0, lastSec = 0;
    int announcements = 0, periodics = 0;  // packets decoded
    int bigPhy = -1;                       // from the BIGInfo: 0 LE 1M (followed), 1 LE 2M, 2 LE Coded (not followed)
    bool bigLocked = false;                // the BIS timing is locked and PDUs are being received
    uint64_t bisPdus = 0, bisSdus = 0, bisLostSdus = 0;
    uint64_t bisSlotsHeard = 0, bisSlotsOutOfWindow = 0;   // subevents the receiver tried, and those whose channel is outside the capture
    bool keyKnown = false;                 // encrypted BIG: a Broadcast Code was given and the Group Session Key derived
    uint64_t bisMicFailures = 0;           // encrypted BIS PDUs whose MIC did not match (wrong Broadcast Code, or damaged)
    bool audioReceived = false;            // LC3 sound decoded (needs liblc3 installed by the user, auracast_lc3.h)
    uint64_t audioFrames = 0, audioConcealed = 0;   // LC3 frames decoded, and lost ones concealed
    std::string audioStatus;               // "audio not received (...)" or what is playing
    uint64_t controlPdus = 0;              // BIG Control PDUs heard (unencrypted BIGs)
    uint64_t chMapUpdates = 0;             // BIG_CHANNEL_MAP_IND applied at its instant
    bool bigTerminated = false; int bigTerminateReason = 0;   // BIG_TERMINATE_IND reached its instant: the BIG is no longer followed (Controller error code)
};

struct AuracastTelemetry {
    uint64_t seq = 0;
    int state = 0;               // 0 nothing heard, 1 broadcasts heard
    double cfoHz = 0;
    float snrDb = 0;
    float levelDb = -200;        // the strongest broadcast, dB re full scale
    bool dataValid = false;
    uint64_t blocksOk = 0, blocksBad = 0;   // extended PDUs that passed the CRC (the failed ones are not counted: blocksBad stays 0)
    double timeSec = 0, inputRate = 0;
    int channelsListened = 0;
    std::vector<AuracastBroadcast> broadcasts;
};

inline std::string auracastSummary(const AuracastTelemetry& t) {
    char b[160];
    if (t.state == 0) return "Auracast: no broadcast yet";
    snprintf(b, sizeof b, "Auracast: %d broadcast%s on %d channels", (int)t.broadcasts.size(), t.broadcasts.size() == 1 ? "" : "s", t.channelsListened);
    return b;
}

} // namespace dect2
