// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast test signal: a wide capture holding one broadcast's AUX_ADV_IND (advertising access address, on one data channel index) and its
// periodic AUX_SYNC_IND (the SyncInfo's access address and CRC init, on another), repeated every advertising interval. Nothing is
// transmitted: the samples only exist in memory.
#pragma once
#include "dect2/auracast/auracast.h"
#include "dect2/common/ring.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace auracast {

// A full BIG on top of the announcement: BIS PDUs of every BIS on the channels CSA #2 picks, timed from the BIGInfo's anchor, with SDUs from testSdu().
struct BigGen {
    bool on = false;
    BigInfo info;                       // numBis, nse, bn, subInterval, pto, bisSpacing, irc, maxPdu, isoIntervalUnits, seedAa, baseCrcInit, chMap (37 bits), framed, sduInterval (us), maxSdu, phy 0 (LE 1M) or 1 (LE 2M: 2 Msym/s, two-octet preamble)
    uint64_t firstEvent = 100;          // bigEventCounter of the first event; bisPayloadCounter = event x BN
    double startSec = 0.0125;           // anchor of that first event
    int sduLen = 50, sduJitter = 0;     // SDU length: sduLen + (index x 5 + bis) % (sduJitter + 1)
    bool force300 = false;              // always describe the offset in 300 us units (the receiver must search the unit)
    std::string broadcastCode;          // info.encrypted: the Broadcast Code the PDUs are encrypted with (info.giv / info.gskd are the BIGInfo's)
    int dropPct = 0;                    // percent of BIS PDUs not sent (fixed pattern), to test the repeated transmissions
    // BIG Control PDUs (unencrypted BIGs only), each sent in 6 consecutive events starting at the given event; the instant is that event + ctrlLead
    uint64_t chMapEvent = 0;            // first event of a BIG_CHANNEL_MAP_IND (0: none); from the instant on the BIG uses chMapNew
    uint64_t chMapNew = 0;              // new channel map (37 bits)
    uint64_t terminateEvent = 0;        // first event of a BIG_TERMINATE_IND (0: none); no event is sent from the instant on
    uint8_t terminateReason = 0x16;     // Controller error code carried (0x16: connection terminated by local host)
    int ctrlLead = 8;                   // instant = first event + ctrlLead (at least 6)
};
struct GenConfig {
    double rate = 8e6, centerHz = 2426e6, seconds = 1.0;
    double snrDb = 30;                 // carrier to noise in 1 MHz; >= 99: none
    double cfoHz = 0, clockPpm = 0, amp = 0.3;
    uint32_t seed = 1;
    int advChannel = 11, syncChannel = 10;   // RF channel indices (11: 2428 MHz, 10: 2424 MHz)
    double intervalSec = 0.02;
    uint8_t advA[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0xC6};
    uint32_t broadcastId = 0x0A1B2C;
    std::string name = "OnAir SDR Auracast";
    bool publicAnn = true; int features = 0x06;   // standard + high quality, not encrypted
    int sid = 3, did = 0x123;
    uint32_t syncAa = 0x50655F2A, syncCrcInit = 0x1234AB;
    Base base;                          // filled by defaultBase() when subgroups is empty
    std::vector<uint8_t> bigInfo;       // the BIGInfo bytes (kBigInfoPlain / kBigInfoEncrypted long); default: 33 test bytes (ignored when big.on)
    BigGen big;
};
// The SDU number idx of BIS n (deterministic: the loopback test compares the received SDUs with it)
std::vector<uint8_t> testSdu(int bis, uint64_t idx, const GenConfig& c);
// The BIGInfo carried by a periodic packet that starts at tSec (offset to the next anchor, payload counter of that event)
BigInfo bigInfoAt(const GenConfig& c, double tSec);
Base defaultBase();
std::vector<uint8_t> airBits(const std::vector<uint8_t>& pdu, uint32_t aa, uint32_t crcInit, int channel, int phy = 0);   // preamble, AA, whitened PDU + CRC (LSB first)
// The two PDUs the generator sends (for byte-exact checks)
std::vector<uint8_t> makeAuxAdv(const GenConfig& c);
std::vector<uint8_t> makeAuxSync(const GenConfig& c);
std::vector<cf32> makeCapture(const GenConfig& c);

} // namespace auracast
} // namespace dect2
