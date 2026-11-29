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

struct GenConfig {
    double rate = 8e6, centerHz = 2426e6, seconds = 1.0;
    double snrDb = 30;                 // carrier to noise in 1 MHz; >= 99: none
    double cfoHz = 0, clockPpm = 0, amp = 0.3;
    uint32_t seed = 1;
    int advChannel = 11, syncChannel = 10;   // RF channel indices (11: 2428 MHz, 10: 2424 MHz)
    double intervalSec = 0.02;
    uint8_t advA[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0xC6};
    uint32_t broadcastId = 0x0A1B2C;
    std::string name = "OnAir Auracast";
    bool publicAnn = true; int features = 0x06;   // standard + high quality, not encrypted
    int sid = 3, did = 0x123;
    uint32_t syncAa = 0x50655F2A, syncCrcInit = 0x1234AB;
    Base base;                          // filled by defaultBase() when subgroups is empty
    std::vector<uint8_t> bigInfo;       // the BIGInfo bytes (kBigInfoPlain / kBigInfoEncrypted long); default: 33 test bytes
};
Base defaultBase();
std::vector<uint8_t> airBits(const std::vector<uint8_t>& pdu, uint32_t aa, uint32_t crcInit, int channel);   // preamble, AA, whitened PDU + CRC (LSB first)
// The two PDUs the generator sends (for byte-exact checks)
std::vector<uint8_t> makeAuxAdv(const GenConfig& c);
std::vector<uint8_t> makeAuxSync(const GenConfig& c);
std::vector<cf32> makeCapture(const GenConfig& c);

} // namespace auracast
} // namespace dect2
