// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scanner spur database and comb detector (4.9): a band of a comb, steady spurs and two real AM signals never opens on the first two.
#include "dect2/scan/comb.h"
#include "dect2/scan/spur_db.h"
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <sstream>
#include <vector>
using namespace dect2::scan;
#include "../common/test_util.h"

static uint32_t rngState = 12345;
static float jitter(float amp) {   // deterministic, uniform in [-amp, amp]
    rngState = rngState * 1664525u + 1013904223u;
    return amp * ((float)(rngState >> 8) / (float)(1u << 23) - 1.0f);
}

static const double kBin = 1000;
static const double kAm1 = 5.9e6, kAm2 = 6.5e6;

static std::vector<SweepPeak> band() {
    std::vector<SweepPeak> pk;
    for (int k = 0; k < 12; k++) pk.push_back({3.2e6 + k * 50e3, -60.0f + jitter(2.0f), 1});   // switching-supply comb
    pk.push_back({4.123e6, -70.0f + jitter(0.2f), 1});                                         // three steady spurs
    pk.push_back({7.777e6, -72.0f + jitter(0.2f), 1});
    pk.push_back({9.345e6, -68.0f + jitter(0.2f), 2});
    pk.push_back({kAm1, -50.0f + jitter(4.0f), 8});                                            // two real AM signals: wide, level moves
    pk.push_back({kAm2, -52.0f + jitter(4.0f), 8});
    return pk;
}

static bool near(double f, double g) { return std::fabs(f - g) <= kBin; }

static void combZeroOpens() {
    SpurParams sp; sp.binHz = kBin;
    CombParams cp; cp.binHz = kBin;
    SpurDb db(sp);
    int leaked = 0, am1 = 0, am2 = 0, sweeps = 200;
    for (int s = 0; s < sweeps; s++) {
        auto pk = band();
        auto cand = withoutFreqs(pk, findComb(pk, cp), kBin);   // comb flagged from the first sweep
        auto open = db.filter(cand);                           // spurs once learned
        for (const auto& p : open) {
            if (near(p.freqHz, kAm1)) am1++;
            else if (near(p.freqHz, kAm2)) am2++;
            else if (s >= sp.learnSweeps) leaked++;             // a comb line or spur after the learning period
            else if (p.freqHz >= 3.2e6 && p.freqHz < 3.8e6) leaked++;   // a comb line, never allowed
        }
        db.observe(pk, s * 0.5);
    }
    CHECK(leaked == 0, "comb/spur candidates leaked: %d", leaked);
    CHECK(am1 == sweeps && am2 == sweeps, "AM signals passed %d / %d of %d sweeps", am1, am2, sweeps);
    CHECK(db.isSpur(4.123e6) && db.isSpur(7.777e6) && db.isSpur(9.345e6), "the three spurs are learned");
    CHECK(!db.isSpur(kAm1) && !db.isSpur(kAm2), "an AM signal is never a spur");
    auto pk = band();
    CHECK(findComb(pk, CombParams{4, 0.03, 0, 6.0f, kBin}).size() == 12, "comb of 12 lines found");
}

static void spurLearnedAfterNSweeps() {
    SpurParams sp; sp.binHz = kBin; sp.learnSweeps = 5;
    SpurDb db(sp);
    for (int s = 0; s < 4; s++) {
        db.observe({{2.0e6, -65.0f + jitter(0.2f), 1}}, s);
        CHECK(!db.isSpur(2.0e6), "not a spur after %d sweeps", s + 1);
    }
    db.observe({{2.0e6, -65.0f, 1}}, 4);
    CHECK(db.isSpur(2.0e6) && db.spurs().size() == 1, "spur after 5 sweeps");
    CHECK(db.spurs()[0].seenInSweeps >= 5 && !db.spurs()[0].hasModulation, "entry fields");
    // a gap breaks "consecutive"
    SpurDb gap(sp);
    for (int s = 0; s < 4; s++) gap.observe({{3.0e6, -65.0f, 1}}, s);
    gap.observe({}, 4);
    gap.observe({{3.0e6, -65.0f, 1}}, 5);
    CHECK(!gap.isSpur(3.0e6), "a missed sweep restarts the count");
    // ageing
    db.age(4 + sp.ageSeconds + 1);
    CHECK(!db.isSpur(2.0e6), "aged out");
}

static void modulatedNotLearned() {
    SpurParams sp; sp.binHz = kBin;
    SpurDb db(sp);
    for (int s = 0; s < 40; s++) {
        db.observe({{2.0e6, -60.0f + ((s & 1) ? 4.0f : -4.0f), 1},   // narrow but the level moves
                    {2.5e6, -60.0f, 6}},                              // steady but wide
                   s);
    }
    CHECK(!db.isSpur(2.0e6), "a moving narrow carrier is not learned");
    CHECK(!db.isSpur(2.5e6), "a wide steady signal is not learned");
    // a learned spur that starts to carry modulation is dropped
    SpurDb d2(sp);
    for (int s = 0; s < 6; s++) d2.observe({{4.0e6, -65.0f, 1}}, s);
    CHECK(d2.isSpur(4.0e6), "learned first");
    d2.observe({{4.0e6, -65.0f, 7}}, 6);
    CHECK(!d2.isSpur(4.0e6), "removed when it widens");
    for (int s = 0; s < 6; s++) d2.observe({{4.5e6, -65.0f, 1}}, 10 + s);
    d2.observe({{4.5e6, -58.0f, 1}}, 20);
    CHECK(!d2.isSpur(4.5e6), "removed when its level moves");
}

static void spurDbRoundTrip() {
    SpurParams sp; sp.binHz = kBin;
    SpurDb a(sp);
    for (int s = 0; s < 6; s++) a.observe({{1.5e6, -61.5f, 1}, {8.25e6, -70.0f, 2}}, 100.0 + s);
    CHECK(a.spurs().size() == 2, "two spurs learned");
    std::stringstream ss;
    a.save(ss, "SN123");
    SpurDb b(sp);
    CHECK(b.load(ss, "SN123"), "load with the same serial");
    CHECK(b.spurs().size() == 2, "two entries back");
    if (b.spurs().size() == 2) {
        CHECK(std::fabs(b.spurs()[0].freqHz - 1.5e6) < 1e-6 && std::fabs(b.spurs()[0].level + 61.5f) < 0.5f, "entry 0 values");
        CHECK(b.spurs()[1].seenInSweeps == a.spurs()[1].seenInSweeps && std::fabs(b.spurs()[1].lastSeen - a.spurs()[1].lastSeen) < 1e-6, "entry 1 counters");
    }
    std::stringstream s2;
    a.save(s2, "SN123");
    SpurDb c(sp);
    CHECK(!c.load(s2, "OTHER") && c.spurs().empty(), "another radio's file is refused");
    CHECK(SpurDb::fileName("SN123") == "spurs_SN123.txt", "file name keyed by serial");
}

int main() {
    combZeroOpens();
    spurLearnedAfterNSweeps();
    modulatedNotLearned();
    spurDbRoundTrip();
    return testSummary("scan_spur_comb");
}
