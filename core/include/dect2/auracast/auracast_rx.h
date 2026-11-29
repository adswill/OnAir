// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast (Bluetooth LE Audio broadcast) receiver: metadata of every broadcast heard in a wide capture.
//
// A capture of 8 Msps or more is channelised: every BLE channel (2 MHz apart) whose centre lies inside the window is mixed down, filtered,
// FM-demodulated (LE 1M PHY, GFSK, 1 Msym/s) and searched for the access addresses in use: the advertising address 0x8E89BED6 at first, and
// the periodic advertising train's address of each announcement as soon as its SyncInfo has been read. No hop timing is followed: the
// periodic packets are found on whichever channel of the window they arrive, and the RF channel index of the channel they were found on is
// the whitening index. Packets that pass the CRC-24 are decoded (auracast.h).
//
// Shown: broadcast ID, name, public or encrypted, program info, language, codec settings, number of BIS, presentation delay, SyncInfo and the
// BIGInfo bytes with its encrypted flag, RSSI. BIS audio is NOT received: following a BIG needs its channel selection and subevent timing
// (Core spec vol 6 part B), which this core does not implement, so audioStatus() says so in plain words. Encrypted broadcasts show
// their metadata only; nothing is ever decrypted.
//
// Written to the engine's contract: configure() once, feed() from the analysis thread (never blocks), the getters from the interface thread.
#pragma once
#include "dect2/auracast/auracast.h"
#include "dect2/common/ring.h"
#include <cstddef>
#include <cstdint>
#include <memory>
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
    bool audioReceived = false;            // always false in this core
    std::string audioStatus;               // "audio not received (...)"
};

class AuracastReceiver {
public:
    AuracastReceiver();
    ~AuracastReceiver();
    void configure(double inputRateHz, double centerHz);   // the capture: rate >= 8 Msps, RF centre in Hz
    void setSignalOffset(double hz);                       // a known error of the radio's centre: channels are mixed at their nominal frequency less this
    void reset();                                          // the demodulators and the sync addresses; the broadcast table stays
    void clearResults();
    void feed(const cf32* x, size_t n);
    std::vector<AuracastBroadcast> broadcasts() const;     // a copy, newest information
    uint64_t packetsGood() const;                          // extended PDUs that passed the CRC
    int channelsInWindow() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace dect2
