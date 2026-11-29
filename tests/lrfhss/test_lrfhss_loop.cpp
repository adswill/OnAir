// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS loopback: the test-signal generator through noise into the receiver, every coding rate x channel width x hop grid, 1-4 header
// replicas, several payload lengths (short last fragment), and the fields of the LoRaWAN frame in the telemetry row.
#include "lrfhss_testkit.h"
#include <cstdio>
using namespace dect2;
#include "../common/test_util.h"

struct Cfg { int ocw; double fs; int grid; };

static void one(const char* tag, const Cfg& c, int cr, int headers, int seq, int frmLen, double snr, unsigned seed) {
    lt::Tx t;
    t.p.cr = cr; t.p.grid = c.grid; t.p.ocwKhz = c.ocw; t.p.headers = headers; t.p.seqId = seq;
    t.phy = lt::frame(frmLen, 0x26011BDAu + (uint32_t)seed, (uint16_t)(1000 + seed), 7, seed);
    const lt::Result r = lt::run(c.fs, {t}, snr, seed);
    const int n = lt::count(r, t.phy);
    CHECK(n == 1, "%s: cr %d ocw %d grid %d headers %d seq %d len %zu: decoded %d times (ok %llu bad %llu rows %zu)", tag, cr, c.ocw, c.grid, headers, seq, t.phy.size(), n,
          (unsigned long long)r.ok, (unsigned long long)r.bad, r.rows.size());
    if (n == 1) {
        const LrfhssPacketRow& row = r.rows[0];
        CHECK(row.lorawan && row.mtype == 2 && row.fport == (frmLen > 0 ? 7 : -1) && row.devAddr == 0x26011BDAu + seed && row.fcnt == (uint16_t)(1000 + seed),
              "%s: frame fields lorawan %d mtype %d fport %d devAddr %08x fcnt %u", tag, row.lorawan, row.mtype, row.fport, row.devAddr, row.fcnt);
        CHECK(row.cr == cr && row.grid == c.grid && row.headers == headers && row.seqId == seq && row.len == (int)t.phy.size(),
              "%s: row cr %d grid %d headers %d seq %d len %d", tag, row.cr, row.grid, row.headers, row.seqId, row.len);
    }
    printf("%s cr %d ocw %4d grid %d headers %d len %3zu: %s\n", tag, cr, c.ocw, c.grid, headers, t.phy.size(), n == 1 ? "ok" : "FAIL");
}

int main() {
    const Cfg cfgs[] = {{137, 500000, 0}, {336, 500000, 0}, {1523, 2000000, 0}, {1523, 2000000, 1}};
    // every coding rate x width x grid, the header count and the seed varied
    for (int ci = 0; ci < 4; ci++)
        for (int cr = 0; cr < 4; cr++)
            one("matrix", cfgs[ci], cr, 1 + (ci + cr) % 4, 5 + cr * 37 + ci * 11, 8 + cr * 3, 25.0, (unsigned)(10 + ci * 4 + cr));
    // header replicas 1-4 on the narrow channel
    for (int h = 1; h <= 4; h++) one("headers", cfgs[0], 0, h, 17 + h, 8, 25.0, (unsigned)(60 + h));
    // payload lengths: a short last fragment, one fragment, many
    const int lens[] = {0, 1, 5, 17, 40, 90};
    for (int li = 0; li < 6; li++) one("lengths", cfgs[0], li % 4, 2, 100 + li, lens[li], 25.0, (unsigned)(80 + li));
    return testSummary("lrfhss_loop");
}
