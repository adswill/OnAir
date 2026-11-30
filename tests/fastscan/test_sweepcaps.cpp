// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sweep capabilities per radio, the hop plan (coverage, edge overlap, last hop), the smart-revisit order, and the HackRF sweep blocks.
#include "dect2/fastscan/fwsweep.h"
#include "dect2/fastscan/plan.h"
#include "dect2/fastscan/radio_caps.h"
#include <cmath>
#include <cstdio>
#include <map>

using namespace dect2::fastscan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static void testCaps() {
    const char* ids[] = {"rtlsdr", "airspy", "hackrf", "sdrplay", "pluto", "bladerf", "lime", "usrp", "airspyhf", "generic"};
    for (const char* id : ids) {
        const SweepCaps& c = sweepCapsById(id);
        CHECK(c.id == id && c.maxRateHz > 0 && c.usableFrac > 0 && c.usableFrac <= 1 && c.maxHz > c.minHz && c.settleSec > 0 && c.maxIfBwHz > 0);
        CHECK(discardSamplesFor(c, c.maxRateHz) > 0);
    }
    CHECK(sweepCapsById("nothing").id == "generic");
    CHECK(sweepCapsById("hackrf").hwSweep && !sweepCapsById("rtlsdr").hwSweep);
    CHECK(sweepCapsById("sdrplay").maxIfBwHz == 8e6 && sweepCapsById("sdrplay").dc == DcMode::None);
    CHECK(sweepCapsForBoard("HackRF One", 0).id == "hackrf" && sweepCapsForBoard("Lime SDR USB", 0).id == "lime" && sweepCapsForBoard("bladeRF 2.0", 0).id == "bladerf");
    CHECK(sweepCapsForBoard("Airspy HF+ Discovery", 0).id == "airspyhf" && sweepCapsForBoard("RSPdx", 0).id == "sdrplay" && sweepCapsForBoard("USRP B210", 0).id == "usrp");
    CHECK(sweepCapsForBoard("Airspy R2", 6e6).maxRateHz == 6e6);
    // wide USB 3 radios hop faster per MHz than the narrow ones; the hardware sweep is the fastest
    const double span = 1e9, dw = 0.001;
    const double rtl = estimateFullRangeSec(sweepCapsById("rtlsdr"), span, dw), air = estimateFullRangeSec(sweepCapsById("airspy"), span, dw);
    const double hk = estimateFullRangeSec(sweepCapsById("hackrf"), span, dw), lime = estimateFullRangeSec(sweepCapsById("lime"), span, dw);
    CHECK(rtl > air && air > hk && hk > 0 && lime > 0);
    printf("  full 1 GHz pass at 1 ms dwell: RTL-SDR %.2f s  Airspy %.2f s  SDRplay %.2f s  HackRF %.3f s  bladeRF %.3f s  Lime %.3f s  USRP %.3f s\n", rtl, air,
           estimateFullRangeSec(sweepCapsById("sdrplay"), span, dw), hk, estimateFullRangeSec(sweepCapsById("bladerf"), span, dw), lime,
           estimateFullRangeSec(sweepCapsById("usrp"), span, dw));
    // the profile carries the caps
    const RadioProfile p = profileForBoard("lime", 0);
    CHECK(p.id == "lime" && p.edgeOverlapFrac > 0 && p.minHz == sweepCapsById("lime").minHz);
    CHECK(radioProfile("hackrf").nativeSweep && radioProfile("rtlsdr").edgeOverlapFrac == 0);
}

static void testPlanOverlap() {
    // overlapping hops: no gaps, the seams share bins, the last hop is whole and ends at the end of the range
    for (const char* id : {"lime", "bladerf", "usrp"}) {
        const RadioProfile r = radioProfile(id);
        FastPlanConfig c;
        c.bands = {{100e6, 987.3e6}};
        c.binHz = 50000;
        const FastPlan p = planFast(c, r);
        CHECK(p.overlapBins > 0 && p.hops.size() > 10);
        CHECK(p.hops.front().firstBin == 0);
        for (size_t i = 1; i < p.hops.size(); i++) {
            const Hop& a = p.hops[i - 1];
            CHECK(p.hops[i].firstBin > a.firstBin && p.hops[i].firstBin <= a.firstBin + a.nBins);   // no gap
            if (i + 1 < p.hops.size()) CHECK(p.hops[i].firstBin == a.firstBin + p.binsPerHop - p.overlapBins);   // the seam overlaps by the margin
        }
        const Hop& last = p.hops.back();
        CHECK(last.nBins == p.binsPerHop);
        CHECK(std::fabs(last.hiHz - 987.3e6) <= p.binHz && last.firstBin + last.nBins == p.totalBins);
    }
    // no overlap (legacy profiles): contiguous hops, the last one ends at the range end
    const FastPlan q = planFast([] { FastPlanConfig c; c.bands = {{88e6, 108e6}}; return c; }(), radioProfile("rtlsdr"));
    CHECK(q.overlapBins == 0 && std::fabs(q.hops.back().hiHz - 108e6) <= q.binHz * 1.5);
    // a range narrower than one hop is one hop
    FastPlanConfig n; n.bands = {{145e6, 145.5e6}};
    CHECK(planFast(n, radioProfile("lime")).hops.size() == 1);
    // the DC bin is marked on zero-IF profiles and not on the low-IF one
    CHECK(planFast(n, radioProfile("lime")).hops[0].dcBin >= 0 && planFast(n, radioProfile("sdrplay")).hops[0].dcBin == -1);
}

static void testRevisit() {
    // each hop appears weight times, spread evenly; every hop at least once
    const std::vector<int> w = {1, 1, 4, 1, 1, 1, 1, 1};
    const std::vector<int> o = revisitOrder(w);
    CHECK(o.size() == 11);
    std::map<int, int> n;
    for (int h : o) n[h]++;
    CHECK(n[2] == 4 && n[0] == 1 && n[7] == 1 && n.size() == 8);
    int maxGap = 0, last = -1;
    for (size_t i = 0; i < o.size(); i++) if (o[i] == 2) { if (last >= 0) maxGap = std::max(maxGap, (int)i - last); last = (int)i; }
    CHECK(maxGap >= 1 && maxGap <= 4);   // a busy hop comes every few hops, not four times in a row
    CHECK(revisitOrder({0, -3}).size() == 2);
    // weights from the hit log
    FastPlanConfig c; c.bands = {{100e6, 200e6}}; c.binHz = 50000;
    const FastPlan p = planFast(c, radioProfile("lime"));
    std::vector<Hit> hits(3);
    hits[0].freqHz = 150.0e6; hits[0].active = true;
    hits[1].freqHz = 120.0e6; hits[1].lastSeen = 95;           // recent
    hits[2].freqHz = 180.0e6; hits[2].lastSeen = 10;           // old
    const std::vector<int> hw = hopWeights(p, hits, 100.0, 10.0, 4);
    int busy = 0;
    for (int x : hw) busy += x > 1;
    CHECK(hw.size() == p.hops.size() && busy >= 2 && busy <= 4);
    for (size_t i = 0; i < p.hops.size(); i++) {
        if (hits[2].freqHz >= p.hops[i].loHz && hits[2].freqHz <= p.hops[i].hiHz && !(hits[0].freqHz >= p.hops[i].loHz && hits[0].freqHz <= p.hops[i].hiHz)) CHECK(hw[i] == 1);
        if (hits[0].freqHz >= p.hops[i].loHz && hits[0].freqHz <= p.hops[i].hiHz) CHECK(hw[i] == 4);
    }
    for (int x : hopWeights(p, hits, 100.0, 10.0, 1)) CHECK(x == 1);   // factor 1: off
    // a long range with one busy hop: the busy hop is looked at 4x per cycle
    const std::vector<int> o2 = revisitOrder(hw);
    std::map<int, int> n2;
    for (int h : o2) n2[h]++;
    int mx = 0;
    for (auto& kv : n2) mx = std::max(mx, kv.second);
    CHECK(mx == 4 && n2.size() == p.hops.size());
}

int main() {
    testCaps();
    testPlanOverlap();
    testRevisit();
    if (gFail == 0) printf("sweepcaps: all passed\n");
    return gFail ? 1 : 0;
}
