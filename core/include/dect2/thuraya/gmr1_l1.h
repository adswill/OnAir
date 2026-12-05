// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 (Thuraya) channel coding, written from the public ETSI specification GMR-1 05.003 (ETSI TS 101 376-5-3 V1.2.1):
// CRC (4.3), constraint length 5 convolutional codes with zero tail (4.4.1), intra-burst interleaving (4.8.1), scrambling (4.9)
// and the coding chains of the downlink control channels (clause 6): BCCH, PCH / AGCH / CBCH (DC6 burst), SDCCH, FACCH3, FACCH6,
// FACCH9, TACCH / GBCH (DC2 burst). Both directions: the encoders build the synthetic test signals, the decoders take soft bits.
//
// Conventions: a soft bit is a log-likelihood ratio, positive for a 0 bit. Message octets go on the air least significant bit first
// (as in GSM), so u(8i + j) is bit j of octet i.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dect2::gmr1 {

using Bits = std::vector<uint8_t>;   // hard bits 0 / 1
using Soft = std::vector<float>;     // soft bits, > 0 means 0

// CRC over bits (first bit = highest power), n = 8, 12 or 16; returns the n parity bits, highest power first
Bits crc(const uint8_t* bits, size_t k, int n);
bool crcOk(const uint8_t* bits, size_t k, int n);   // bits[0..k-1] data, bits[k..k+n-1] parity

// Constraint length 5 codes of clause 4.4.1 (rate 1/2, 1/3, 1/4, 1/5), zero tail of 4 bits: k data bits give (k + 4) * rate coded bits
enum class Code { R12, R13, R14, R15 };
Bits convEncode(const Bits& u, Code c);
// Soft Viterbi, terminated in state 0. metric: the path metric of the winner (bigger is better), useful as a quality figure
Bits convDecode(const Soft& c, size_t k, Code c2, float* metric = nullptr);
// List Viterbi: the L best paths, best first
std::vector<Bits> convDecodeList(const Soft& c, size_t k, Code c2, int L);
// The block decoders below try the L best paths for a good CRC when a ListDecoding is in scope on this thread (default 1: the Viterbi path only).
// Each extra path is another chance for a false CRC pass (about L x 1.5e-5 per block on noise), so callers use it only where a burst is clearly
// there; about 0.6 dB at L = 16.
class ListDecoding {
public:
    explicit ListDecoding(int L);
    ~ListDecoding();
    ListDecoding(const ListDecoding&) = delete;
    ListDecoding& operator=(const ListDecoding&) = delete;
private:
    int prev_;
};

// Intra-burst interleaver of clause 4.8.1 over N * 8 bits: c'(i, j) = c(k), j = 5k mod 8, i = k / 8; e'(i + N j) = c'(i, j)
template <class T> std::vector<T> interleave(const std::vector<T>& c, int N);
template <class T> std::vector<T> deinterleave(const std::vector<T>& e, int N);

// Scrambling mask of clause 4.9 (h(D) = 1 + D + D^15, start state i(D))
Bits scramblerMask(size_t n);
void scramble(Bits& b);
void descramble(Soft& s);

// Octets <-> bits, least significant bit of each octet first
Bits octetsToBits(const uint8_t* o, size_t nOctets);
std::vector<uint8_t> bitsToOctets(const uint8_t* b, size_t nBits);

// ---- control channels, encoder output = the encoded bits e(k) of the burst, decoder input = their soft values ----
struct Decoded {
    bool ok = false;                 // CRC passed
    std::vector<uint8_t> octets;     // the message (padded to whole octets)
    float metric = 0;                // Viterbi metric per coded bit (about 1 for a clean signal)
    int listRank = 0;                // 0: the Viterbi path; n: the n-th next best path had the good CRC (list decoding)
};

// BCCH: 192 bits (24 octets) -> 424 bits; PCH / AGCH / CBCH (DC6): 192 bits -> 432 bits
Bits encodeBcch(const uint8_t msg[24]);
Decoded decodeBcch(const Soft& e);
Bits encodeDc6(const uint8_t msg[24]);
Decoded decodeDc6(const Soft& e);
// SDCCH: 84 bits -> two blocks of 208 (one per burst, frames xxx0 then xxx1)
std::vector<Bits> encodeSdcch(const uint8_t* msg11);   // 11 octets, the last 4 bits unused
Decoded decodeSdcch(const Soft& b0, const Soft& b1);
// FACCH3: 76 bits -> four blocks of 96 bits before the status field; the NT3 FACCH burst carries 104 (status bits at 22..29)
std::vector<Bits> encodeFacch3(const uint8_t* msg10);   // 10 octets, the last 4 bits unused
Decoded decodeFacch3(const Soft* blocks96[4]);
// FACCH9: 300 bits -> 648 bits (SACCH and status not included)
Bits encodeFacch9(const uint8_t* msg38);
Decoded decodeFacch9(const Soft& x648);
// FACCH6: 188 bits -> 420 bits (SACCH and status not included)
Bits encodeFacch6(const uint8_t* msg24);
Decoded decodeFacch6(const Soft& x420);
// TACCH / GBCH (DC2): 108 bits -> two blocks of 132 bits
std::vector<Bits> encodeDc2(const uint8_t* msg14);
Decoded decodeDc2(const Soft& b0, const Soft& b1);

// NT3 / NT6 / NT9 status-field and SACCH helpers: remove the inserted bits to get the scrambled channel bits back
Soft nt3FacchStrip(const Soft& e104);      // 104 -> 96 (status bits 22..29 removed)
Soft ntnStrip(const Soft& e, int N);       // NT6: 434 -> 420, NT9: 662 -> 648 (status bits 52..55 and SACCH 52..61 of m removed)

} // namespace dect2::gmr1
