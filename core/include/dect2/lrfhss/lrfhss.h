// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS (LoRa long-range frequency-hopping spread spectrum; LoRaWAN EU868 DR8-DR11 with 137 / 336 kHz channels, US915 DR5-DR6 with 1523 kHz channels).
// GMSK (BT 1) at 488.28125 bit/s (2.048 ms), header hop 114 symbols (2 guard bits, 40 + 40 coded header bits around the 32-bit sync word 0x2C0F7995),
// payload hops of 48 coded bits + 2 guard bits, header replicas 1-4 (countdown field), coding rate 1/3, 2/3, 1/2, 5/6, hop grid 3.90625 kHz or 25.390625 kHz.
// The frame, CRCs, whitening, convolutional codes, puncturing, interleavers, header layout and hop-sequence generator are Semtech's published ones
// (sx126x_driver / lr_fhss_mac.c, credited in tools/credits_data.tsv). The pause between two hops (kGapSyms, 6.8 ms) is NOT in that source and is
// OnAir's reading; the receiver finds every fragment start by searching, so it does not depend on it.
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
    int cr = 0;               // 0: 1/3, 1: 2/3, 2: 1/2, 3: 5/6
    int grid = 0;             // 0: 3.90625 kHz, 1: 25.390625 kHz (only with 723 kHz or wider)
    int ocwKhz = 137;         // operating channel width: 137, 336, 1523 (any of the ten Semtech widths is mapped to the nearest)
    int headers = 3;          // header replicas 1..4
    int seqId = 0;            // hop sequence id, taken modulo the number valid for this width and grid
    int deviceOffset = 0;     // transmitter sub-grid offset in 488.28125 Hz steps (-4..3 on the 3.9 kHz grid)
};
double gridHz(int grid);
int ocwToBw(int ocwKhz);                     // bandwidth code 0..9
int bwToOcwKhz(int bw);
int channelCount(int bw, int grid);          // n_grid of the specification
int hopSequenceCount(int bw, int grid);      // 384 or 512
// LFSR hop positions 0..n_grid-1: output number 3-idx belongs to the header with countdown idx, output number 4+f to payload fragment f
std::vector<int> hopChannels(int bw, int grid, int seqId, int nOutputs);
double hopOffsetHz(int bw, int grid, int nGrid, int n, int deviceOffset);   // carrier of that position relative to the centre
// every other header (countdown odd) is sent 244.140625 Hz higher
int fragmentCount(int phyLen, int cr);
int fragmentSymbols(int f, int phyLen, int cr);   // 50, the last one shorter
int payloadSymbols(int phyLen, int cr);

struct Header { int len = 0, cr = 0, grid = 0, hop = 1, bw = 2, seqId = 0, idx = 0, count = 1; };   // idx: headers still to come after this one
std::vector<uint8_t> encodeHeaderBits(const Header& h);           // 114 symbols: guard, 40 coded bits, sync word, 40 coded bits
bool decodeHeader(const float* llr114, Header& h);                // llr > 0 favours bit 0; false: CRC-8 / reserved bits wrong
std::vector<uint8_t> encodePayload(const std::vector<uint8_t>& phy, int cr);   // payloadSymbols symbols, fragments of 2 guard + up to 48 bits
// llr: payloadSymbols values in transmit order (llr > 0 favours 0). false: CRC-16 wrong
bool decodePayload(const std::vector<float>& llr, int len, int cr, std::vector<uint8_t>& phy);

// Test signal: one packet added into buf (sample rate fs) from sample `start`; the carrier sits `cfoHz` off, amplitude `amp` (rms of the tone)
void addPacket(std::vector<std::complex<float>>& buf, double fs, double start, const Params& p, const std::vector<uint8_t>& phy, double cfoHz, float amp, double ppm = 0);
double packetSeconds(const Params& p, int phyLen);

} // namespace lrfhss
} // namespace dect2
