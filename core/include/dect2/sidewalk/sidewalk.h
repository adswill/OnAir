// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Amazon Sidewalk, sub-GHz FSK link (receive only), built from the published Amazon Sidewalk Specification (chapter 5):
// 50 kbit/s GFSK (+-25 kHz, BT 1) on a 200 kHz channel grid from 902.2 MHz, 802.15.4g-style frame (0x55 preamble, 2-byte sync word 0x904E,
// 16-bit PHR, PN9 whitening, 16-bit FCS), the Link Layer beacon / message frame headers and the slow-hopping channel sequence.
// Not covered: encrypted payloads (never decrypted), FEC mode, the SubG-CSS (LoRa) and BLE links, the 69-channel list of the hop table (the spec text
// does not name which grid channels are used).
#pragma once
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace sidewalk {

constexpr double kBitRate = 50000.0, kDeviationHz = 25000.0, kChanSpacingHz = 200000.0, kChan0Hz = 902.2e6;
constexpr int kGridChannels = 129;   // 0 .. 128 (902.2 .. 927.8 MHz)
constexpr uint16_t kSync = 0x904E;
constexpr size_t kMaxPsdu = 251;
constexpr int kPreambleBytes = 8;

inline double channelHz(int ch) { return kChan0Hz + ch * kChanSpacingHz; }
inline int channelOf(double hz) { return (int)((hz - kChan0Hz) / kChanSpacingHz + (hz >= kChan0Hz ? 0.5 : -0.5)); }

// Frame check sequence variants. 0 is the 802.15.4 FCS (x^16+x^12+x^5+1, start value 0, bits LSB first, low byte first). The spec text names
// only the polynomial, so the receiver also tries the other usual CCITT conventions and reports which one matched.
constexpr int kCrcVariants = 4;
uint16_t crc16(const uint8_t* d, size_t n, int variant);
// Whitening: PN9 x^9+x^5+1; seed 0x1FF (802.15.4g). The spec says "starting value 0xF"; the receiver tries 0x00F as well.
void whiten(std::vector<uint8_t>& b, uint16_t seed);

struct PhyFrame {
    std::vector<uint8_t> psdu;   // without the FCS
    bool whitened = true;
    int crcVariant = 0;
    uint16_t seed = 0x1FF;
};
// preamble + sync + PHR + (whitened) PSDU + FCS, as bytes sent MSB first
std::vector<uint8_t> encodePhy(const PhyFrame& f);

// ---- Link Layer (spec 5.1.3). Bit packing of the first bytes is not in the text of the spec; the layout used is: byte 0 = frame_type (3 bits, top),
// bit 4 epoch (message) / reserved, prot_ver (low 4 bits).
enum FrameType { kBeacon = 0, kData = 1, kNetData = 2, kAck = 3 };   // beacon: no type value is readable in the text; the layout puts it at 0
struct MacInfo {
    bool ok = false;
    int type = -1, protVer = 0;
    bool isBeacon = false;
    // beacon
    uint64_t gwId = 0, panId = 0;
    int cloudConn = 0, loadInd = 0, syncOnly = 0;
    uint32_t hopSeed = 0;
    uint16_t hopSeq = 0;
    int authTagLen = 0;
    // message
    int srcFmt = 0, dstFmt = 0, ackReq = 0;
    uint64_t src = 0, dst = 0;
    uint32_t seqNum = 0;
    size_t payloadLen = 0;       // network layer bytes (encrypted: not shown)
};
MacInfo parseMac(const std::vector<uint8_t>& psdu);
std::vector<uint8_t> buildBeacon(uint64_t gw, uint64_t pan, uint32_t seed, uint16_t hopSeq, int cloudConn = 1, int load = 0);
std::vector<uint8_t> buildMessage(int type, uint64_t src, uint64_t dst, uint32_t seq, const std::vector<uint8_t>& nwk, bool ackReq = true);
std::string describe(const MacInfo& m);

// ---- channel hopping (spec 5.2.4): 16-bit LFSR x^16+x^14+x^13+x^11+1 and the shuffler
std::vector<int> shuffledChannels(uint32_t seed, uint32_t seqId, int nbChannels);
// channel (grid index into the shuffled list) for beacon number hopSeq
int beaconChannel(uint32_t seed, uint32_t hopSeq, int nbChannels);

// ---- modem
// GFSK modulation of whole bytes at sample rate fs (multiple of 50 kHz), offsetHz from the capture centre, then 4 bits of silence.
std::vector<std::complex<float>> modulate(const std::vector<uint8_t>& bytes, double fs, double offsetHz);
// one channel out of a wide capture: mix by -offsetHz and average down to outRate (fs must be a multiple of outRate)
std::vector<std::complex<float>> channelize(const std::vector<std::complex<float>>& iq, double fs, double offsetHz, double outRate);
struct Rx {
    PhyFrame phy; MacInfo mac; int crcVariant = 0; uint16_t seed = 0; size_t sample = 0; float cfoHz = 0;
};
// frames in one channel stream (fs multiple of 50 kHz, at least 4 samples per bit)
std::vector<Rx> demodulate(const std::vector<std::complex<float>>& iq, double fs);

}  // namespace sidewalk
}  // namespace dect2
