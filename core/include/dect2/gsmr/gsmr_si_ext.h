// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM / GSM-R: the rest octets of the public BCCH system information (3GPP TS 44.018 10.5.2.x, TS 44.060 12.24 / 12.9) read from the raw
// octets of a frame: GPRS / EDGE indicators, cell reselection and power offsets, SI2ter and SI2quater headers and 3G description, the GPRS cell
// options and power control of SI13, the CBCH description of SI4. Only broadcast cell parameters: no identity and no traffic is read.
// The L / H bits of the CSN.1 are read against the 0x2B padding of the frame.
#pragma once
#include "dect2/gsmr/gsmr_si.h"
#include "dect2/gsmr/gsmr_si_cbq.h"
#include <cstdint>
#include <vector>

namespace dect2::gsmr {

constexpr int kSi7 = 0x1F, kSi8 = 0x18, kSi9 = 0x04, kSi13alt = 0x44, kSi21 = 0x46, kSi2n = 0x45, kSi23 = 0x4F;

// SI1, SI3, SI4, SI7 and SI8 rest octets
struct RestFlags {
    bool selParams = false;           // optional selection parameters (CBQ, offsets) present
    bool hasPowerOffset = false; int powerOffset = 0;   // 0 - 3 (0, 2, 4, 8 dB)
    bool nchPosition = false; int nchPos = 0; bool band1800 = false;    // SI1: NCH position, band indicator
    bool si2terInd = false, earlyClassmark = false, threeGEarly = false;
    bool hasScheduling = false; int where = 0;
    bool gprs = false; int raColour = 0; bool si13OnExt = false;
    bool hasSi2qPos = false, si2qOnExt = false;
    bool hasSi13altPos = false, si13altOnExt = false;
    bool hasSi21 = false, si21OnExt = false;
    bool hasCbq3 = false; int cbq3 = 0;                 // SI4 / SI7 / SI8: CBQ3
    bool hasCellId = false; uint16_t cellId = 0;        // SI4 / SI7 / SI8: the cell identity repeated in the rest octets
    bool hasLsa = false;                                // LSA parameters or ids present (not decoded further)
};

struct Si4Cbch {
    bool hasChannel = false;          // IEI 0x64: CBCH channel description
    int chanType = 0, tn = 0, tsc = 0; bool hopping = false;
    int arfcn = 0, maio = 0, hsn = 0;
    bool hasMa = false;               // IEI 0x72: CBCH mobile allocation (the octets are kept)
    std::vector<uint8_t> ma;
    int restAt = 13;                  // octet index where the rest octets start
};

struct Si2terRest {
    bool present = false;
    int mpChangeMark = 0, threeGChangeMark = 0, index = 0, count = 0;
    bool hasFdd = false; int fddUarfcn = 0; bool fddBw = false; int fddBandwidth = 0;
    bool hasTdd = false; int tddUarfcn = 0; bool tddBw = false; int tddBandwidth = 0;
    bool hasMeas = false; int qsearchI = 0; bool hasFddPar = false; int fddQoffset = 0, fddQmin = 0; bool hasTddPar = false; int tddQoffset = 0;
};

// One cell of a 3G neighbour frequency (SI2quater 3G neighbour cell description, 44.018 10.5.2.33b)
struct ThreeGCell {
    int code = 0;                     // FDD: scrambling code 0 - 511; TDD: cell parameter 0 - 127
    bool diversity = false;           // FDD / TDD: diversity
    bool syncCase = false;            // TDD only: SYNC_CASE_TSTD
};
struct ThreeGFreq {
    bool tdd = false;
    int uarfcn = 0;
    bool hasBandwidth = false; int bandwidth = 0;   // the bandwidth of the description (3 bits), valid when hasBandwidth
    bool indic0 = false;              // FDD_Indic0 / TDD_Indic0: the cell with code 0 and no diversity is part of the list (it is the first one)
    std::vector<ThreeGCell> cells;
};
// A group of E-UTRAN neighbour frequencies with their reselection parameters (Rel-8 priority and E-UTRAN parameters description)
struct EutranFreq { int earfcn = 0; bool hasBandwidth = false; int bandwidth = 0; };
struct EutranGroup {
    std::vector<EutranFreq> freqs;
    bool hasPriority = false; int priority = 0;
    int threshHigh = 0;
    bool hasThreshLow = false; int threshLow = 0;
    bool hasQrxlevmin = false; int qrxlevmin = 0;
};

struct Si2quaterRest {
    bool present = false;
    int baInd = 0, threeGBaInd = 0, mpChangeMark = 0, index = 0, count = 0;
    bool hasMeasParam = false; int gsmReportType = 0, servingBandReporting = 0;
    bool hasNc = false; int ncOrder = 0;
    bool has3gNeighbours = false;     // a 3G neighbour cell description is present
    bool hasIndexStart3g = false; int indexStart3g = 0;
    std::vector<ThreeGFreq> threeG;   // FDD and TDD frequencies in the order of the message
    std::vector<int> fddUarfcn, tddUarfcn;   // the same UARFCNs without the cells
    std::vector<EutranGroup> eutran;  // 4G neighbours (Rel-8 additions), empty when the message carries none
    bool truncated = false;           // the tree ran past the end of the message: the lists hold what was read before
    bool has3gMeas = false; int qsearchI = 0;          // 3G measurement parameters description
};

// SI9 (0x04): the RACH control parameters (octets 4 - 6, the layout of SI1 / SI3); the rest octets (6 - 22) stay raw
struct Si9Info {
    bool present = false;
    int maxRetrans = 0;               // code 0 - 3 (1, 2, 4, 7 retransmissions)
    int txInteger = 0;                // code 0 - 15
    bool cellBarAccess = false, reestablishmentNotAllowed = false;
    uint16_t acBarred = 0;            // access control classes 0 - 15 (bit set: barred); bit 10 is reserved
};
// SI21 (0x46) rest octets: change mark, index / count and the extended access barring parameters
struct Si21Rest {
    bool present = false;
    int changeMark = 0, index = 0, count = 0;
    bool hasEab = false; int eabMask = 0, eabSubcategory = 0;   // EAB authorization mask (10 bits, one per access class 0 - 9), subcategory 0 - 3
};

struct GprsCellOptions {
    bool present = false;
    int nmo = 0, t3168 = 0, t3192 = 0, drxTimerMax = 0, accessBurstType = 0, controlAckType = 0, bsCvMax = 0;
    bool hasPan = false; int panDec = 0, panInc = 0, panMax = 0;
};
struct GprsPowerControl { bool present = false; int alpha = 0, tAvgW = 0, tAvgT = 0, pcMeasChan = 0, nAvgI = 0; };

struct SiExt {
    RestFlags si1, si3, si4;
    bool hasSi1 = false, hasSi3 = false, hasSi4 = false;
    Si4Cbch cbch;
    Si2terRest si2ter;
    Si2quaterRest si2q;               // the latest instance
    std::vector<Si2quaterRest> si2qParts;   // every instance seen for the current 3G_BA_IND, by SI2quater index (present = received)
    GprsCellOptions gprsOpts;
    GprsPowerControl gprsPower;
    bool hasSi9 = false; Frame23 si9{};   // SI9, SI21 and SI23 are also kept as raw octets
    Si9Info si9Info;
    bool hasSi21 = false; Frame23 si21{};
    Si21Rest si21Rest;
    bool hasSi23 = false; Frame23 si23{};
    bool hasSi7 = false, hasSi8 = false; RestFlags si7, si8;
    CellRest cellRest;                // SI3 / SI4 (SI4 with the CBCH elements skipped)
};

// Decode one frame (the 23 octets as received) into the state; returns true when the type is one of these.
bool applySiExt(const uint8_t* m23, SiExt& st);

// The pieces, for tests
Si4Cbch parseSi4Layout(const uint8_t* m23);
RestFlags parseRestSi3(const uint8_t* m23);                 // octet 19
RestFlags parseRestSi4(const uint8_t* m23, int at);         // SI4 at the index of Si4Cbch::restAt, SI7 / SI8 at 3
RestFlags parseRestSi1(const uint8_t* m23);                 // octet 19
Si2terRest parseRestSi2ter(const uint8_t* m23);             // octet 19
Si2quaterRest parseRestSi2quater(const uint8_t* m23);       // octet 3
Si9Info parseSi9(const uint8_t* m23);                         // octets 3 - 5
Si21Rest parseRestSi21(const uint8_t* m23);                 // octet 3
bool parseSi13Gprs(const uint8_t* m23, GprsCellOptions& o, GprsPowerControl& p);

} // namespace dect2::gsmr
