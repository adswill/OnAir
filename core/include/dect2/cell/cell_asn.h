// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers: ASN.1 unaligned PER of the broadcast system information (3GPP TS 36.331 for LTE, 38.331 for NR, 44.018 for GSM is
// in cell_gsm.h). Only the cell's public broadcast is read: SIB1 (operator, area, cell identity, scheduling), SIB2 (common radio
// configuration), SIB3/4/5 (reselection and neighbours), SIB9 (home eNB name), SIB10/11/12 (public warnings), SIB16 (time). Nothing subscriber-related exists in these messages.
#pragma once
#include "cell_fec.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::cell {

class BitReader {
public:
    explicit BitReader(const Bits& b, size_t start = 0) : b_(b), p_(start) {}
    uint32_t u(int n);                // n <= 32 bits; past the end reads as 0 and sets the error flag
    bool bit() { return u(1) != 0; }
    int range(int lo, int hi);        // constrained whole number
    void skip(size_t n) { p_ += n; if (p_ > b_.size()) err_ = true; }
    bool skipExtensions();            // a SEQUENCE's extension additions (after its root): skip the open types
    size_t pos() const { return p_; }
    bool ok() const { return !err_; }
    void fail() { err_ = true; }
private:
    const Bits& b_;
    size_t p_;
    bool err_ = false;
};

class BitWriter {
public:
    void u(uint32_t v, int n) { for (int i = n - 1; i >= 0; i--) b_.push_back((v >> i) & 1); }
    void bit(bool v) { b_.push_back(v ? 1 : 0); }
    void range(int v, int lo, int hi);
    Bits& bits() { return b_; }
    void padOctet() { while (b_.size() % 8) b_.push_back(0); }
private:
    Bits b_;
};
int bitsFor(long nValues);            // bits of a constrained whole number with this many values

struct Plmn { int mcc = -1, mnc = -1, mncDigits = 2; bool reserved = false; };
std::string plmnText(const Plmn& p);  // "246-01"
// SIB2 AC-BarringConfig as shown: factor index 0..15 -> p00..p95 (percent), time index 0..7 -> s4..s512 (seconds); "" when the barring
// is not sent (factor -1)
std::string lteBarringText(int factor, int time);

struct LteSib1 {
    std::vector<Plmn> plmns;
    uint32_t tac = 0;                 // 16 bits
    uint32_t cellId = 0;              // 28 bits: eNB id (20) and cell (8)
    bool barred = false, intraFreqReselAllowed = true, csgIndication = false;
    int qRxLevMinDbm = -140, qRxLevMinOffset = 0;
    int pMax = -99;                   // dBm, -99 = absent
    int band = 0;                     // freqBandIndicator: 1..64, or 65..256 from freqBandIndicator-v9e0 (the root field then says 64)
    std::vector<int> multiBands;      // multiBandInfoList (v8h0) with the v9e0 bands above 64 filled in: the other bands this cell is also in (MFBI)
    bool imsEmergency = false;        // ims-EmergencySupport-r9 (v920)
    struct Sched { int periodRf = 8; std::vector<int> sibs; };   // sibs: 3 = SIB3 ...
    std::vector<Sched> sched;
    bool tdd = false; int sfAssign = 0, specialSf = 0;
    int siWindowMs = 0, valueTag = 0;
};

struct LteSib2 {
    bool acBarring = false, acEmergencyBarred = false, acSignallingBarred = false, acDataBarred = false;
    int acSigFactor = -1, acSigTime = -1, acDataFactor = -1, acDataTime = -1;   // AC-BarringConfig enumeration indices (factor 0..15, time 0..7), -1 absent
    int numRaPreambles = 0, preambleTransMax = 0, raRespWindow = 0;
    int modPeriodCoeff = 0, pagingCycleRf = 0;
    int rootSeqIndex = 0, prachConfigIndex = 0, prachFreqOffset = 0; bool highSpeed = false;
    int refSignalPowerDbm = 0, pb = 0;
    bool enable64qam = false;
    int n1PucchAn = 0;
    int p0NominalPusch = 0, alpha = 0, p0NominalPucch = 0;
    int t300 = 0, t301 = 0, t310 = 0, n310 = 0, t311 = 0, n311 = 0;   // ms / counts
    int ulEarfcn = -1, ulBwRb = 0, addSpectrumEmission = 1;
    int mbsfnConfigs = 0;
    int timeAlignMs = 0;              // -1 infinity
    bool extended = false;            // later-release additions were present (skipped)
};

struct LteSib3 { int qHystDb = 0, threshServingLow = 0, priority = 0, qRxLevMinDbm = 0, sIntraSearch = -1, sNonIntraSearch = -1, tReselSec = 0; };
struct LteNeigh { int pci = 0, qOffsetDb = 0; };
struct LteSib4 { std::vector<LteNeigh> neigh; std::vector<std::pair<int, int>> black; };   // black: start, count
struct LteSib5Freq { int earfcn = 0, qRxLevMinDbm = 0, priority = -1, threshHigh = 0, threshLow = 0, bwRb = 0, qOffsetFreqDb = 0; std::vector<LteNeigh> neigh; };
struct LteSib5 { std::vector<LteSib5Freq> freqs; };
// SIB6 (36.331 SystemInformationBlockType6, spec clause 6.3.1): the UTRA FDD carrier list in full; TDD carriers are counted only
struct LteUtraFdd { int carrierFreq = 0, cellReselPrio = -1, threshHigh = 0, threshLow = 0, qRxLevMinDbm = 0, pMaxUtra = 0, qQualMin = 0; };   // ARFCN-ValueUTRA; thresholds as indices
struct LteSib6 { std::vector<LteUtraFdd> fdd; int tdd = 0; int tReselUtraSec = -1; int sfMedium = -1, sfHigh = -1; };   // sf: SpeedStateScaleFactors index 0..3 = 0.25, 0.5, 0.75, 1.0

// SIB7 (36.331 6.3.1, SystemInformationBlockType7): T-reselection for GERAN and the GERAN carrier groups. Receive only: the test
// signal does not send it. The ARFCN set of each group is expanded: startingARFCN, then the followingARFCNs as explicit list,
// equally spaced (s + k*d, mod 1024) or bitmap (bit n of the map is s + n, mod 1024).
struct LteGeranGroup {
    int startArfcn = 0;               // startingARFCN, 0..1023
    int band = 0;                     // BandIndicatorGERAN: 0 dcs1800, 1 pcs1900
    std::vector<int> arfcns;          // the whole set, startingARFCN first
    int cellReselPrio = -1;           // cellReselectionPriority 0..7, -1 absent
    int qRxLevMinDbm = 0;             // q-RxLevMin: field value x 2 - 115 dBm
};
struct LteSib7 { int tReselGeran = 0; std::vector<LteGeranGroup> groups; };   // tReselGeran: seconds, 0..7

// SIB13 (36.331 SystemInformationBlockType13-r9, spec line 18117; MBSFN-AreaInfo-r9, spec line 37344): the MBSFN (MBMS) areas of the
// cell and the MCCH change notification. Enumerations are stored as their values: lengths in subframes or symbols, periods in frames.
struct LteMbsfnArea {
    int areaId = 0;                   // mbsfn-AreaId-r9, 0..255
    int nonMbsfnSymbols = 1;          // non-MBSFNregionLength: s1 = 1, s2 = 2
    int notificationIndicator = 0;    // 0..7
    int mcchRepetitionRf = 32;        // mcch-RepetitionPeriod-r9: rf32, rf64, rf128, rf256
    int mcchOffset = 0;               // 0..10
    int mcchModificationRf = 512;     // mcch-ModificationPeriod-r9: rf512, rf1024
    int sfAllocInfo = 0;              // sf-AllocInfo-r9, the 6-bit BIT STRING as its value
    int signallingMcs = 2;            // signallingMCS-r9: n2, n7, n13, n19
};
struct LteSib13 {
    std::vector<LteMbsfnArea> areas;  // mbsfn-AreaInfoList-r9, 1..8 entries
    int notificationRepetition = 2;   // MBMS-NotificationConfig: notificationRepetitionCoeff n2 or n4
    int notificationOffset = 0;       // 0..10
    int notificationSfIndex = 1;      // 1..6
};

// SIB10 (ETWS primary), SIB11 (ETWS secondary, segmented) and SIB12 (CMAS, segmented), 36.331 sec 6.3.1. Public warnings, in the clear.
struct LteWarnSeg {
    int sib = 12;                     // 10, 11 or 12
    uint32_t messageId = 0, serial = 0;
    uint32_t warningType = 0;         // SIB10 only: the 16 bits of Warning-Type, 23.041 sec 9.3.24
    bool last = true;                 // warningMessageSegmentType
    int segment = 0;                  // warningMessageSegmentNumber
    std::vector<uint8_t> data;        // warningMessageSegment
    int dcs = -1;                     // dataCodingScheme (segment 0 only), -1 absent
};
// SIB16: GPS-related UTC. timeUtc counts 10 ms units since 00:00:00 on Gregorian 1900-01-01 (36.331 timeInfoUTC-r11)
struct LteSib16 { bool hasTime = false; uint64_t timeUtc = 0; int dst = -1, leapSeconds = -128, localOffsetQh = -64; };

// SIB14 (36.331 SystemInformationBlockType14-r11, spec line 18144): the extended access barring (EAB) parameters, for all PLMNs
// (eab-Common) or one entry per PLMN of SIB1 (eab-PerPLMN-List). category: 0 a, 1 b, 2 c. barring: the 10-bit bitmap for AC 0..9,
// AC 0 is the leftmost (most significant) bit. perRsrp: eab-PerRSRP-r15, 0 thresh0 .. 3 thresh3, -1 absent.
struct LteEabConfig { int category = 0; int barring = 0; };
struct LteEabPlmn { bool present = false; LteEabConfig cfg; };   // eab-Config is OPTIONAL in each PLMN entry
struct LteSib14 {
    bool hasCommon = false; LteEabConfig common;
    bool hasPerPlmn = false; std::vector<LteEabPlmn> perPlmn;
    int perRsrp = -1;
};

struct LteBcch {
    bool isSib1 = false;
    LteSib1 sib1;
    bool has2 = false, has3 = false, has4 = false, has5 = false, has6 = false;
    LteSib2 sib2; LteSib3 sib3; LteSib4 sib4; LteSib5 sib5; LteSib6 sib6;
    LteSib7 sib7; bool has7 = false;
    bool has13 = false; LteSib13 sib13;
    bool has14 = false; LteSib14 sib14;
    std::vector<int> sibsSeen;        // SIB numbers in an SI message (also those not read)
    std::vector<LteWarnSeg> warn;     // SIB10 / 11 / 12 in this message
    bool has9 = false, has16 = false;
    std::string hnbName;              // SIB9 home eNB name (UTF-8), empty when absent
    LteSib16 sib16;
};

// BCCH-DL-SCH-Message: false when it does not parse
bool lteParseBcch(const Bits& msg, LteBcch& out);
// Encoders (the test signal): the complete BCCH-DL-SCH-Message, padded to whole octets
Bits lteEncodeSib1(const LteSib1& s);
Bits lteEncodeSi(const LteSib2* s2, const LteSib3* s3, const LteSib4* s4, const LteSib5* s5);
// SI message with SIB9 (when hnb is non-empty), the warning segments and optionally SIB16: test signals only
Bits lteEncodeSiWarn(const std::vector<LteWarnSeg>& warn, const LteSib16* s16 = nullptr, const std::string& hnb = std::string());

int qOffsetDb(int idx);               // Q-OffsetRange index -> dB
int qOffsetIdx(int db);

} // namespace dect2::cell
