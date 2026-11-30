// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// AMSS, the AM signalling system (ETSI TS 102 386): the AM carrier is phase modulated by +-20 degrees at 46.875 bit/s.
// The decoder takes the complex baseband of an AM channel (carrier near 0 Hz), tracks the carrier, recovers the bits,
// finds the 94-bit groups by their offset words and checks each 47-bit block with its 11-bit check word.
// Block 1 gives the service identifier; block 2 carries the data entity group (SDC, ES 201 980) in segments, and its
// label entity (type 1) gives the station's label.
#pragma once
#include <complex>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::amss {

constexpr double kBitRate = 46.875;      // bit/s (one bit = 256 samples at 12 kHz)
constexpr uint16_t kOffsetBlock1 = 0x2D5; // offset word d(x) of block 1 (table 3)
constexpr uint16_t kOffsetBlock2 = 0x5AB; // offset word d(x) of block 2

struct AmssStatus {
    bool locked = false;                 // block and group sync found
    uint32_t serviceId = 0;              // 24-bit service identifier (block 1)
    int carrierMode = 0;                 // 0 normal, 1 AMC 1, 2 AMC 2, 3 DAM 1, 4 DAM 2 (block 1)
    int language = 0;                    // SDC language code (block 1)
    std::string label;                   // service label (data entity 1), empty until a group checks out
    uint64_t groupsOk = 0;               // data entity groups that passed their CRC
    int segmentsGot = 0, segmentsOf = 0; // progress of the current data entity group
};

// CRC-16 of the SDC (G16(x) = x^16 + x^12 + x^5 + 1, register starts all ones, result inverted on transmission).
uint16_t crc16Sdc(const uint8_t* d, size_t n);

// The 11-bit check word: the remainder of a 47-bit block (MSb first, bit 46 first) modulo g(x) = x^11 + x^8 + x^6 + 1.
// A valid block has remainder equal to its offset word.
uint16_t blockRemainder(uint64_t block47);

// Exact block test with the given offset word.
bool blockValid(uint64_t block47, uint16_t offset);

// Corrects one bit error in place (AMSS corrects at most one bit per block); false when the block cannot be fixed.
bool blockCorrect(uint64_t& block47, uint16_t offset);

// Builds a block from its 36-bit payload (the test generator and the encoder side).
uint64_t blockEncode(uint64_t payload36, uint16_t offset);

// Walks the data entity group (entities, padding, CRC) and takes the label of entity type 1. False when the CRC fails.
bool parseEntityGroup(const uint8_t* d, size_t n, std::string& label);

// The shaping pulse of the transmitter (clause 7): H_T(f) = cos(pi f t_d / 4) for 0 < |f| <= 2 / t_d, impulse response h(t).
double shapingImpulse(double t);

class AmssDecoder {
public:
    // rate: sample rate of the complex baseband passed to feed(); it must be a multiple of 12 kHz (the general receiver
    // runs at 48 kHz times a power of two). Other rates leave the decoder idle.
    void reset(double rate);
    void feed(const std::complex<float>* x, size_t n);
    AmssStatus status() const { return st_; }
    // TEMP DEBUG (AMSS-3 diagnostics): removed before the final push
    std::vector<float> dbgPhi;
    std::vector<uint8_t> dbgBits;
    std::vector<int> dbgPhase;

private:
    struct Sync {
        uint64_t hist = 0;               // last 64 bits, newest in bit 0
        uint64_t cnt = 0;                // bits seen
        bool locked = false;
        int64_t cand = -1;               // cnt at a block 1 match, waiting for block 2
        uint64_t candBlock = 0;
        int64_t nextB1 = -1;             // cnt at which the next block 1 ends
        int fails = 0;
        uint64_t b1 = 0;                 // block 1 of the group in progress
        bool b1ok = false;
    };
    void bitStep();
    void stepSync(int idx, int bit);
    void onGroup(uint64_t b1, uint64_t b2);

    bool ok_ = false;
    int d1_ = 1;                          // decimation to 12 kHz
    std::complex<float> acc_{0, 0};
    int accN_ = 0;
    std::vector<std::complex<float>> lp_;  // LPF history (doubled ring)
    std::vector<float> lpTaps_;
    size_t lpPos_ = 0;
    double th_ = 0, fr_ = 0;              // carrier NCO: phase and frequency per sample at 12 kHz
    uint64_t n12_ = 0;                    // samples at 12 kHz
    float phAcc_ = 0;
    int phN_ = 0;
    std::vector<float> phi3_;             // phase at 3 kHz (64 samples per bit), from absolute index p3Base_
    uint64_t p3Base_ = 0, nextM_ = 0;
    size_t timing_ = 0;                   // bit phase (0..63), chosen once per bit
    std::vector<float> tmpl_;             // matched filter for one bit, j = -64 .. 127
    std::vector<double> energy_;          // per bit-phase energy (timing)
    Sync sync_[2];                        // polarity +1 and -1
    int activePol_ = -1;                  // the engine holding the lock
    // group assembly
    int gVersion_ = -1, gNseg_ = 0;
    uint32_t segMask_ = 0;
    uint8_t seg_[16][4] = {};
    AmssStatus st_;
};

} // namespace dect2::amss
