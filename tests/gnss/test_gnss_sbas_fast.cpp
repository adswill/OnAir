// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SBAS fast corrections in the solution: a hand-built type 1 (PRN mask) and type 2 (fast corrections) message give GPS 12 its correction in metres,
// and the pseudorange is corrected by exactly that amount. A correction older than 30 s, not monitored (UDRE 14 or 15), or whose IODF the type 6
// message has superseded is not applied. Bit layouts as in RTKLIB sbas.c (BSD 2-clause).
#include "dect2/sbas/sbas_msg.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace dect2::sbas;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void msgType(uint8_t* b, int type) { std::memset(b, 0, kMsgBits); putBits(b, 8, 6, (uint32_t)type); }

// PRN mask with GPS 12 as its only satellite (slot 1), IODP 0
static void buildMask(uint8_t* b) {
    msgType(b, 1);
    putBits(b, 13 + 12, 1, 1);
    putBits(b, 224, 2, 0);
}

// fast corrections of group 0: slot 1 gets prcCounts (0.125 m each), IODF iodf, UDRE index udrei, IODP 0
static void buildFast(uint8_t* b, int iodf, int prcCounts, int udrei) {
    msgType(b, 2);
    putBits(b, 14, 2, (uint32_t)iodf);
    putBits(b, 16, 2, 0);
    putBits(b, 18, 12, (uint32_t)prcCounts & 0xFFFu);
    putBits(b, 174, 4, (uint32_t)udrei);
}

// integrity message: IODF of group 0 (its UDRE fields are left at zero, which is a usable index)
static void buildIntegrity(uint8_t* b, int iodfGroup0) {
    msgType(b, 6);
    putBits(b, 14, 2, (uint32_t)iodfGroup0);
}

int main() {
    uint8_t mask[kMsgBits], fast[kMsgBits], integ[kMsgBits];
    buildMask(mask);

    // +80 counts = +10.0 m, IODF 1, UDRE index 3, received at t = 100 s
    buildFast(fast, 1, 80, 3);
    Network net;
    net.add(120, mask, 100.0);
    net.add(120, fast, 100.0);
    const GeoState& g = net.geos().at(120);
    CHECK(g.maskValid);

    double prc = 0;
    CHECK(fastCorrectionFor(g, 12, 100.0, prc));
    CHECK(std::fabs(prc - 10.0) < 1e-9);

    bool applied = false;
    const double pr = correctPseudorange(20000000.0, g, 12, 100.0, &applied);
    CHECK(applied);
    CHECK(std::fabs(pr - 20000010.0) < 1e-6);

    CHECK(!fastCorrectionFor(g, 13, 100.0, prc));                 // not in the PRN mask
    CHECK(fastCorrectionFor(g, 12, 130.0, prc));                  // 30 s old: still used
    CHECK(!fastCorrectionFor(g, 12, 131.0, prc));                 // 31 s old: expired
    const double prExpired = correctPseudorange(20000000.0, g, 12, 131.0, &applied);
    CHECK(!applied);
    CHECK(prExpired == 20000000.0);                               // the pseudorange is left as it was

    // a type 6 message with another IODF for group 0 supersedes the correction
    buildIntegrity(integ, 2);
    net.add(120, integ, 101.0);
    CHECK(!fastCorrectionFor(g, 12, 101.0, prc));

    // negative correction: -42 counts = -5.25 m, UDRE 0
    {
        Network n2;
        n2.add(120, mask, 50.0);
        buildFast(fast, 0, -42, 0);
        n2.add(120, fast, 50.0);
        double p2 = 0;
        CHECK(fastCorrectionFor(n2.geos().at(120), 12, 50.0, p2));
        CHECK(std::fabs(p2 + 5.25) < 1e-9);
    }

    // UDRE 14 (not monitored) and 15 (do not use) are not applied
    for (int u : {14, 15}) {
        Network n3;
        n3.add(120, mask, 10.0);
        buildFast(fast, 1, 80, u);
        n3.add(120, fast, 10.0);
        CHECK(!fastCorrectionFor(n3.geos().at(120), 12, 10.0, prc));
    }

    if (fails == 0) std::printf("gnss_sbas_fast passed\n");
    return fails ? 1 : 0;
}
