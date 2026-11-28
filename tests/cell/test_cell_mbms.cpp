// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// 5G Broadcast (LTE-based FeMBMS, #441): the cell acquisition subframe (PSS, SSS and a PBCH carrying the MIB-MBMS, 15 kHz subcarriers) goes through the
// generator and the cell search in MBMS mode for several cell identities, bandwidth codes, carrier offsets and noise levels. Simulated signals only.
#include "dect2/cell/cell_gen.h"
#include "dect2/cell/cell_lte.h"
#include "../common/impair.h"
#include <cstdio>
#include <vector>
using namespace dect2;
using namespace dect2::cell;
#include "../common/test_util.h"

constexpr double kFs = 7.68e6;

int main() {
    struct Case { int pci, bwIdx, rb; double cfo, snr; int frames; };
    const Case cases[] = {
        {301, 7, 100, 2300, 10, 20}, {12, 4, 25, -4100, 6, 20}, {500, 0, 3, 1200, 3, 20}, {77, 2, 6, 5200, 10, 12}, {250, 6, 75, -800, 0, 20},
    };
    int k = 0;
    for (const Case& c : cases) {
        LteGenCfg g = cellTestCell(1, nullptr, c.pci);
        g.mbmsBwIdx = c.bwIdx;
        g.sibs.clear();
        g.pagingDci = false;
        g.seed = 31 + (uint32_t)k;
        g.sfn0 = 40 * (k + 1);
        std::vector<cf32> x = lteGenerate(g, c.frames);
        impair::shift(x, c.cfo, kFs);
        impair::noise(x, c.snr, 19 + (uint32_t)k);
        LteSearchOpts o;
        o.mbms = true;
        o.wantSi = false;
        const auto res = lteSearchDecode(x.data(), x.size(), kFs, 0, o);
        bool mib = false; int other = 0, bw = -1, sfnErr = -1;
        for (const auto& r : res) {
            if (r.found.pci != c.pci) { other++; continue; }
            if (r.mib.ok) { mib = true; bw = r.mib.mbmsBw; sfnErr = (r.mib.sfn - g.sfn0) & 1023; }
        }
        printf("  PCI %3d, %3d RB, offset %+5.0f Hz, SNR %4.1f dB: MIB-MBMS %d, bandwidth %d RB, SFN offset %d\n", c.pci, c.rb, c.cfo, c.snr, mib, bw, sfnErr);
        CHECK(other == 0, "case %d: %d cells that are not there", k, other);
        CHECK(mib && bw == c.rb, "case %d: MIB %d, bandwidth %d (sent %d)", k, mib, bw, c.rb);
        CHECK(sfnErr >= 0 && sfnErr <= 1, "case %d: SFN off by %d", k, sfnErr);
        k++;
    }
    return testSummary("cell mbms");
}
