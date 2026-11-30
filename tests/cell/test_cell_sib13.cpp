// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers, LTE SIB13 (36.331 SystemInformationBlockType13-r9): the MBSFN (MBMS) areas and the MCCH change notification. The message
// is hand-built here bit by bit from the ASN.1 (spec lines 18117 and 37344), wrapped as a sib13-v920 open type of a system information
// message, then parsed. Simulated only.
#include "dect2/cell/cell_asn.h"
#include <cstdio>
using namespace dect2;
using namespace dect2::cell;
#include "../common/test_util.h"

int main() {
    // SystemInformationBlockType13-r9: extension marker set, no lateNonCriticalExtension, two areas
    BitWriter sib;
    sib.bit(1); sib.bit(0);             // extension marker set, no lateNonCriticalExtension
    sib.range(2, 1, 8);                 // mbsfn-AreaInfoList-r9: SIZE (1..8), two entries
    // area 1: id 7, non-MBSFN region s2, notificationIndicator 3, mcch rf128, offset 5, modification rf1024, sf-AllocInfo 101010, MCS n13
    sib.bit(0);                         // MBSFN-AreaInfo-r9 extension marker
    sib.range(7, 0, 255); sib.bit(1); sib.range(3, 0, 7);
    sib.range(2, 0, 3); sib.range(5, 0, 10); sib.bit(1); sib.u(42, 6); sib.range(2, 0, 3);
    // area 2: id 200, non-MBSFN region s1, notificationIndicator 0, mcch rf32, offset 0, modification rf512, sf-AllocInfo 000001, MCS n19
    sib.bit(0);
    sib.range(200, 0, 255); sib.bit(0); sib.range(0, 0, 7);
    sib.range(0, 0, 3); sib.range(0, 0, 10); sib.bit(0); sib.u(1, 6); sib.range(3, 0, 3);
    // notificationConfig-r9: repetition n4, offset 9, notificationSF-Index 6
    sib.bit(1); sib.range(9, 0, 10); sib.range(6, 1, 6);
    sib.bit(0); sib.u(0, 6); sib.bit(0);   // extension additions: one, not present (normally small length 1, empty bitmap)
    sib.padOctet();

    // the SI message: messageClassExtension, c1, criticalExtensions and the SIB list, then the SIB13 as an open alternative (index 1)
    BitWriter w;
    w.bit(0); w.bit(0); w.bit(0); w.bit(0);
    w.range(1, 1, 32);
    BitWriter open;
    open.bits() = sib.bits();
    open.padOctet();
    w.bit(1); w.bit(0); w.u(1, 6);      // extension alternative, index 1 = sib13-v920
    w.u((uint32_t)(open.bits().size() / 8), 8);
    for (int b : open.bits()) w.bit(b != 0);
    w.padOctet();

    LteBcch out;
    CHECK(lteParseBcch(w.bits(), out), "system information with SIB13 parses");
    CHECK(out.has13, "SIB13 read");
    bool seen13 = false;
    for (int n : out.sibsSeen) if (n == 13) seen13 = true;
    CHECK(seen13, "SIB13 listed among the SIBs seen");
    CHECK(out.sib13.areas.size() == 2, "two MBSFN areas: %d", (int)out.sib13.areas.size());
    if (out.sib13.areas.size() == 2) {
        const LteMbsfnArea& a = out.sib13.areas[0];
        const LteMbsfnArea& b = out.sib13.areas[1];
        CHECK(a.areaId == 7 && a.nonMbsfnSymbols == 2 && a.notificationIndicator == 3, "area 1 id, non-MBSFN s2, indicator 3: %d %d %d", a.areaId, a.nonMbsfnSymbols, a.notificationIndicator);
        CHECK(a.mcchRepetitionRf == 128 && a.mcchOffset == 5 && a.mcchModificationRf == 1024, "area 1 MCCH rf128 offset 5 modification rf1024: %d %d %d", a.mcchRepetitionRf, a.mcchOffset, a.mcchModificationRf);
        CHECK(a.sfAllocInfo == 42 && a.signallingMcs == 13, "area 1 sf-AllocInfo 42 and MCS n13: %d %d", a.sfAllocInfo, a.signallingMcs);
        CHECK(b.areaId == 200 && b.nonMbsfnSymbols == 1 && b.notificationIndicator == 0, "area 2 id 200, non-MBSFN s1: %d %d %d", b.areaId, b.nonMbsfnSymbols, b.notificationIndicator);
        CHECK(b.mcchRepetitionRf == 32 && b.mcchOffset == 0 && b.mcchModificationRf == 512, "area 2 MCCH rf32 offset 0 modification rf512: %d %d %d", b.mcchRepetitionRf, b.mcchOffset, b.mcchModificationRf);
        CHECK(b.sfAllocInfo == 1 && b.signallingMcs == 19, "area 2 sf-AllocInfo 1 and MCS n19: %d %d", b.sfAllocInfo, b.signallingMcs);
    }
    CHECK(out.sib13.notificationRepetition == 4 && out.sib13.notificationOffset == 9 && out.sib13.notificationSfIndex == 6,
          "MBMS notification n4 offset 9 SF index 6: %d %d %d", out.sib13.notificationRepetition, out.sib13.notificationOffset, out.sib13.notificationSfIndex);
    return testSummary("cell sib13");
}
