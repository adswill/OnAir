// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 (Thuraya) physical layer, written from the public ETSI specifications GMR-1 05.002 (multiplexing, burst formats, clause 7.4),
// GMR-1 05.004 (modulation: pi/4-CQPSK, pi/4-CBPSK, root raised cosine 0.35, the FCCH chirp) and GMR-1 05.005 (carrier frequencies).
//
// Timing: 23.4 ksymbol/s, a timeslot is 39 symbols (5/3 ms), a TDMA frame 24 timeslots (40 ms). The channel samples handled here run at
// 4 samples per symbol (93.6 kHz). Symbol k of a burst carries the bits of half-symbol numbers 2k - 1 and 2k (QPSK) or bit k (BPSK), so
// symbol 0 starts the burst's first timeslot.
#pragma once
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::gmr1 {

using cf = std::complex<float>;

constexpr double kSymRate = 23400.0;
constexpr int kSps = 4;
constexpr double kChanRate = kSymRate * kSps;    // 93.6 kHz
constexpr int kSlotSyms = 39;
constexpr int kFrameSyms = 24 * kSlotSyms;       // 936
constexpr double kChanSpacing = 31250.0;
constexpr double kDownlinkBaseHz = 1525.0e6;     // carrier N: 1525 MHz + N x 31.25 kHz, 1 <= N <= 1087 (05.005 table 4.1)
inline double arfcnToHz(int n) { return kDownlinkBaseHz + kChanSpacing * n; }
inline double arfcnToUplinkHz(int n) { return 1626.5e6 + kChanSpacing * n; }

enum class BurstType : uint8_t {
    Bcch,        // 6 slots QPSK, 424 bits, broadcast control
    Dc6,         // 6 slots QPSK, 432 bits, PCH / AGCH / CBCH
    Dc2,         // 2 slots QPSK, 132 bits, TACCH / GBCH
    Nt3Speech,   // 3 slots QPSK, 212 bits, TCH3 (encoded speech)
    Nt3Facch0,   // 3 slots BPSK, 104 bits, FACCH3, unique word type 0
    Nt3Facch1,   // ... type 1
    Nt6Facch, Nt6Data,   // 6 slots QPSK, 434 bits
    Nt9Facch, Nt9Data,   // 9 slots QPSK, 662 bits
    Sdcch0, Sdcch1, Sdcch2, Sdcch3,   // 6 slots BPSK, 208 bits, subchannel = unique word type
    Count
};

struct BurstFormat {
    BurstType type;
    const char* name;
    int slots;                 // N
    bool bpsk;
    int ebits;                 // encoded bits carried
    // per bit position (QPSK: half-symbol number 0 .. 78N-1; BPSK: bit 0 .. 39N-1): -1 guard, -2 unique word, else the index e(k)
    std::vector<int> map;
    std::vector<uint8_t> uw;   // the unique word bits in order of appearance
    std::vector<int> uwSyms;   // symbols carrying only unique word bits
    std::vector<std::complex<float>> uwRef;   // their ideal points (pi/4 rotation included)
    std::vector<std::complex<float>> uwRef0;  // the same without the rotation
};

const BurstFormat& burstFormat(BurstType t);

// Ideal constellation point of symbol k for its bits (pi/4 rotation included); QPSK: (b(2k-1), b(2k)), BPSK: b(k)
cf symbolPoint(int k, int b1, int b2, bool bpsk);

// ---- transmit side (synthetic test signals) ----
// The burst's complex samples at kSps, length 39N * kSps, RRC shaped (the filter tails spill into the guard)
std::vector<cf> modulateBurst(BurstType t, const std::vector<uint8_t>& ebits);
std::vector<cf> fcchBurst();    // 3 slots, the dual (real) chirp of 05.004 clause 8
// BACH (the alerting channel, 05.004 clause 7): two timeslots of 6PSK; symbols 3 .. 74 hold one of 16 sequences of 18 values, each
// value sent for 4 symbols. seq 0 .. 15 (the burst's 4 coded bits)
std::vector<cf> bachBurst(int seq);
// RRC taps at kSps, roll-off 0.35, +-8 symbols, unit energy
const std::vector<float>& rrcTaps();

// ---- receive side ----
struct BurstResult {
    bool found = false;
    float uwCorr = 0;          // normalised unique word correlation 0 .. 1
    float snrDb = 0;           // from the error vector of the decided symbols
    float timingSyms = 0;      // where the burst started relative to the expected start
    float cfoHz = 0;           // residual frequency error measured on the burst
    std::vector<float> soft;   // e(k), > 0 means 0
    std::vector<cf> syms;      // the derotated symbols (constellation display)
};

// x: matched-filtered channel samples at kSps; start: the expected sample index of the burst's symbol 0; search: +- samples to look;
// minCorr: unique word threshold; cfoHintHz: the carrier's known residual offset (removed before the burst's own estimate, which covers
// about +-130 Hz around it on bursts with several unique word segments)
BurstResult demodBurst(const std::vector<cf>& x, double start, BurstType t, int search, float minCorr = 0.55f, double cfoHintHz = 0,
                       bool atStart = false);
// atStart: demodulate at `start` (a timing loop's prediction, better than one weak burst's own estimate); timingSyms still reports the
// burst's own estimate for that loop
// Unique word correlation only (cheap detection), best over +- search samples
float uwScore(const std::vector<cf>& x, double start, BurstType t, int search, int* bestOff = nullptr);

// BACH detection: the 18 four-symbol sums correlated with each of the 16 sequences (phase unknown), best over +- search samples.
// 1: a clean BACH burst; a normal burst or noise gives well under 0.6. *seq: the best sequence. Only the presence is used: the
// sequences carry a terminal's address
float bachScore(const std::vector<cf>& x, double start, double cfoHintHz, int search, int* seq = nullptr);

// FCCH: correlate x (matched-filtered channel samples) with the up and the down halves of the chirp. Returns the start sample of the burst
// and the frequency offset; peak: normalised correlation. Works for offsets up to about +-3 kHz.
struct FcchHit {
    bool found = false;
    double start = 0;          // sample index of the burst's symbol 0
    double cfoHz = 0;
    float peak = 0;
};
FcchHit findFcch(const std::vector<cf>& x, size_t from, size_t to, float minPeak = 0.45f);

} // namespace dect2::gmr1
