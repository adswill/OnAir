// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers receiver telemetry, shared by the receiver and the UI.
// Only what an LTE cell broadcasts to every phone is here: its identity, its operator, its radio set-up and its neighbours.
// The first members of CellTelemetry are copied into RxTelemetry (history plot, top bar): keep them and their meaning.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2 {

struct CellNeigh { int pci = 0, qOffsetDb = 0; };
struct CellInterFreq { int earfcn = 0, bwRb = 0, priority = -1, qRxLevMinDbm = 0, threshHighDb = 0, threshLowDb = 0; std::vector<CellNeigh> cells; };
struct CellSched { int periodRf = 0; std::vector<int> sibs; };
struct CellPciRange { int start = 0, count = 1; };   // SIB4 black-listed PCIs: first PCI and how many
struct CellMbmsArea { int areaId = 0, nonMbsfnSymbols = 1, notificationIndicator = 0, mcchRepetitionRf = 32, mcchOffset = 0, mcchModificationRf = 512, signallingMcs = 2; };   // SIB13 MBSFN area

// One LTE cell, keyed by its frequency and physical cell id
struct CellGeranGroup { int band = 0, startArfcn = 0, cellReselPrio = -1, qRxLevMinDbm = 0; std::vector<int> arfcns; };   // SIB7 carrier group

// SIB14 extended access barring for one PLMN (or the common one): category 0 a, 1 b, 2 c; barring = 10-bit AC bitmap (AC 0 is the MSB)
struct CellEab { bool present = false; int category = 0, barring = 0; };

struct CellTower {
    // found by the synchronisation signals and the MIB
    double freqHz = 0;            // the carrier (the raster frequency when the radio's frequency is known, else the offset from the dial)
    int earfcn = -1;              // -1: unknown (a file, or a frequency outside the band table)
    int band = 0;                 // from SIB1 when it was read, else the first band that holds the frequency (bandConfirmed false)
    bool bandConfirmed = false;   // SIB1's freqBandIndicator (or the only band above 64 that holds the frequency) says so
    std::vector<int> bandsAlso;   // the other bands that hold the frequency (2125 MHz: band 4 is also 1, 10, 65, 66)
    bool mfbi = false;            // bandsAlso is the cell's own multiBandInfoList from SIB1 (multiple frequency band indicator), not a guess
    int pci = 0;
    bool tdd = false, extCp = false;
    int nRb = 0, ports = 0, phichDur = 0, phichRes = 0;   // MIB: bandwidth in resource blocks, antenna ports, PHICH duration / Ng index
    int sfn = 0;                  // the last system frame number read
    int mibTail = 0;              // MIB bits 14 - 23: LTE-M schedulingInfoSIB1-BR (lteMibSib1Br(), cell_lte.h; 0 = no LTE-M), systemInfoUnchanged-BR
    // SIB1
    bool hasMib = false;          // the PBCH decoded at least once (else the cell is known from PSS / SSS only)
    bool hasSib1 = false;
    std::vector<std::string> plmns;   // "246-01", the first is the primary
    int mcc = -1, mnc = -1, mncDigits = 2;
    std::string op;               // operator name from the MCC-MNC table ("" unknown)
    uint32_t tac = 0;             // tracking area code
    uint32_t cellId = 0;          // 28 bits
    uint32_t enb = 0;             // eNB id (cellId >> 8)
    int sector = 0;               // cellId & 255
    bool barred = false, reservedOp = false;
    int qRxLevMinDbm = 0, pMaxDbm = -99;
    bool csgIndication = false, imsEmergency = false;   // SIB1: closed subscriber group cell, IMS emergency calls supported
    int sfAssign = -1, specialSf = -1;                  // SIB1 TDD: uplink-downlink and special subframe configuration (-1 absent)
    std::vector<CellSched> sched;
    int siWindowMs = 0, valueTag = -1;
    // SIB2
    bool hasSib2 = false;
    int refSignalPowerDbm = 0, pb = 0, ulEarfcn = -1, ulBwRb = 0, raPreambles = 0, modPeriodCoeff = 0, pagingCycleRf = 0;
    bool acBarring = false;
    bool acEmergencyBarred = false, acSignallingBarred = false, acDataBarred = false;
    int acSigFactor = -1, acSigTime = -1, acDataFactor = -1, acDataTime = -1;   // AC-BarringConfig enumeration indices (factor 0..15, time 0..7), -1 absent
    int t300 = 0, t310 = 0, n310 = 0, timeAlignMs = 0;
    // SIB6: UTRA carriers for reselection, one text line per FDD carrier
    bool hasSib6 = false;
    int tReselUtraSec = -1, sfMedium = -1, sfHigh = -1, tddCarriers = 0;
    std::vector<std::string> utraFdd;
    // SIB7: GERAN reselection (T-reselection in seconds, the carrier groups with their ARFCN sets)
    bool hasSib7 = false;
    int tReselGeran = 0;
    std::vector<CellGeranGroup> geran;
    // SIB3
    bool hasSib3 = false;
    int qHystDb = 0, prio = 0, sIntraDb = -1, sNonIntraDb = -1, threshServingLowDb = 0, tReselSec = 0;
    // SIB4 / SIB5
    bool hasSib4 = false, hasSib5 = false;
    std::vector<CellNeigh> intra;           // SIB4 intra-frequency neighbours
    std::vector<CellPciRange> black;        // SIB4 black-listed PCI ranges
    std::vector<CellInterFreq> inter;       // SIB5 other frequencies
    // SIB13
    bool hasSib13 = false;
    std::vector<CellMbmsArea> mbms;         // SIB13 MBSFN (MBMS) areas and their MCCH schedule
    // SIB14: extended access barring (EAB), the common set or one entry per SIB1 PLMN
    bool hasSib14 = false, eabCommon = false;
    CellEab eabCommonCfg;
    std::vector<CellEab> eabPlmns;          // same order as plmns; present false: this PLMN has no eab-Config
    int eabPerRsrp = -1;                    // eab-PerRSRP: 0 thresh0 .. 3 thresh3, -1 absent
    std::vector<int> sibsSeen;              // SIB numbers decoded (1 = SIB1)
    std::string hnbName;                    // SIB9
    bool hasTime = false; int64_t utcSec = 0; int dst = -1, leapSeconds = -128, localOffsetQh = -64;   // SIB16
    // measurements (dBFS: relative to the radio's full scale, not calibrated)
    float rsrpDb = -200, rsrqDb = -99, sinrDb = -99, pssDb = 0;
    double cfoHz = 0, clockPpm = 0;
    int64_t firstWall = 0, lastWall = 0;
    double lastSec = 0;
    uint64_t seen = 0;            // blocks in which it was found
    uint64_t siMsgs = 0;          // system information messages decoded
};
// A 5G Broadcast (FeMBMS) carrier: its PBCH holds a MIB-MBMS, so nRb is the dl-Bandwidth-MBMS in resource blocks and there are no antenna ports (ports 0).
inline bool cellMbms(const CellTower& c) { return c.hasMib && c.ports == 0 && c.nRb > 0; }
inline double cellBwMhz(const CellTower& c) { switch (c.nRb) { case 6: return 1.4; case 15: return 3; case 25: return 5; case 50: return 10; case 75: return 15; case 100: return 20; default: return c.nRb * 0.2; } }
// EAB barring bitmap as text: the barred access classes, "AC 0, 7, 9" (AC 0 is the most significant of the 10 bits), "none" when no bit is set
inline std::string cellEabAcText(int bitmap) {
    std::string t;
    for (int ac = 0; ac < 10; ac++) if ((bitmap >> (9 - ac)) & 1) t += (t.empty() ? "AC " : ", ") + std::to_string(ac);
    return t.empty() ? std::string("none") : t;
}
// EAB category as the letter of 36.331 (a, b, c); anything else is shown as the raw number
inline std::string cellEabCategoryName(int category) {
    return category == 0 ? "a" : category == 1 ? "b" : category == 2 ? "c" : std::to_string(category);
}

// A public warning read from SIB10/11/12: the same message from several cells is one entry
struct CellWarning { int64_t wallTime = 0; double sec = 0; int pci = -1, cells = 1, sib = 12; std::string plmn, category, text, lang; uint32_t messageId = 0, serial = 0; bool etws = false; };

struct CellEvent { int64_t wallTime = 0; double sec = 0; std::string text; };
struct CellCarrierSeen { double freqHz = 0; double widthHz = 0; float levelDb = 0; };   // an LTE-like block in the spectrum

struct CellTelemetry {
    uint64_t seq = 0;
    int state = 0;                // 0 no input yet, 1 searching, 2 a cell was found in the last 10 s
    double cfoHz = 0;             // of the strongest cell
    float snrDb = 0;              // SINR of the strongest cell
    float levelDb = -200;         // input power, dBFS
    bool dataValid = false;       // a cell was found in the last 10 s
    uint64_t blocksOk = 0;        // system information messages decoded
    uint64_t blocksBad = 0;       // SI-RNTI allocations whose transport block failed its CRC
    double timeSec = 0;
    double inputRate = 0;
    double centerHz = 0;          // the radio's centre (0: unknown)
    double dialOffsetHz = 0;
    uint64_t blocks = 0;          // capture blocks searched
    uint64_t retunes = 0;         // centre changes seen (scan progress)
    double lastBlockCenterHz = 0; // the centre of the last block searched
    std::vector<CellCarrierSeen> carriers;   // in the last block
    std::vector<CellTower> cells;            // most recently seen first
    std::vector<CellEvent> events;           // newest first, at most kCellLogMax
    std::vector<CellWarning> warnings;       // public warnings, newest first, at most kCellWarnMax
};

constexpr size_t kCellLogMax = 300;
constexpr size_t kCellWarnMax = 64;
constexpr size_t kCellMax = 400;

inline std::string cellSummary(const CellTelemetry& t) {
    if (t.state == 0) return "waiting for samples";
    size_t ops = 0, named = 0;
    std::vector<std::string> seen;
    for (const auto& c : t.cells) {
        if (!c.hasSib1 || c.plmns.empty()) continue;
        named++;
        bool dup = false;
        for (const auto& s : seen) if (s == c.plmns[0]) dup = true;
        if (!dup) { seen.push_back(c.plmns[0]); ops++; }
    }
    char b[160];
    snprintf(b, sizeof b, "%zu cell%s, %zu identified, %zu operator%s", t.cells.size(), t.cells.size() == 1 ? "" : "s", named, ops, ops == 1 ? "" : "s");
    return b;
}

} // namespace dect2
