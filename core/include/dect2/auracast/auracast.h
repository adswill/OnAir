// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast (Bluetooth LE Audio broadcast): the extended advertising and periodic advertising packets that announce a broadcast, and the
// Broadcast Audio Source Endpoint (BASE) they carry. Receive side parsing plus the builders the test signal uses.
// Built from the Bluetooth Core Specification (extended header, AuxPtr, SyncInfo) and the Basic Audio Profile / Public Broadcast Profile
// (UUIDs 0x1851 BASE, 0x1852 Broadcast Audio Announcement, 0x1856 Public Broadcast Announcement, AD type 0x30 Broadcast Name).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace auracast {

constexpr int kUuidBase = 0x1851, kUuidBroadcastAudio = 0x1852, kUuidPublic = 0x1856;
constexpr int kAdBroadcastName = 0x30, kAdBigInfo = 0x2C;
constexpr size_t kBigInfoPlain = 33, kBigInfoEncrypted = 57;   // the BIGInfo length says whether the BIG is encrypted

struct AuxPtr { int channel = -1; bool us300 = false; int offsetUnits = 0; int phy = 0; double offsetUs() const { return offsetUnits * (us300 ? 300.0 : 30.0); } };
struct SyncInfo {
    int offsetUnits = 0; bool us300 = false; int intervalUnits = 0;     // packet offset (30 or 300 us units), interval (1.25 ms units)
    uint8_t chMap[5] = {}; int sca = 0;
    uint32_t aa = 0, crcInit = 0; int eventCounter = 0;
    double intervalMs() const { return intervalUnits * 1.25; }
    int usedChannels() const;
};
bool parseSyncInfo(const uint8_t* d, size_t n, SyncInfo& o);          // 18 bytes
void buildSyncInfo(const SyncInfo& s, std::vector<uint8_t>& out);

// One extended-advertising PDU (ADV_EXT_IND / AUX_ADV_IND / AUX_SYNC_IND share the layout), header included in pdu
struct ExtPdu {
    int advMode = -1;
    bool hasAdvA = false; uint8_t advA[6] = {};
    int did = -1, sid = -1;
    bool hasAux = false; AuxPtr aux;
    bool hasSync = false; SyncInfo sync;
    int txPower = 127;
    std::vector<uint8_t> acad;       // additional controller advertising data (AD structures): BIGInfo lives here
    std::vector<uint8_t> data;       // AD structures
};
bool parseExt(const uint8_t* pdu, size_t n, ExtPdu& o);                // n = 2 + length; false when not an extended PDU or malformed
std::vector<uint8_t> buildExt(const ExtPdu& e);                        // sets whichever fields hasAdvA / sid / hasAux / hasSync / txPower / acad say

// Language, program info and codec settings of one subgroup (BASE)
struct BaseSubgroup {
    int numBis = 0;
    int codingFormat = 0xFF; int companyId = 0, vendorCodec = 0;        // 0x06 = LC3
    int samplingHz = 0; double frameMs = 0; int octets = 0, framesPerSdu = 1; uint32_t chanAlloc = 0; bool hasChanAlloc = false;
    std::string programInfo, language;                                  // language: ISO 639-3, e.g. "eng"
    int streamingContexts = -1;
    std::vector<int> bisIndex;
    std::vector<uint32_t> bisChanAlloc;                                 // per BIS (0 when none)
};
struct Base {
    int presentationDelayUs = 0;
    std::vector<BaseSubgroup> subgroups;
    int numBis() const { int n = 0; for (auto& s : subgroups) n += s.numBis; return n; }
};
bool parseBase(const uint8_t* d, size_t n, Base& o);                   // the service data after UUID 0x1851
std::vector<uint8_t> buildBase(const Base& b);

// The advertising data of the announcement and the periodic train
struct Announce {
    bool hasId = false; uint32_t broadcastId = 0;
    bool hasPublic = false; int features = 0; bool encrypted = false; bool standardQuality = false, highQuality = false;
    std::string name;
    std::string metaProgram, metaLanguage;                              // from the Public Broadcast Announcement's metadata
    bool hasBase = false; Base base;
    bool hasBig = false; bool bigEncrypted = false; std::vector<uint8_t> bigInfo;
};
void parseAnnounce(const std::vector<uint8_t>& ad, Announce& o);       // AD structures of data, merged into o
void parseAcad(const std::vector<uint8_t>& acad, Announce& o);

std::vector<uint8_t> adStruct(int type, const std::vector<uint8_t>& v);
std::vector<uint8_t> adAnnouncement(uint32_t broadcastId, bool publicAnn, int features, const std::string& name);
std::vector<uint8_t> adBase(const Base& b);

// The BIGInfo (Core spec vol 6 part B 4.4.6.11): 33 octets, 57 when encrypted (GIV and GSKD follow). Bit fields are packed least significant bit first.
struct BigInfo {
    int offset = 0; bool offsetUnits300 = false;       // BIG_Offset in units of 30 us, or 300 us
    int isoIntervalUnits = 0;                          // x 1.25 ms
    int numBis = 0, nse = 0, bn = 0, subInterval = 0, pto = 0, bisSpacing = 0, irc = 0, maxPdu = 0;   // sub interval and spacing in us
    uint32_t seedAa = 0; int sduInterval = 0, maxSdu = 0; uint16_t baseCrcInit = 0;
    uint64_t chMap = 0; int phy = 0; uint64_t payloadCount = 0; bool framed = false;   // chMap: 37 bits, bit n = channel n used
    bool encrypted = false; uint8_t giv[8] = {}, gskd[16] = {};
    double isoIntervalUs() const { return isoIntervalUnits * 1250.0; }
    double offsetUs() const { return offset * (offsetUnits300 ? 300.0 : 30.0); }
};
bool parseBigInfo(const uint8_t* d, size_t n, BigInfo& o);   // false unless n is 33 or 57
std::vector<uint8_t> buildBigInfo(const BigInfo& b);
const char* samplingName(int idx);   // 1..13 -> "16 kHz" ...
int samplingHzOf(int idx);

} // namespace auracast
} // namespace dect2
