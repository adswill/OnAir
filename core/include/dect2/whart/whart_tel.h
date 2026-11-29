// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// WirelessHART monitor telemetry, shared by the receiver and the UI.
// The first members are copied into RxTelemetry (history plot, top bar): keep them and their meaning.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
namespace dect2 {
constexpr size_t kWhNetMax = 50;
constexpr size_t kWhDevMax = 400;
constexpr size_t kWhLogMax = 600;
constexpr int kWhChannels = 16;            // 802.15.4 channels 11 - 26 (index = channel - 11)

// One network (a network ID)
struct WhNetwork {
    uint16_t networkId = 0;
    int devices = 0;                       // devices heard in it
    uint64_t packets = 0;
    uint64_t perType[8] = {};              // by packet type (WhPduType values 0 - 7)
    uint32_t channelsSeen = 0;             // bit k: heard on channel 11 + k (a hopping network shows many)
    uint64_t adverts = 0;
    uint64_t lastAsn = 0;                  // from the last advertisement, 0 when none
    int joinControl = -1;
    uint16_t channelMap = 0;               // the advertised channel map (bit k: channel 11 + k)
    float rssi = -200;                     // dBFS of the last frame (the radio's level, not calibrated dBm)
    double firstSec = 0, lastSec = 0;
    int64_t lastWall = 0;
};
// One device (a nickname or an EUI-64 within a network)
struct WhDevice {
    std::string nickname;                  // "0xF980", "" when not heard
    std::string eui64;                     // "00:1B:1E:00:01:02:03:04", "" when not heard
    uint16_t networkId = 0;
    std::string role;                      // "gateway / manager" (nickname 0xF980 .. 0xF981), "device"
    int channel = 0;                       // the channel of the last frame (11 - 26)
    bool joined = false;                   // sent under the network key
    float rssi = -200;
    uint64_t packets = 0;
    double firstSec = 0, lastSec = 0;
    int64_t lastWall = 0;
    std::string last;                      // the last frame's one-line summary
    int nickNum = -1;                      // the nickname as a number (-1 none)
    uint64_t euiNum = 0;                   // the EUI-64 as a number (0 none)
};
struct WhFrame {
    int64_t wallTime = 0;
    double sec = 0;
    int channel = 0;                       // 11 - 26, 0 unknown
    uint16_t networkId = 0;
    std::string type;                      // ACK, Advertise, Keep-Alive, Disconnect, Data
    std::string priority;
    std::string src, dst;
    int len = 0;                           // PSDU bytes, FCS included
    float rssi = -200;
    int seq = 0;                           // the DLPDU sequence number (the ASN's low byte)
    std::string info;
};
struct WhartTelemetry {
    uint64_t seq = 0;
    int state = 0;                         // 0 nothing heard, 1 WirelessHART frames heard in the last seconds
    double cfoHz = 0;                      // 0 (the channel receivers do not report one here)
    float snrDb = 0;                       // not measured: 0
    float levelDb = -200;                  // input level, dBFS
    bool dataValid = false;
    uint64_t blocksOk = 0;                 // WirelessHART frames
    uint64_t blocksBad = 0;                // 802.15.4 frames with a good FCS that are not WirelessHART (Zigbee, Thread, ISA100.11a and the rest)
    // details
    double timeSec = 0, inputRate = 0;
    int channelsListened = 0;              // channels of the window being decoded
    uint32_t channelMask = 0;              // bit k: channel 11 + k is inside the window
    uint64_t perType[8] = {};
    uint64_t perChannel[kWhChannels] = {}; // WirelessHART frames by channel 11 - 26
    uint64_t otherPerChannel[kWhChannels] = {};   // other 802.15.4 frames by channel
    uint64_t adverts = 0, joinKeyFrames = 0;
    float pps = 0;
    std::vector<float> ppsHist;
    std::vector<WhNetwork> networks;       // most recently heard first
    std::vector<WhDevice> devices;         // most recently heard first: the last-heard table
    std::vector<WhFrame> log;              // newest first, at most kWhLogMax
};
inline std::string whartSummary(const WhartTelemetry& t) {
    char b[160];
    if (t.blocksOk == 0) {
        snprintf(b, sizeof b, "listening on %d channels", t.channelsListened);
        return b;
    }
    snprintf(b, sizeof b, "%zu networks, %zu devices, %llu frames", t.networks.size(), t.devices.size(), (unsigned long long)t.blocksOk);
    return b;
}
} // namespace dect2
