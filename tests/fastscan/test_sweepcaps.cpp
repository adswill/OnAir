// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sweep capabilities per radio, the hop plan (coverage, edge overlap, last hop), the smart-revisit order, and the HackRF sweep blocks.
#include "dect2/fastscan/fwsweep.h"
#include "dect2/fastscan/plan.h"
#include "dect2/fastscan/quicktune.h"
#include "dect2/fastscan/radio_caps.h"
#include "dect2/sweep/settle_gate.h"
#include "dect2/source/lime_recal.h"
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

static void SdrplayScanMode() {
    // SDRplay scan mode: 8 MHz zero IF, a short settle, 7 MHz kept per hop, no DC mask
    const SweepCaps& sp = sweepCapsById("sdrplay");
    CHECK(sp.maxRateHz == 8e6 && sp.maxIfBwHz == 8e6 && sp.settleSec <= 0.006 && sp.usableFrac * sp.maxRateHz >= 6.5e6 && discardSamplesFor(sp, sp.maxRateHz) == 48000);
    // a hop on a scanning radio sends the frequency only; a normal retune, and the first open, also send the gain
    CHECK(!sdrplayHopUpdatesGain(true, true));
    CHECK(sdrplayHopUpdatesGain(true, false) && sdrplayHopUpdatesGain(false, true) && sdrplayHopUpdatesGain(false, false));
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

static void testSweepBlocks() {
    // synthetic sweep buffer: a 20 MHz step walk, a block with a bad marker, a truncated tail
    std::vector<uint8_t> buf(5 * kSweepBlockBytes + 100, 0);
    const uint64_t f0 = 2400000000ull;
    for (int blk : {0, 1, 2, 4}) {
        uint8_t* b = &buf[(size_t)blk * kSweepBlockBytes];
        b[0] = 0x7F; b[1] = 0x7F;
        const uint64_t f = f0 + (uint64_t)blk * 20000000ull;
        for (int i = 0; i < 8; i++) b[2 + i] = (uint8_t)(f >> (8 * i));
        reinterpret_cast<int8_t*>(b + 16)[0] = (int8_t)(blk * 10); reinterpret_cast<int8_t*>(b + 16)[1] = -64;
    }
    buf[2 * kSweepBlockBytes] = 0;   // block 2 loses its marker
    std::vector<double> centres; std::vector<float> firsts;
    const size_t n = parseSweepBuffer(buf.data(), buf.size(), 7.5e6, [&](double c, const dect2::cf32* s, size_t m) { centres.push_back(c); firsts.push_back(s[0].real()); CHECK(m == (kSweepBlockBytes - 16) / 2); });
    CHECK(n == 3 && centres.size() == 3);
    CHECK(std::fabs(centres[0] - 2407.5e6) < 1 && std::fabs(centres[1] - 2427.5e6) < 1 && std::fabs(centres[2] - 2487.5e6) < 1);
    CHECK(std::fabs(firsts[1] - 10.0f / 128) < 1e-6 && std::fabs(firsts[2] - 40.0f / 128) < 1e-6);
    // the 64-bit header frequency above 4 GHz survives
    std::vector<uint8_t> hi(kSweepBlockBytes, 0);
    hi[0] = hi[1] = 0x7F;
    const uint64_t f6 = 5925000000ull;
    for (int i = 0; i < 8; i++) hi[2 + i] = (uint8_t)(f6 >> (8 * i));
    double got = 0;
    parseSweepBuffer(hi.data(), hi.size(), 0, [&](double c, const dect2::cf32*, size_t) { got = c; });
    CHECK(got == 5925e6);
    // the plan: linear from the caps, interleaved on the 20 MHz step, fallback when the range fits one hop or the radio has no sweep
    FastPlanConfig w; w.bands = {{100e6, 1100e6}};
    const FwSweepPlan lin = planFirmwareSweep(w, radioProfile("hackrf")), il = planFirmwareSweep(w, radioProfile("hackrf"), true);
    CHECK(!lin.interleaved && std::fabs(lin.stepHz - 20e6) < 1 && std::fabs(lin.offsetHz - 10e6) < 1 && il.interleaved && std::fabs(il.stepHz - 20e6) < 1 && std::fabs(il.offsetHz - 7.5e6) < 1);
    CHECK(lin.loMhz == 100 && lin.hiMhz >= 1100 && il.hiMhz >= 1100 && il.hiMhz <= 1120);
    CHECK(firmwareSweepApplies(w, radioProfile("hackrf")));
    FastPlanConfig narrow; narrow.bands = {{145e6, 152e6}};
    CHECK(!firmwareSweepApplies(narrow, radioProfile("hackrf")) && !firmwareSweepApplies(w, radioProfile("rtlsdr")));
}

// RTL-SDR scan mode: 16 KiB USB transfers, and the samples after a retune are dropped by the retune timestamp, so the discard is a few
// scan blocks instead of one 256 KiB block (about 51 ms at 2.56 Msps).
static void testRtlScanModeBlocks() {
    using namespace dect2::sweep;
    const SweepCaps& rtl = sweepCapsById("rtlsdr");
    const double r = rtl.maxRateHz, settle = rtl.settleSec;
    CHECK(kScanBlockBytes == 16384 && kStreamBlockBytes == 262144);
    CHECK(std::fabs(blockSeconds(kStreamBlockBytes, r) - 16 * blockSeconds(kScanBlockBytes, r)) < 1e-12);   // 16 scan transfers per stream transfer
    CHECK(blockSeconds(kScanBlockBytes, r) <= settle && blockSeconds(kStreamBlockBytes, r) > settle);     // a scan block is a fraction of the settle, a stream block is more than it
    // retune at t = 0: block i (arriving at (i+1) block times) is clean from its start on; the leading blocks are the ones to discard
    const double blockSec = blockSeconds(kScanBlockBytes, r);
    double arrivals[40];
    for (int i = 0; i < 40; i++) arrivals[i] = (i + 1) * blockSec;
    const size_t k = blocksToDiscard(arrivals, 40, blockSec, 0.0, settle);
    CHECK(k >= 1 && k < 40);
    CHECK(k * blockSec >= settle - 1e-9 && (k - 1) * blockSec < settle);
    CHECK(discardSamplesFor(rtl, r) > 0);
}

// LimeSDR retune: a normal retune recalibrates after a big move; a scanner's hops (scan mode) only across the LNA crossover (1.5 GHz on the USB board)
static void testLimeNoCalPerHop() {
    const double x = 1.5e9;
    // normal: a move of more than a tenth of the calibration frequency, or across the crossover
    CHECK(limeRecalNeeded(200e6, 100e6, x, false));
    CHECK(!limeRecalNeeded(105e6, 100e6, x, false));
    CHECK(limeRecalNeeded(1.6e9, 1.4e9, x, false));
    // scan mode: the same big move inside one input does not recalibrate per hop
    CHECK(!limeRecalNeeded(200e6, 100e6, x, true));
    CHECK(!limeRecalNeeded(900e6, 100e6, x, true));
    // scan mode: crossing the crossover (the band edge) still recalibrates, both ways
    CHECK(limeRecalNeeded(1.6e9, 1.4e9, x, true));
    CHECK(limeRecalNeeded(1.4e9, 1.6e9, x, true));
    // no calibration made yet: nothing to redo
    CHECK(!limeRecalNeeded(200e6, 0, x, false) && !limeRecalNeeded(1.6e9, 0, x, true));
}

// HF direct sampling (RX-888): the HF input below half its clock is one capture, so the band is one hop with no retune between parts; the VHF
// input above it passes an 8 MHz IF, so its hops are that wide; the other radios have no direct limit.
static void testDirectSampling() {
    const RadioProfile rx = profileForBoard("RX888mk2", 0);
    CHECK(rx.id == "rx888" && std::fabs(rx.directMaxHz - 32e6) < 1 && std::fabs(rx.ifBwHz - 8e6) < 1);
    FastPlanConfig hf;
    hf.bands = {{0.5e6, 30e6}};
    const FastPlan one = planFast(hf, rx);
    CHECK(one.hops.size() == 1 && one.order.size() == 1 && one.overlapBins == 0);
    CHECK(one.hops[0].loHz <= 0.5e6 + one.binHz && one.hops[0].hiHz >= 30e6 - one.binHz);
    FastPlanConfig crop = hf;   // a narrow crop would split the band on the usable width; direct sampling keeps it whole
    crop.cropFrac = 0.4;
    CHECK(planFast(crop, rx).hops.size() == 1);
    FastPlanConfig vhf;
    vhf.bands = {{100e6, 987e6}};
    const FastPlan v = planFast(vhf, rx);
    CHECK(v.hops.size() > 100 && (double)v.binsPerHop * v.binHz <= 8e6 + v.binHz);
    CHECK(radioProfile("hackrf").directMaxHz == 0 && std::fabs(radioProfile("rtlsdr").ifBwHz - 2.4e6) < 1);
}

static void testBladeQuickTuneTable() {
    // one entry per hop centre of the scan; a lookup by frequency finds the hop, a frequency between hops finds none
    const std::vector<double> cs = quickTuneCentres(2400e6, 2480e6, 20e6);   // 2400, 2420, 2440, 2460, 2480 MHz
    CHECK(cs.size() == 5 && cs.front() == 2400e6 && std::fabs(cs.back() - 2480e6) < 1);
    QuickTuneTable<int> t;   // the entry is the hop index here; the bladeRF driver stores the library's quick-tune parameters
    t.build(cs, [&](double hz, int& e) { e = (int)std::llround((hz - 2400e6) / 20e6); return true; });
    CHECK(t.size() == cs.size());
    const int* a = t.find(2440.2e6, 1e6);
    CHECK(a && *a == 2);
    CHECK(!t.find(2430e6, 1e6));   // 10 MHz from both neighbours
    // a hop the driver cannot prepare has no entry; the other hops still find theirs
    QuickTuneTable<int> u;
    u.build(cs, [&](double hz, int& e) { if (hz == 2420e6) return false; e = 1; return true; });
    CHECK(u.size() == 4 && !u.find(2420e6, 1e6) && u.find(2440e6, 1e6) && u.find(2400e6, 1e6));
    // a step of 0 or a one-hop range is one centre at the low end
    CHECK(quickTuneCentres(2400e6, 2480e6, 0).size() == 1 && quickTuneCentres(2400e6, 2400e6, 20e6).size() == 1);
}

int main() {
    testLimeNoCalPerHop();
    testCaps();
    SdrplayScanMode();
    testPlanOverlap();
    testDirectSampling();
    testRevisit();
    testSweepBlocks();
    testRtlScanModeBlocks();
    testBladeQuickTuneTable();
    if (gFail == 0) printf("sweepcaps: all passed\n");
    return gFail ? 1 : 0;
}
