// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LTE SIB6 (36.331 SystemInformationBlockType6): the UTRA FDD carrier list and T-Reselection, decoded from a hand-built system
// information message. The bits are written field by field from the ASN.1 in the spec (clause 6.3.1, lines 17557-17640).
#include "dect2/cell/cell_asn.h"
#include <cstdio>
using namespace dect2;
using namespace dect2::cell;
#include "../common/test_util.h"

// SI message holding one SIB6 (type 4 in SI-TypeInfo): two UTRA FDD carriers, the second without cellReselectionPriority,
// no TDD list, T-Reselection 2 s, speed scale factors 0.5 / 1.0. withExt adds a lateNonCriticalExtension open type.
static Bits siSib6(bool withExt) {
    BitWriter w;
    w.bit(0); w.bit(0); w.bit(0); w.bit(0);             // messageClassExtension, c1, criticalExtensions, nonCriticalExtension absent
    w.range(1, 1, 32);                                  // one SI message entry
    w.bit(0); w.u(4, 4);                                // SI entry: not extended, SIB6
    w.bit(withExt);                                     // SIB6 extension marker
    w.bit(1); w.bit(0); w.bit(1);                       // carrierFreqListUTRA-FDD, carrierFreqListUTRA-TDD (absent), t-ReselectionUTRA-SF
    w.range(2, 1, 16);                                  // two UTRA FDD carriers
    w.bit(0); w.bit(1);                                 // carrier 1: not extended, cellReselectionPriority present
    w.u(2850, 14); w.range(5, 0, 7); w.u(12, 5); w.u(8, 5);  // ARFCN, priority 5, threshX-High 12, threshX-Low 8
    w.range(-50, -60, -13); w.range(33, -50, 33); w.range(-18, -24, 0);   // q-RxLevMin -50, p-MaxUTRA 33, q-QualMin -18
    w.bit(0); w.bit(0);                                 // carrier 2: not extended, no priority
    w.u(1000, 14); w.u(0, 5); w.u(31, 5);               // ARFCN 1000, thresholds 0 and 31
    w.range(-13, -60, -13); w.range(-50, -50, 33); w.range(0, -24, 0);
    w.range(2, 0, 7);                                   // t-ReselectionUTRA: 2 s
    w.u(1, 2); w.u(3, 2);                               // sf-Medium 0.5, sf-High 1.0
    if (withExt) {                                      // extension bitmap: one addition, present; open type of 2 octets
        w.bit(0); w.u(0, 6); w.bit(1); w.u(2, 8); w.u(0xAB, 8); w.u(0xCD, 8);
    }
    w.padOctet();
    return w.bits();
}

static void checkSib6(const Bits& msg, const char* name) {
    LteBcch out;
    bool ok = lteParseBcch(msg, out);
    CHECK(ok, "%s: message parses", name);
    CHECK(out.has6, "%s: SIB6 decoded", name);
    CHECK(out.sibsSeen.size() == 1 && out.sibsSeen[0] == 6, "%s: only SIB6 listed", name);
    const LteSib6& s = out.sib6;
    CHECK(s.fdd.size() == 2, "%s: two UTRA FDD carriers, got %d", name, (int)s.fdd.size());
    if (s.fdd.size() == 2) {
        const LteUtraFdd& a = s.fdd[0];
        const LteUtraFdd& b = s.fdd[1];
        CHECK(a.carrierFreq == 2850 && a.cellReselPrio == 5, "carrier 1 ARFCN 2850 priority 5: %d %d", a.carrierFreq, a.cellReselPrio);
        CHECK(a.threshHigh == 12 && a.threshLow == 8, "carrier 1 thresholds 12 and 8: %d %d", a.threshHigh, a.threshLow);
        CHECK(a.qRxLevMinDbm == -99, "carrier 1 q-RxLevMin -50 gives 2 * -50 + 1 = -99 dBm: %d", a.qRxLevMinDbm);
        CHECK(a.pMaxUtra == 33 && a.qQualMin == -18, "carrier 1 p-MaxUTRA 33 q-QualMin -18: %d %d", a.pMaxUtra, a.qQualMin);
        CHECK(b.carrierFreq == 1000 && b.cellReselPrio == -1, "carrier 2 ARFCN 1000 without priority: %d %d", b.carrierFreq, b.cellReselPrio);
        CHECK(b.threshHigh == 0 && b.threshLow == 31, "carrier 2 thresholds 0 and 31: %d %d", b.threshHigh, b.threshLow);
        CHECK(b.qRxLevMinDbm == -25 && b.pMaxUtra == -50 && b.qQualMin == 0, "carrier 2 q-RxLevMin -13, p-MaxUTRA -50, q-QualMin 0: %d %d %d",
              b.qRxLevMinDbm, b.pMaxUtra, b.qQualMin);
    }
    CHECK(s.tdd == 0, "no TDD carriers: %d", s.tdd);
    CHECK(s.tReselUtraSec == 2, "T-Reselection 2 s: %d", s.tReselUtraSec);
    CHECK(s.sfMedium == 1 && s.sfHigh == 3, "speed scale factors 1 and 3: %d %d", s.sfMedium, s.sfHigh);
}

int main() {
    checkSib6(siSib6(false), "SIB6 without extension");
    checkSib6(siSib6(true), "SIB6 with a late extension");
    return testSummary("cell sib6");
}
