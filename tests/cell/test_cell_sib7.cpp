// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers, LTE SIB7 (36.331 6.3.1): t-ReselectionGERAN and the GERAN carrier groups, with the ARFCN set of each group as an
// equally spaced list, a bitmap and an explicit list. The message is laid out bit by bit from the ASN.1 in the spec text, not with the
// receiver's own coder, then read back by lteParseBcch. Simulated only.
#include "dect2/cell/cell_asn.h"
#include <vector>
using namespace dect2;
using namespace dect2::cell;
#include "../common/test_util.h"

int main() {
    BitWriter w;
    // BCCH-DL-SCH-Message: messageClassExtension 0, c1 systemInformation, criticalExtensions 0, SystemInformation extension marker 0
    w.u(0, 4);
    w.u(0, 5);                          // sib-TypeAndInfo SIZE (1..32): one entry, n - 1 in 5 bits
    w.bit(0); w.u(5, 4);                // not an extension alternative; index 5 is sib7 (sib2 = 0)

    // SystemInformationBlockType7: extension marker, presence of t-ReselectionGERAN-SF and carrierFreqsInfoList
    w.bit(0); w.bit(1); w.bit(1);
    w.u(2, 3);                          // t-ReselectionGERAN 2 s
    w.u(1, 2); w.u(3, 2);               // sf-Medium oDot5, sf-High lDot0
    w.u(2, 4);                          // three carrier groups, n - 1 in 4 bits

    // group 1: 975 dcs1800, followingARFCNs equally spaced (spacing 2, 3 more): 975, 977, 979, 981
    w.bit(0);                           // CarrierFreqsInfoGERAN extension marker
    w.u(975, 10); w.bit(0);             // startingARFCN, bandIndicator dcs1800
    w.u(1, 2); w.u(1, 3); w.u(3, 5);    // equallySpacedARFCNs: arfcn-Spacing 2 (1 = 2 - 1), numberOfFollowingARFCNs 3
    w.bit(1); w.bit(0);                 // cellReselectionPriority present, p-MaxGERAN absent
    w.u(5, 3);                          // cellReselectionPriority 5
    w.u(0xA5, 8);                       // ncc-Permitted
    w.u(20, 6);                         // q-RxLevMin 20: 2 x 20 - 115 = -75 dBm
    w.u(10, 5); w.u(3, 5);              // threshX-High, threshX-Low

    // group 2: 512 pcs1900, bitmap of one octet 1010 0001: 512, then 512 + 1, 512 + 3, 512 + 8
    w.bit(0);
    w.u(512, 10); w.bit(1);             // startingARFCN, bandIndicator pcs1900
    w.u(2, 2); w.u(0, 4); w.u(0xA1, 8); // variableBitMapOfARFCNs, one octet
    w.bit(0); w.bit(1);                 // cellReselectionPriority absent, p-MaxGERAN present
    w.u(0xFF, 8);                       // ncc-Permitted
    w.u(0, 6);                          // q-RxLevMin 0: -115 dBm
    w.u(30, 6);                         // p-MaxGERAN
    w.u(0, 5); w.u(31, 5);              // threshX-High, threshX-Low

    // group 3: 1000 dcs1800, explicit list of two: 7, 9
    w.bit(0);
    w.u(1000, 10); w.bit(0);
    w.u(0, 2); w.u(2, 5); w.u(7, 10); w.u(9, 10);   // explicitListOfARFCNs, SIZE (0..31) with 2 entries
    w.bit(0); w.bit(0);                 // no optional commonInfo fields
    w.u(1, 8);                          // ncc-Permitted
    w.u(45, 6);                         // q-RxLevMin 45: 90 - 115 = -25 dBm
    w.u(0, 5); w.u(0, 5);               // threshX-High, threshX-Low
    w.padOctet();

    LteBcch out;
    const bool parsed = lteParseBcch(w.bits(), out);
    CHECK(parsed, "the hand-built SIB7 message parses");
    CHECK(out.has7 && out.sibsSeen.size() == 1 && out.sibsSeen[0] == 7, "SIB7 is the entry read: has7 %d", (int)out.has7);
    CHECK(out.sib7.tReselGeran == 2, "t-ReselectionGERAN 2 s: %d", out.sib7.tReselGeran);
    CHECK(out.sib7.groups.size() == 3, "three carrier groups: %zu", out.sib7.groups.size());
    if (out.sib7.groups.size() == 3) {
        const auto& g0 = out.sib7.groups[0];
        const std::vector<int> want0 = {975, 977, 979, 981};
        CHECK(g0.startArfcn == 975 && g0.band == 0 && g0.arfcns == want0, "group 1: start 975, dcs1800, equally spaced set");
        CHECK(g0.cellReselPrio == 5 && g0.qRxLevMinDbm == -75, "group 1: priority 5, q-RxLevMin -75 dBm: %d %d", g0.cellReselPrio, g0.qRxLevMinDbm);

        const auto& g1 = out.sib7.groups[1];
        const std::vector<int> want1 = {512, 513, 515, 520};
        CHECK(g1.startArfcn == 512 && g1.band == 1 && g1.arfcns == want1, "group 2: bitmap set 512, 513, 515, 520 on pcs1900");
        CHECK(g1.cellReselPrio == -1 && g1.qRxLevMinDbm == -115, "group 2: no priority, q-RxLevMin -115 dBm: %d %d", g1.cellReselPrio, g1.qRxLevMinDbm);

        const auto& g2 = out.sib7.groups[2];
        const std::vector<int> want2 = {1000, 7, 9};
        CHECK(g2.startArfcn == 1000 && g2.band == 0 && g2.arfcns == want2, "group 3: explicit list 1000, 7, 9");
        CHECK(g2.cellReselPrio == -1 && g2.qRxLevMinDbm == -25, "group 3: no priority, q-RxLevMin -25 dBm: %d", g2.qRxLevMinDbm);
    }
    return testSummary("cell sib7");
}
