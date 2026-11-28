// CMMB (GY/T 220.1-2006): the frame geometry and the tables that the receiver, the transmitter and
// the tests share. The numbers come from the standard; the clause is named next to each of them.
#include "dect2/cmmb/cmmb_defs.h"

#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace dect2::cmmb {

namespace {

// Table 5: the 82 continuous pilots of the 8 MHz channel, the numbers of the valid carriers.
const int kContinuousPilots[] = {
    0, 22, 78, 92, 168, 174, 244, 274, 278,
    344, 382, 424, 426, 496, 500, 564, 608, 650,
    688, 712, 740, 772, 846, 848, 932, 942, 950,
    980, 1012, 1066, 1126, 1158, 1214, 1244, 1276,
    1280, 1326, 1378, 1408, 1508, 1537, 1538,
    1566, 1666, 1736, 1748, 1794, 1798, 1830,
    1860, 1916, 1948, 2008, 2062, 2094, 2124,
    2132, 2142, 2226, 2228, 2302, 2334, 2362,
    2386, 2424, 2466, 2510, 2574, 2578, 2648,
    2650, 2692, 2730, 2796, 2800, 2830, 2900,
    2906, 2982, 2996, 3052, 3075};

// Table 6: the continuous pilots that carry the transmission indication information, four per bit.
const int kTxInfoPilots[16][4] = {
    {22, 650, 1860, 2466}, {78, 688, 1916, 2510}, {92, 712, 1948, 2574}, {168, 740, 2008, 2578},
    {174, 772, 2062, 2648}, {244, 846, 2094, 2650}, {274, 848, 2124, 2692}, {278, 932, 2132, 2730},
    {344, 942, 2142, 2796}, {382, 950, 2226, 2800}, {424, 980, 2228, 2830}, {426, 1012, 2302, 2900},
    {496, 1066, 2334, 2906}, {500, 1126, 2362, 2982}, {564, 1158, 2386, 2996}, {608, 1214, 2424, 3052}};

// Table 8: the initial values of the twelve stage register of the scrambler.
const uint16_t kScramblerInit[8] = {
    0x001, 0x093, 0x04C, 0x2B3, 0x744, 0x04C, 0x16D, 0x2B3};

// The pseudo random sequence of the sync signal: an eleven stage register with the polynomial
// x^11 + x^9 + 1, the initial value 01110101101. The output is the leftmost stage and the register
// shifts towards the left, so s[i] holds the stage 11-i: the taps of the polynomial, the stages 11
// and 9, are therefore s[0] and s[2].
void syncLfsr(std::array<int, 11>& s) {
    const int fb = s[0] ^ s[2];
    for (int i = 0; i < 10; i++) s[i] = s[i + 1];
    s[10] = fb;
}

} // namespace

const Geometry& geometry() {
    static const Geometry g{};
    return g;
}

// 5.7, (19): the valid carriers 0..3075 go to the bins 1..1538 and 2558..4095.
int carrierBin(int validIndex) {
    if (validIndex < 0 || validIndex >= 3076) return -1;
    return validIndex < 1538 ? validIndex + 1 : validIndex + 1020;
}

int validIndexOfBin(int bin) {
    if (bin < 0 || bin >= 4096) return -1;
    if (bin >= 1 && bin <= 1538) return bin - 1;
    if (bin >= 2558 && bin <= 4095) return bin - 1020;
    return -1;
}

const std::vector<int>& continuousPilotPositions() {
    static const std::vector<int> v(std::begin(kContinuousPilots), std::end(kContinuousPilots));
    return v;
}

const std::vector<int>& txInfoPilotPositions() {
    static std::vector<int> v = [] {
        std::vector<int> out;
        for (const auto& row : kTxInfoPilots) for (int p : row) out.push_back(p);
        return out;
    }();
    return v;
}

TxInfo decodeTxInfo(const bool bits[16]) {
    TxInfo t;
    int slot = 0;
    for (int i = 0; i < 6; i++) slot = (slot << 1) | (bits[i] ? 1 : 0);
    t.slotNumber = slot;
    t.byteInterleaverSync = bits[6];
    t.configChange = bits[7];
    return t;
}

// 5.5.2, (13): the scattered pilots of the symbol `symbolInSlot` of a slot.
//
// Even symbols: m = 8p+1 for p = 0..191 (so m <= 1529) or m = 8p+3 for p = 192..383 (so 1539 <= m <=
// 3067). Odd symbols: m = 8p+5 for p = 0..191 (m <= 1533) or m = 8p+7 for p = 192..383 (1543 <= m <=
// 3071). The bounds matter: the carriers 1537, 1538 and 3075 are continuous pilots (Table 5), so a
// loose bound would count them twice and the symbol would have 386 scattered pilots instead of 384.
bool isScatteredPilot(int symbolInSlot, int validIndex) {
    if (validIndex < 0 || validIndex >= 3076) return false;
    const bool even = (symbolInSlot % 2) == 0;
    if (even) {
        if (validIndex % 8 == 1 && validIndex <= 1529) return true;   // 8p+1, p = 0..191
        if (validIndex % 8 == 3 && validIndex >= 1539 && validIndex <= 3067) return true;   // 8p+3, p = 192..383
    } else {
        if (validIndex % 8 == 5 && validIndex <= 1533) return true;   // 8p+5, p = 0..191
        if (validIndex % 8 == 7 && validIndex >= 1543 && validIndex <= 3071) return true;   // 8p+7, p = 192..383
    }
    return false;
}

int scatteredPilotIndex(int symbolInSlot, int validIndex) {
    if (!isScatteredPilot(symbolInSlot, validIndex)) return -1;
    const bool even = (symbolInSlot % 2) == 0;
    if (even) return validIndex <= 1529 ? validIndex / 8 : 192 + (validIndex - 1539) / 8;
    return validIndex <= 1533 ? (validIndex - 5) / 8 : 192 + (validIndex - 1543) / 8;
}

// Annex A: the 191 bits of the transmitter identification sequence, most significant bit first.
const std::vector<uint8_t>& txIdSequence(int index) {
    static std::vector<std::vector<uint8_t>> cache = [] {
        std::vector<std::vector<uint8_t>> c(256);
        for (int i = 0; i < 256; i++) {
            c[i].resize(191);
            for (int b = 0; b < 191; b++) {
                const uint64_t w = kTxIdTable8M[i][b / 64];
                c[i][b] = uint8_t((w >> (63 - b % 64)) & 1);
            }
        }
        return c;
    }();
    static const std::vector<uint8_t> empty;
    if (index < 0 || index > 255) return empty;
    return cache[index];
}

const std::vector<uint8_t>& txIdSequence2M(int index) {
    static std::vector<std::vector<uint8_t>> cache = [] {
        std::vector<std::vector<uint8_t>> c(256);
        for (int i = 0; i < 256; i++) {
            c[i].resize(37);
            for (int b = 0; b < 37; b++) c[i][b] = uint8_t((kTxIdTable2M[i] >> (36 - b)) & 1);
        }
        return c;
    }();
    static const std::vector<uint8_t> empty;
    if (index < 0 || index > 255) return empty;
    return cache[index];
}

// 4.3.2.2, (7): the 2048 chips of the sync signal.
const std::vector<int8_t>& syncSequence() {
    static const std::vector<int8_t> chips = [] {
        // the pseudo random sequence PN_b(k): eleven stages, the initial value 01110101101
        std::array<int, 11> s{0, 1, 1, 1, 0, 1, 0, 1, 1, 0, 1};
        std::vector<int> pn;
        pn.reserve(1600);
        for (int i = 0; i < 1600; i++) {
            pn.push_back(s[0]);
            syncLfsr(s);
        }
        std::vector<int8_t> out(2048, 0);
        for (int i = 1; i <= 768; i++) out[i] = int8_t(1 - 2 * pn[i - 1]);
        for (int i = 1280; i <= 2047; i++) out[i] = int8_t(1 - 2 * pn[i - 512]);
        return out;
    }();
    return chips;
}

// 5.6, (15) and (16): the complex pseudo random sequence of the scrambler, reset every slot.
//
// Figure 15: twelve stages that shift towards the output (the arrows point left), and the feedback
// of the first, second, fifth and seventh stage from the left goes into the last one. The I part is
// the output of the first stage, the Q part the fourth, and the initial value of table 8 is read
// from the left: the figure shows 0000 0000 0001, the one in the last stage.
//
// The polynomial printed in the text, x^12 + x^11 + x^8 + x^6 + 1, is the reciprocal of the one this
// structure realises, x^12 + x^6 + x^4 + x + 1. Read in the stage numbering of the figure it would
// wire a different register (the taps s[0], s[6], s[8], s[11]), and the captured IQ data does not
// agree with that one. The figure is the structure, so the figure is what is built here.
//
// The taps were checked against real IQ data: the scattered pilots carry the known symbol
// 1 + 0j, so after the multiplication their value is the scrambler itself. Reading them out of
// the 530 MHz IQ data and looking for the generator that explains them leaves this one alone,
// with a phase coherence of 0.66 against 0.04 for every other candidate.
const std::vector<cf32>& scramblerSequence(int option) {
    static std::mutex mu;
    static int cachedOption = -1;
    static std::vector<cf32> cached;
    std::lock_guard<std::mutex> lk(mu);
    if (option == cachedOption) return cached;
    if (option < 0 || option >= kScramblerOptions) option = 0;
    const size_t n = size_t(53) * 3076;
    std::vector<cf32> out(n);
    // the initial value of Table 8, the most significant bit of the register first
    std::array<int, 12> s{};
    uint16_t init = kScramblerInit[option];
    for (int i = 0; i < 12; i++) s[i] = (init >> (11 - i)) & 1;
    const float k = 0.70710678f;
    for (size_t i = 0; i < n; i++) {
        const int si = s[0];
        const int sq = s[3];
        out[i] = cf32(k * float(1 - 2 * si), k * float(1 - 2 * sq));
        const int fb = s[0] ^ s[1] ^ s[4] ^ s[6];
        for (int j = 0; j < 11; j++) s[j] = s[j + 1];
        s[11] = fb;
    }
    cached = std::move(out);
    cachedOption = option;
    return cached;
}

// 5.1, Table 2: the number of rows of the byte interleaver.
int byteInterleaverRows(int modulation, int rate) {
    // the mode follows the constellation (mode 1 BPSK, mode 2 QPSK, mode 3 16QAM), MI follows the
    // mode and the LDPC rate (Table 2, the 8 MHz column)
    const int mode = modulation + 1;   // 1, 2 or 3
    switch (mode) {
    case 1: return rate == 0 ? 72 : 108;
    case 2: return rate == 0 ? 144 : 216;
    default: return rate == 0 ? 288 : 432;
    }
}

int bitInterleaverRows() { return 384; }
int bitInterleaverCols() { return 360; }

// 5.4, figures 11 to 13.
//
// The bit order of the figures is b(1) for BPSK, b1 b0 for QPSK and b3 b2 b1 b0 for 16QAM, written
// most significant first, so b0 is the first bit that is transmitted.
//
//  BPSK: bit 0 gives the point (1/sqrt2, 1/sqrt2), bit 1 the point (-1/sqrt2, -1/sqrt2).
//  QPSK: b0 gives the sign of Q, b1 the sign of I.
//  16QAM: the Q axis takes the even bits (b0, b2) and the I axis the odd ones (b1, b3); in each pair
//         the higher bit is the more significant one of the Gray code: 00 gives the outer level,
//         01 the inner one on the positive side, 11 the inner one on the negative side and 10 the
//         outer one on the negative side.
namespace {

const float kInvSqrt2 = 0.70710678f;
const float kInvSqrt10 = 0.31622777f;

const QamPoint kBpsk[2] = {{kInvSqrt2, kInvSqrt2}, {-kInvSqrt2, -kInvSqrt2}};

const QamPoint kQpsk[4] = {
    {kInvSqrt2, kInvSqrt2},     // b1 b0 = 00
    {kInvSqrt2, -kInvSqrt2},    // 01
    {-kInvSqrt2, kInvSqrt2},    // 10
    {-kInvSqrt2, -kInvSqrt2}};  // 11

// The Gray level of a pair of bits: 00 -> +3, 01 -> +1, 11 -> -1, 10 -> -3.
float grayLevel(int a, int b) {
    if (a == 0 && b == 0) return 3.f;
    if (a == 0 && b == 1) return 1.f;
    if (a == 1 && b == 1) return -1.f;
    return -3.f;
}

std::vector<QamPoint> buildQam16() {
    std::vector<QamPoint> v(16);
    for (int label = 0; label < 16; label++) {
        const int b0 = label & 1, b1 = (label >> 1) & 1, b2 = (label >> 2) & 1, b3 = (label >> 3) & 1;
        const float i = kInvSqrt10 * grayLevel(b3, b1);   // the I axis takes b1 and b3, b3 the more significant
        const float q = kInvSqrt10 * grayLevel(b2, b0);   // the Q axis takes b0 and b2, b2 the more significant
        v[label] = {i, q};
    }
    return v;
}

} // namespace

const QamPoint* constellation(Modulation m) {
    static const std::vector<QamPoint> qam16 = buildQam16();
    switch (m) {
    case Modulation::Bpsk: return kBpsk;
    case Modulation::Qpsk: return kQpsk;
    default: return qam16.data();
    }
}

int constellationSize(Modulation m) {
    switch (m) {
    case Modulation::Bpsk: return 2;
    case Modulation::Qpsk: return 4;
    default: return 16;
    }
}

// Annex E: the payload of one slot for every configuration of the 8 MHz channel.
const std::vector<Payload>& payloadTable() {
    static const std::vector<Payload> t = [] {
        std::vector<Payload> v;
        struct Row { Modulation mod; LdpcRate rate; RsCode rs; double kbps; };
        static const Row rows[] = {
            {Modulation::Bpsk, LdpcRate::Half, RsCode::R176, 50.688},
            {Modulation::Bpsk, LdpcRate::Half, RsCode::R192, 55.296},
            {Modulation::Bpsk, LdpcRate::Half, RsCode::R224, 64.512},
            {Modulation::Bpsk, LdpcRate::Half, RsCode::R240, 69.120},
            {Modulation::Bpsk, LdpcRate::ThreeQuarters, RsCode::R176, 76.032},
            {Modulation::Bpsk, LdpcRate::ThreeQuarters, RsCode::R192, 82.944},
            {Modulation::Bpsk, LdpcRate::ThreeQuarters, RsCode::R224, 96.768},
            {Modulation::Bpsk, LdpcRate::ThreeQuarters, RsCode::R240, 103.680},
            {Modulation::Qpsk, LdpcRate::Half, RsCode::R176, 101.376},
            {Modulation::Qpsk, LdpcRate::Half, RsCode::R192, 110.592},
            {Modulation::Qpsk, LdpcRate::Half, RsCode::R224, 129.024},
            {Modulation::Qpsk, LdpcRate::Half, RsCode::R240, 138.240},
            {Modulation::Qpsk, LdpcRate::ThreeQuarters, RsCode::R176, 152.064},
            {Modulation::Qpsk, LdpcRate::ThreeQuarters, RsCode::R192, 165.888},
            {Modulation::Qpsk, LdpcRate::ThreeQuarters, RsCode::R224, 193.536},
            {Modulation::Qpsk, LdpcRate::ThreeQuarters, RsCode::R240, 207.360},
            {Modulation::Qam16, LdpcRate::Half, RsCode::R176, 202.752},
            {Modulation::Qam16, LdpcRate::Half, RsCode::R192, 221.184},
            {Modulation::Qam16, LdpcRate::Half, RsCode::R224, 258.048},
            {Modulation::Qam16, LdpcRate::Half, RsCode::R240, 276.480},
            {Modulation::Qam16, LdpcRate::ThreeQuarters, RsCode::R176, 304.128},
            {Modulation::Qam16, LdpcRate::ThreeQuarters, RsCode::R192, 331.776},
            {Modulation::Qam16, LdpcRate::ThreeQuarters, RsCode::R224, 387.072},
            {Modulation::Qam16, LdpcRate::ThreeQuarters, RsCode::R240, 414.720},
        };
        for (const Row& r : rows) v.push_back({r.mod, r.rate, r.rs, r.kbps});
        return v;
    }();
    return t;
}

} // namespace dect2::cmmb
