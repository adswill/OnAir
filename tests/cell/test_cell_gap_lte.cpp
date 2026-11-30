// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers, LTE broadcast system information that was decoded but not shown: SIB1 P-max, CSG indication, IMS emergency support and
// TDD configuration; SIB2 access barring (emergency, signalling and data; factor and time as raw enumeration indices); SIB4 black-listed
// PCI ranges. Each field is written with the same UPER description the receiver reads (cell_asn.cpp), then read back. Simulated only.
#include "dect2/cell/cell_asn.h"
#include <cstdio>
#include <utility>
using namespace dect2;
using namespace dect2::cell;
#include "../common/test_util.h"

int main() {
    // barring text: factor index 0..15 is p00..p95, time index 0..7 is s4..s512 (36.331 AC-BarringConfig); nothing when not sent
    CHECK(lteBarringText(-1, -1).empty(), "no barring config: empty text");
    CHECK(lteBarringText(9, 2) == "60 %, 16 s", "barring text p60/s16: %s", lteBarringText(9, 2).c_str());
    CHECK(lteBarringText(0, 7) == "0 %, 512 s", "barring text p00/s512: %s", lteBarringText(0, 7).c_str());
    CHECK(lteBarringText(15, 0) == "95 %, 4 s", "barring text p95/s4: %s", lteBarringText(15, 0).c_str());
    CHECK(lteBarringText(16, 0).empty(), "factor index out of range: empty");

    // SIB2: signalling barred (factor 9, time 2), emergency barred, data config with factor 15 (95 %% allowed) and time 7
    {
        LteSib2 s2;
        s2.acBarring = true; s2.acEmergencyBarred = true;
        s2.acSignallingBarred = true; s2.acSigFactor = 9; s2.acSigTime = 2;
        s2.acDataBarred = true; s2.acDataFactor = 15; s2.acDataTime = 7;
        s2.refSignalPowerDbm = -10; s2.pb = 1; s2.numRaPreambles = 8; s2.preambleTransMax = 6;
        s2.raRespWindow = 5; s2.pagingCycleRf = 128; s2.modPeriodCoeff = 4; s2.rootSeqIndex = 22;
        s2.prachConfigIndex = 3; s2.n1PucchAn = 2; s2.p0NominalPusch = -70; s2.alpha = 5; s2.p0NominalPucch = -100;
        s2.timeAlignMs = 1280; s2.ulEarfcn = -1; s2.ulBwRb = 25; s2.addSpectrumEmission = 1;
        const Bits msg = lteEncodeSi(&s2, nullptr, nullptr, nullptr);
        LteBcch out;
        CHECK(lteParseBcch(msg, out) && out.has2, "SIB2 with barring parses");
        CHECK(out.sib2.acBarring && out.sib2.acEmergencyBarred, "emergency barred read back");
        CHECK(out.sib2.acSignallingBarred && out.sib2.acSigFactor == 9 && out.sib2.acSigTime == 2, "signalling factor 9 time 2: %d %d", out.sib2.acSigFactor, out.sib2.acSigTime);
        CHECK(out.sib2.acDataFactor == 15 && out.sib2.acDataTime == 7 && !out.sib2.acDataBarred, "data factor 15 time 7: %d %d", out.sib2.acDataFactor, out.sib2.acDataTime);
    }

    // SIB4: black-listed PCIs, one single PCI and a range of 8
    {
        LteSib4 s4;
        s4.black = {{100, 1}, {200, 8}};
        const Bits msg = lteEncodeSi(nullptr, nullptr, &s4, nullptr);
        LteBcch out;
        CHECK(lteParseBcch(msg, out) && out.has4, "SIB4 with black list parses");
        CHECK(out.sib4.black.size() == 2, "two black-list entries: %zu", out.sib4.black.size());
        if (out.sib4.black.size() == 2) {
            CHECK(out.sib4.black[0] == std::make_pair(100, 1), "single PCI 100");
            CHECK(out.sib4.black[1] == std::make_pair(200, 8), "PCI range 200 count 8");
        }
    }

    // SIB1: P-max, CSG indication, IMS emergency (v920 extension) and TDD configuration
    {
        LteSib1 s1;
        Plmn p; p.mcc = 246; p.mnc = 1; p.mncDigits = 2;
        s1.plmns = {p}; s1.tac = 1234; s1.cellId = 0x0ABCDE; s1.band = 1;
        s1.pMax = -10; s1.csgIndication = true; s1.imsEmergency = true;
        s1.tdd = true; s1.sfAssign = 2; s1.specialSf = 7;
        s1.siWindowMs = 20; s1.valueTag = 3;
        LteSib1::Sched sc; sc.periodRf = 8; sc.sibs = {3};
        s1.sched = {sc};
        const Bits msg = lteEncodeSib1(s1);
        LteBcch out;
        CHECK(lteParseBcch(msg, out) && out.isSib1, "SIB1 parses");
        CHECK(out.sib1.pMax == -10, "P-max -10 dBm: %d", out.sib1.pMax);
        CHECK(out.sib1.csgIndication && out.sib1.imsEmergency, "CSG and IMS emergency flags");
        CHECK(out.sib1.tdd && out.sib1.sfAssign == 2 && out.sib1.specialSf == 7, "TDD config 2 and special 7: %d %d", out.sib1.sfAssign, out.sib1.specialSf);
    }
    return testSummary("cell gap lte");
}
