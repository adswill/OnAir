// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PACTOR-II (and PACTOR-III speed level 1, which is the same two-tone DBPSK rate 1/2 signal) data frames: channel coding and compression.
//
// Facts from the SCS technical descriptions "The PACTOR-2 Protocol" (1996), "The PACTOR-3 Protocol" (2004) and "PACTOR-2/3/4 Advanced Data
// Compression" (2018), all downloadable from https://www.scs-pactor.com: convolutional code K = 9, G1 = 111101011, G2 = 101110001, puncturing
// vectors 1 / 1 / 1011 / 10100110101011 (levels 1 .. 4), block interleaver with depth 16 / 8 / 4 / 2, packet = data field + status byte + CRC-16
// CCITT + 8 flush bits, 72 (standard cycle) or 320 (data cycle) pulses on each of the two tones, status byte with the packet counter and the
// data type (ASCII, Huffman, PMC German / English, normal or case-swapped), the 0x1D run-length code and the Huffman / PMC decoder tables.
//
// What the descriptions do not say (so it is an assumption, tried as a set of hypotheses): which end of a generator polynomial is the newest
// bit, the order of the bits of a byte, how the coded bits are dealt out over the pulses and the two tones, the phase-step labelling (natural
// or Gray), the CRC preset. `FrameHyp` names them; the default is the most usual choice of each.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 { namespace pactorhf {

struct FrameHyp {
    bool gray = true;        // phase-step labels: Gray (true) or natural binary (false)
    bool polyRev = false;    // generator polynomial written oldest-bit-first (true) or newest-bit-first (false)
    bool msbFirst = false;   // bits of a byte on the air: most significant first (true) or the least significant first (false)
    bool toneMajor = false;  // coded bits: both tones of a pulse in turn (false) or the first half of the packet on tone 0 (true)
    bool crcInv = false;     // CRC sent inverted
};

struct P2Level { int sl, order, bps, depth, punctLen; const char* punct; };
const P2Level& p2Level(int sl);          // sl 1 .. 4
inline int p2Pulses(bool dataMode) { return dataMode ? 320 : 72; }
int p2DataBytes(int sl, bool dataMode);  // 5 14 32 59 / 36 76 156 276
inline int p2Cycle(bool dataMode) { return dataMode ? 375 : 125; }   // pulses per ARQ cycle (1.25 s / 3.75 s)

enum DataType { kAscii = 0, kHuffman = 1, kHuffmanSwap = 2, kReserved = 3, kPmcDe = 4, kPmcDeSwap = 5, kPmcEn = 6, kPmcEnSwap = 7 };
const char* dataTypeName(int t);

struct P2Packet {
    bool ok = false;         // CRC matches
    int sl = 0;              // speed level 1 .. 4
    bool dataMode = false;   // long cycle
    uint8_t status = 0;
    int seq = 0;             // modulo-4 packet number (status bits 0, 1)
    int type = 0;            // DataType (bits 2 .. 4)
    bool longCycleWanted = false, changeover = false, qrt = false;   // bits 5, 6, 7
    int swapped = 0;         // the information of the two tones was exchanged (odd cycle)
    int startPulse = 0;      // where in the tone streams the data field begins
    std::vector<uint8_t> data;   // the data field as sent (still compressed)
    std::string text;        // decompressed
    int errors = 0;          // path metric of the Viterbi decoder (channel errors it corrected)
};

// ---- decompression (Huffman, PMC German / English, run-length 0x1D), per packet
std::string p2Decompress(const std::vector<uint8_t>& field, int type);
// the matching encoder (for the generator and the tests): `text` compressed with the given type, padded with IDLE to exactly `len` bytes;
// `used` (if given) receives how many characters of the text fit
std::vector<uint8_t> p2Compress(const std::string& text, int type, size_t len, size_t* used = nullptr);

// ---- channel coding
uint16_t crc16ccitt(const uint8_t* p, size_t n);
// the two tone streams (phase-step index per pulse) of one packet; `field` is the data field (exactly p2DataBytes)
void p2Encode(const std::vector<uint8_t>& field, uint8_t status, int sl, bool dataMode, const FrameHyp& h, std::vector<uint8_t> tone[2]);
// decode one packet from the two tone streams (each at least p2Pulses long); true when the CRC matches
bool p2Decode(const uint8_t* t0, const uint8_t* t1, int sl, bool dataMode, const FrameHyp& h, P2Packet& out);
// look for packets in whole streams: every start offset, the speed levels given by `levels` (bit n = level n+1), standard and data cycles.
// Packets are returned in time order; `maxOffsets` limits the starts tried (0 = a whole cycle).
std::vector<P2Packet> p2Scan(const std::vector<uint8_t>& t0, const std::vector<uint8_t>& t1, const FrameHyp& h, int levels = 15);

extern const uint16_t kHufTab[8382];
extern const uint16_t kRefTab[128];

}} // namespace dect2::pactorhf
