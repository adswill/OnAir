// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers, LTE SIB14 (36.331 SystemInformationBlockType14-r11): the extended access barring (EAB) parameters, in the common form and
// the per-PLMN form. The messages are laid out bit by bit from the ASN.1 (spec line 18144), wrapped as a sib14 open type of a system
// information message, then parsed. Simulated only.
#include "dect2/cell/cell_asn.h"
#include <cstdio>
using namespace dect2;
using namespace dect2::cell;
#include "../common/test_util.h"

// wraps a SIB14 body (already padded to octets) as the sole SIB of a system information message: SIB14 is extension alternative index 2
static Bits siMessage(const Bits& sib) {
    BitWriter w;
    w.bit(0); w.bit(0); w.bit(0); w.bit(0);
    w.range(1, 1, 32);
    w.bit(1); w.bit(0); w.u(2, 6);      // extension alternative, index 2 = sib14-r11
    w.u((uint32_t)(sib.size() / 8), 8);
    for (int b : sib) w.bit(b != 0);
    w.padOctet();
    return w.bits();
}

int main() {
    // eab-Common, category b, AC 0, AC 7 and AC 9 barred; eab-PerRSRP thresh2 in the extension addition
    BitWriter a;
    a.bit(1);                           // extension marker set
    a.bit(1); a.bit(0);                 // eab-Param present, no lateNonCriticalExtension
    a.bit(0);                           // CHOICE index 0: eab-Common
    a.range(1, 0, 2);                   // category b
    a.u(0x205, 10);                     // barring bitmap 1000000101: AC 0, AC 7 and AC 9
    a.bit(0); a.u(0, 6);                // extension additions: one, present below
    a.bit(1);                           // the addition (eab-PerRSRP-r15) is present
    BitWriter open;
    open.bit(1); open.u(2, 2);          // eab-PerRSRP present, thresh2
    open.padOctet();
    a.u((uint32_t)(open.bits().size() / 8), 8);
    for (int b : open.bits()) a.bit(b != 0);
    a.padOctet();

    LteBcch out;
    CHECK(lteParseBcch(siMessage(a.bits()), out), "system information with SIB14 (common) parses");
    CHECK(out.has14, "SIB14 read");
    bool seen14 = false;
    for (int n : out.sibsSeen) if (n == 14) seen14 = true;
    CHECK(seen14, "SIB14 listed among the SIBs seen");
    CHECK(out.sib14.hasCommon && !out.sib14.hasPerPlmn, "eab-Common form, not per PLMN");
    CHECK(out.sib14.common.category == 1, "category b: %d", out.sib14.common.category);
    CHECK(out.sib14.common.barring == 0x205, "barring bitmap 1000000101: %d", out.sib14.common.barring);
    CHECK(out.sib14.perRsrp == 2, "eab-PerRSRP thresh2: %d", out.sib14.perRsrp);

    // eab-PerPLMN-List with two entries: the first has no eab-Config, the second is category a with every AC barred, no extensions
    BitWriter p;
    p.bit(0);                           // no extension marker
    p.bit(1); p.bit(0);                 // eab-Param present, no lateNonCriticalExtension
    p.bit(1);                           // CHOICE index 1: eab-PerPLMN-List
    p.range(2, 1, 6);                   // two PLMN entries
    p.bit(0);                           // first entry: eab-Config absent
    p.bit(1); p.range(0, 0, 2); p.u(0x3FF, 10);   // second entry: category a, all ACs 0..9 barred
    p.padOctet();

    LteBcch pm;
    CHECK(lteParseBcch(siMessage(p.bits()), pm), "system information with SIB14 (per PLMN) parses");
    CHECK(pm.has14 && pm.sib14.hasPerPlmn && !pm.sib14.hasCommon, "per-PLMN form");
    CHECK(pm.sib14.perPlmn.size() == 2, "two PLMN entries: %d", (int)pm.sib14.perPlmn.size());
    if (pm.sib14.perPlmn.size() == 2) {
        CHECK(!pm.sib14.perPlmn[0].present, "first PLMN has no eab-Config");
        CHECK(pm.sib14.perPlmn[1].present && pm.sib14.perPlmn[1].cfg.category == 0 && pm.sib14.perPlmn[1].cfg.barring == 0x3FF,
              "second PLMN category a, all barred: %d %d", pm.sib14.perPlmn[1].cfg.category, pm.sib14.perPlmn[1].cfg.barring);
    }
    CHECK(pm.sib14.perRsrp == -1, "no eab-PerRSRP: %d", pm.sib14.perRsrp);
    return testSummary("cell sib14");
}
