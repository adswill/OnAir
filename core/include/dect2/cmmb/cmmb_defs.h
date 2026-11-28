// CMMB (China Mobile Multimedia Broadcasting, GY/T 220.1-2006): the frame geometry and the tables
// that the receiver, the transmitter and the tests share.
//
// Every number in this file comes from the standard; the clause is named next to it. The standard text is
// at https://www.nrta.gov.cn/art/2020/6/2/art_3715_51445.html (166 pages, annexes A to E).
//
// The broadcast channel has two bandwidths (8 MHz and 2 MHz). This file holds the 8 MHz case, which is the
// one a receiver meets in the field; the 2 MHz case is the same structure with the numbers in the other
// column of kGeometry.
#pragma once
#include "dect2/common/ring.h"
#include <cstdint>
#include <vector>

namespace dect2::cmmb {

// ---------------------------------------------------------------------------------------------------
// 4.1, 4.3: the frame
//
// One physical layer frame is one second and holds 40 slots. A slot is 25 ms and holds one beacon and
// 53 OFDM symbols. The beacon is the transmitter identification signal (TxID) and two identical sync
// signals (4.3.2).
//
// The numbers below are samples at 10 MHz, the sample rate of the 8 MHz channel (4.3.3, 5.7): the OFDM
// symbol is 4096 samples of data body plus 512 of cyclic prefix, so the carrier spacing is exactly
// 10 MHz / 4096 = 2.44140625 kHz, the value the standard gives in 5.7.
//
// The guard interval (4.3.4, 2.4 us) is an overlap: the tail of one windowed segment and the head of the
// next one are added. So consecutive segments start 4632 samples (462.4 us = 460.8 + 2.4) apart and each
// window is 4656 samples long.
//
//   slot start 0                       384                4504                        250000
//   |--- TxID ---|------ sync (2 x 2048) ------|--- OFDM symbol 0 --- ... --- OFDM symbol 52 ---|
//   window       [0,408)   [384,4528)         [4504,9160)                 [245368,250024)
//   GI           [0,24)    [384,408)          [4504,4528)                 [250000,250024) = next slot
//   CP           [24,128)                     [4528,5040)
//   body         [128,384)  [408,2456)[2456,4504)  [5040,9136)
//
// 4504 + 53 * 4632 = 250000 exactly, which is how the slot closes on 25 ms.
struct Geometry {
    int slotSamples = 250000;  // 250000: one slot, 25 ms
    int frameSlots = 40;      // 40 slots per frame, 1 s
    int txidWindow = 408;     // TxID: guard interval + cyclic prefix + body
    int txidGi = 24;          // guard interval at the head of the TxID
    int txidCp = 104;         // cyclic prefix of the TxID (10.4 us)
    int txidBody = 256;       // body of the TxID (25.6 us)
    int syncWindow = 4144;    // the two sync signals as one segment (4096 samples of body)
    int syncGi = 24;
    int syncBody = 4096;      // two identical signals of 2048 samples each
    int ofdmWindow = 4656;    // guard interval + cyclic prefix + body
    int ofdmGi = 24;
    int ofdmCp = 512;         // cyclic prefix (51.2 us)
    int ofdmBody = 4096;      // data body (409.6 us)
    int ofdmStep = 4632;      // start to start of two OFDM symbols
    int firstSymbol = 4504;   // where symbol 0 starts inside the slot
    int symbols = 53;         // OFDM symbols per slot
    int fft = 4096;           // the inverse transform of 5.7
    int validCarriers = 3076; // N_V of (12): the carriers that carry a signal
    int continuousPilots = 82;// 5.5.1
    int scatteredPilots = 384;// 5.5.2, per OFDM symbol
    int dataCarriers = 2610;  // 3076 - 82 - 384
    int dataPerSlot = 138330; // 2610 * 53: the data carriers of a slot
    int payloadCarriers = 138240; // the first ones carry data, the last 90 are zero
    int syncIdft = 2048;      // the sync signal: 2048 carriers, 4.8828125 kHz apart
    int txidIdft = 256;       // the TxID signal: 256 carriers, 39.0625 kHz apart
};
const Geometry& geometry();

// The sample rate of the channel (10 MHz for 8 MHz, 2.5 MHz for 2 MHz).
constexpr double kSampleRate8M = 10e6;
constexpr double kCarrierSpacing = 2441.40625;   // 2.44140625 kHz (5.7)
constexpr double kSyncSpacing = 4882.8125;       // 4.8828125 kHz (4.3.2.2)
constexpr double kTxidSpacing = 39062.5;         // 39.0625 kHz (4.3.2.1)

// ---------------------------------------------------------------------------------------------------
// 5.7: where the valid carriers sit in the 4096 point transform
//
// Z_n(i) = Y_n(i-1) for 1 <= i <= 1538, Y_n(i-1020) for 2558 <= i <= 4095, 0 elsewhere (19). So the
// valid carriers 0..3075 of a symbol go to the bins 1..1538 and 2558..4095; the bins 0 and 1539..2557
// are virtual.
int carrierBin(int validIndex);            // -1 when the index is outside the used range
int validIndexOfBin(int bin);               // -1 for a virtual bin

// ---------------------------------------------------------------------------------------------------
// 5.5.1: the continuous pilots (Table 5) and the sixteen of them that carry the transmission
// indication information (Table 6). The positions are the numbers of the valid carriers.
const std::vector<int>& continuousPilotPositions();      // 82 positions, 8 MHz
const std::vector<int>& txInfoPilotPositions();          // 4 positions per bit, 16 bits, 8 MHz
// The transmission indication information (Table 7): bits 0-5 the slot number, bit 6 the byte
// interleaver synchronisation flag, bit 7 the configuration change flag, bits 8-15 reserved.
struct TxInfo {
    int slotNumber = 0;         // 0..39
    bool byteInterleaverSync = false;
    bool configChange = false;
};
// Reads the sixteen bits out of the demodulated continuous pilots of one OFDM symbol. `bits` has 16
// values, one per bit of the indication information, already descrambled.
TxInfo decodeTxInfo(const bool bits[16]);

// ---------------------------------------------------------------------------------------------------
// 5.5.2: the scattered pilots. For the symbol n of a slot the valid carrier m carries a pilot when
// (13) holds: for even n, m = 8p+1 (p = 0..191) or m = 8p+3 (p = 192..383); for odd n, m = 8p+5 or
// m = 8p+7 over the same ranges. Every other carrier is a data carrier.
bool isScatteredPilot(int symbolInSlot, int validIndex);
int scatteredPilotIndex(int symbolInSlot, int validIndex);   // -1 when it is not a pilot

// ---------------------------------------------------------------------------------------------------
// 4.3.2.1 and Annex A: the transmitter identification signal.
//
// 256 sequences of 191 bits (8 MHz) or 37 bits (2 MHz), given in Annex A as hexadecimal. The region
// sequences 0..127 go into the even slots, the transmitter sequences 128..255 into the odd ones.
// The 191 bits are spread over 256 carriers: X_ID(i) = 1 - 2 * TxID(i-1) for 1 <= i <= 95, 0 for i = 0
// and 96 <= i <= 159, and 1 - 2 * TxID(i-65) for 160 <= i <= 255 (3).
const std::vector<uint8_t>& txIdSequence(int index);       // 191 bits, 8 MHz
const std::vector<uint8_t>& txIdSequence2M(int index);     // 37 bits, 2 MHz

// ---------------------------------------------------------------------------------------------------
// 4.3.2.2: the sync signal. The pseudo random sequence PN_b(k) comes from an eleven stage shift
// register with the polynomial x^11 + x^9 + 1 and the initial value 01110101101, the same for every
// sync signal. X_b(i) = 1 - 2 * PN_b(i-1) for 1 <= i <= 768, 0 for i = 0 and 769 <= i <= 1279, and
// 1 - 2 * PN_b(i-512) for 1280 <= i <= 2047 (7).
const std::vector<int8_t>& syncSequence();                 // the 2048 chips of X_b, 8 MHz

// ---------------------------------------------------------------------------------------------------
// 5.6: the scrambler.
//
// A twelve stage shift register (figure 15), reset at the start of every slot, feeds the complex
// sequence Pc(i) = (1/sqrt(2)) * ((1 - 2 Si(i)) + j (1 - 2 Sq(i))). The eight initial values of
// Table 8 are the options; the control logical channel uses option 0. The polynomial printed in the
// text, x^12 + x^11 + x^8 + x^6 + 1, is the reciprocal of the one figure 15 realises; the figure is
// the structure (see core/src/cmmb/cmmb_defs.cpp).
constexpr int kScramblerOptions = 8;
// The chips of Pc for one slot: 53 * 3076 complex values, the same order as the carriers.
const std::vector<cf32>& scramblerSequence(int option);    // built once, 53 * 3076 values

// ---------------------------------------------------------------------------------------------------
// 5.1, 5.3 and Table 2: the interleavers.
//
// The byte interleaver has 240 columns and MI rows, MI follows the modulation (mode 1 = BPSK,
// mode 2 = QPSK, mode 3 = 16QAM) and the LDPC rate (Table 2). The bit interleaver is a Mb x Ib block
// interleaver, 384 x 360 for 8 MHz (Table 4): the bits are written row by row and read column by column.
int byteInterleaverRows(int modulation, int rate);          // MI of Table 2
int bitInterleaverRows();                                  // Mb = 384
int bitInterleaverCols();                                  // Ib = 360

// ---------------------------------------------------------------------------------------------------
// The normative tables, generated into cmmb_ldpc_tables.cpp and cmmb_txid_tables.cpp by
// tools/dev/gen_cmmb_tables.py from the PDF of the standard.
//
// Annex C: COL_ORDER, the bit mapping vector of the codeword. Annex D: the parity-check matrix H,
// six ones per row for the rate 1/2 code (4608 rows) and twelve for the rate 3/4 code (2304 rows).
// Both have a column weight of three.
extern const uint16_t kColOrderHalf[9216];
extern const uint16_t kColOrderThreeQuarters[9216];
extern const uint16_t kH1[4608][6];
extern const uint16_t kH3q[2304][12];
// Annex A: the transmitter identification sequences, packed most significant bit first.
extern const uint64_t kTxIdTable8M[256][3];
extern const uint64_t kTxIdTable2M[256];

// ---------------------------------------------------------------------------------------------------
// 5.4: the constellations.
enum class Modulation { Bpsk = 0, Qpsk = 1, Qam16 = 2 };
inline int bitsPerSymbol(Modulation m) { return m == Modulation::Bpsk ? 1 : m == Modulation::Qpsk ? 2 : 4; }
// The constellation points with unit mean power, indexed by the label whose **first bit is the first
// transmitted bit** (the label's least significant bit). For 16QAM the Q axis takes the pair (b0, b2)
// and the I axis the pair (b1, b3), and in each pair the higher bit is the more significant bit of the
// Gray code; for QPSK b0 gives the sign of Q and b1 the sign of I.
struct QamPoint { float re, im; };
const QamPoint* constellation(Modulation m);
int constellationSize(Modulation m);

// ---------------------------------------------------------------------------------------------------
// 5.2 and Table 3: the LDPC codes.
enum class LdpcRate { Half = 0, ThreeQuarters = 1 };
constexpr int kLdpcLength = 9216;          // N of Table 3
inline int ldpcInfoBits(LdpcRate r) { return r == LdpcRate::Half ? 4608 : 6912; }

// ---------------------------------------------------------------------------------------------------
// The RS codes of 5.1: RS(240,K) with K = 240, 224, 192 or 176, shortened from RS(255,M) with M = K+15,
// over GF(256) with the field polynomial x^8 + x^4 + x^3 + x^2 + 1 (Annex B has the generators).
enum class RsCode { R240 = 0, R224 = 1, R192 = 2, R176 = 3 };
inline int rsInfoBytes(RsCode c) { return c == RsCode::R240 ? 240 : c == RsCode::R224 ? 224 : c == RsCode::R192 ? 192 : 176; }
inline int rsParityBytes(RsCode c) { return 240 - rsInfoBytes(c); }

// ---------------------------------------------------------------------------------------------------
// Annex E: the payload of one slot for every configuration, in kbps.
struct Payload {
    Modulation mod;
    LdpcRate rate;
    RsCode rs;
    double kbpsPerSlot;
};
const std::vector<Payload>& payloadTable();

// ---------------------------------------------------------------------------------------------------
// The configuration of the physical layer: what the transmitter sends and what the receiver expects.
// The 4.4 system information does not carry the constellation, the rate or the Reed-Solomon code, so
// a receiver that meets a real signal has to be told (or has to try) them.
struct TxConfig {
    Modulation mod = Modulation::Qpsk;
    LdpcRate rate = LdpcRate::Half;
    RsCode rs = RsCode::R240;  // TEMPORARY default for live IQ (was R224); UI modeOpt[2] still overrides
    int scramblerOption = 0;      // Table 8; the control logical channel uses option 0
    int txIdIndex = 0;            // the transmitter identification sequence of Annex A
    int slotNumber = 0;           // the slot number the transmission indication information carries
};

} // namespace dect2::cmmb
