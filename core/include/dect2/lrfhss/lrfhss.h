// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS (LoRa long-range frequency-hopping spread spectrum; LoRaWAN EU868 DR8-DR11, US915 DR5-DR6). Published figures used: GMSK (BT 1) at
// 488.28125 bit/s (2.048 ms), header hop 114 symbols (233.472 ms: 32-bit sync word 0x2C0F7995 + 82 coded header bits), payload hop 50 symbols
// (102.4 ms), header replicas 1-4, coding rate 1/3 and 2/3 (K=7 convolutional), hop grid 3.90625 kHz or 25.390625 kHz, operating channel width
// 137 / 336 / 1523 kHz, hop pattern chosen by a 9-bit sequence id sent in the header. NOT public enough to reproduce bit for bit, so this is OnAir's
// own reading (see docs when wired): header field layout, CRC-8, puncturing, whitening, interleaver, the hop-sequence generator and the 6.8 ms gap.
// A transmitter and receiver built here agree with each other; interoperability with over-the-air packets is unverified.
#pragma once
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace lrfhss {

constexpr double kSymRate = 488.28125;            // symbols per second (2.048 ms)
constexpr int kHdrSyms = 114, kPayHopSyms = 50, kSyncBits = 32;
constexpr double kGapSyms = 6.8 / 2.048;          // pause between hops (symbols)
constexpr uint32_t kSyncWord = 0x2C0F7995u;

struct Params {
    int cr = 0;               // 0: 1/3, 1: 2/3
    int grid = 0;             // 0: 3.90625 kHz, 1: 25.390625 kHz
    int ocwKhz = 137;         // 137, 336 or 1523
    int headers = 3;          // header replicas 1..4
    int seqId = 0;            // 0..511
};
double gridHz(int grid);
int channelCount(int ocwKhz, int grid);
std::vector<int> hopChannels(int seqId, int nChan, int nHops);   // channel index of every hop (header replicas first)
int fragmentCount(int phyLen, int cr);                            // payload hops for a PHY payload of phyLen bytes

struct Header { int len = 0, cr = 0, grid = 0, hop = 1, seqId = 0, idx = 0, count = 1; };
std::vector<uint8_t> encodeHeaderBits(const Header& h);           // 114 symbols: sync word + coded header
bool decodeHeader(const float* llr82, Header& h);                 // llr > 0 favours bit 0; false: CRC / reserved bits wrong
std::vector<uint8_t> encodePayload(const std::vector<uint8_t>& phy, int cr);   // fragmentCount * 50 symbols
// llr: fragmentCount*50 values in transmit order (llr > 0 favours 0). false: CRC-16 wrong
bool decodePayload(const std::vector<float>& llr, int len, int cr, std::vector<uint8_t>& phy);

// Test signal: one packet added into buf (sample rate fs) from sample `start`; the carrier sits `cfoHz` off, amplitude `amp` (rms of the tone)
void addPacket(std::vector<std::complex<float>>& buf, double fs, double start, const Params& p, const std::vector<uint8_t>& phy, double cfoHz, float amp);
double packetSeconds(const Params& p, int phyLen);

} // namespace lrfhss
} // namespace dect2
