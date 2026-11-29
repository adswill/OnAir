// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast (Bluetooth LE Audio broadcast) receiver: metadata of every broadcast heard in a wide capture.
//
// A capture of 8 Msps or more is channelised: every BLE channel (2 MHz apart) whose centre lies inside the window is mixed down, filtered,
// FM-demodulated (LE 1M PHY, GFSK, 1 Msym/s) and searched for the access addresses in use: the advertising address 0x8E89BED6 at first, and
// the periodic advertising train's address of each announcement as soon as its SyncInfo has been read. The announcement and periodic packets need no hop timing: they
// are found on whichever channel of the window they arrive, and the RF channel index of the channel they were found on is
// the whitening index. Packets that pass the CRC-24 are decoded (auracast.h).
//
// Shown: broadcast ID, name, public or encrypted, program info, language, codec settings, number of BIS, presentation delay, SyncInfo and the
// BIGInfo bytes with its encrypted flag, RSSI.
//
// The BIG is followed from its BIGInfo: every BIS PDU is predicted from the BIG anchor, the BIS access address, channel selection #2 and the
// subevent layout, demodulated from the window (only channels inside the capture can be heard), CRC-checked and de-duplicated by payload
// counter (repeated and pre-transmitted copies), and the ISOAL gives back the SDUs (takeSdus). The SDUs are the LC3 frames (or whatever the
// BIG carries); LC3 frames are decoded when the user has installed liblc3 (takeAudio), else audioStatus() says so in plain words. Encrypted broadcasts show their metadata only;
// their BIS PDUs are counted, and decrypted only with a Broadcast Code the user typed in (setBroadcastCode).
//
// Written to the engine's contract: configure() once, feed() from the analysis thread (never blocks), the getters from the interface thread.
#pragma once
#include "dect2/auracast/auracast.h"
#include "dect2/auracast/auracast_isoal.h"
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

// One SDU of a BIS (an LC3 frame, or a group of frames, as the BIG carries it)
struct AuracastSdu {
    int broadcast = -1;                    // index into broadcasts()
    int bis = 0;                           // BIS number 1..31
    uint64_t index = 0, counter = 0;       // unframed: SDU number; framed: number from the first SDU seen. counter: payload counter of its first PDU
    int timeOffsetUs = -1;                 // framed BIGs only
    double timeSec = 0;                    // capture time when it was completed
    std::vector<uint8_t> data;
};

class AuracastReceiver {
public:
    AuracastReceiver();
    ~AuracastReceiver();
    void configure(double inputRateHz, double centerHz);   // the capture: rate >= 8 Msps, RF centre in Hz
    void setSignalOffset(double hz);                       // a known error of the radio's centre: channels are mixed at their nominal frequency less this
    // The Broadcast Code (up to 16 characters, as the broadcaster's owner knows it) of the encrypted broadcast with this ID. An empty code forgets it.
    // Without a code an encrypted BIG stays metadata only; with a wrong one every BIS PDU fails its MIC and is counted in bisMicFailures. false when longer than 16 octets.
    bool setBroadcastCode(uint32_t broadcastId, const std::string& code);
    void reset();                                          // the demodulators and the sync addresses; the broadcast table stays
    void clearResults();
    void feed(const cf32* x, size_t n);
    std::vector<AuracastBroadcast> broadcasts() const;     // a copy, newest information
    std::vector<AuracastSdu> takeSdus();                   // the SDUs completed since the last call, oldest first
    // LC3 sound of one BIS of broadcast number `broadcast` (index into broadcasts()): float PCM, interleaved when the BIS carries more than one channel
    // (audioChannels), appended to out since the last call. rateHz is the sample rate. false when there is none (no library, not LC3, nothing new).
    bool takeAudio(int broadcast, int bis, std::vector<float>& out, int& rateHz);
    int audioChannels(int broadcast, int bis) const;       // channels in the PCM of that BIS (0 when it has no audio stream)
    uint64_t packetsGood() const;                          // extended PDUs that passed the CRC
    int channelsInWindow() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace dect2
