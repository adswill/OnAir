// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast BIG Control PDUs on a wide capture: BIG_CHANNEL_MAP_IND (the receiver keeps following on the new channel map from the instant, no SDU lost) and
// BIG_TERMINATE_IND (the receiver stops following at the instant and says why), for sequential and interleaved, framed and unframed, LE 1M and 2M, the
// 16-bit event counter wrapping before the instant, and the radio's impairments.
#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_rx.h"
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
using namespace dect2;
#include "../common/test_util.h"

namespace {
struct Case { const char* name; int numBis; bool interleaved, framed; int bn, nse, irc, pto; int phy; };

// 16 Msps at 2440 MHz: data channels 14, 15, 16, 19, 20 are inside the window
auracast::GenConfig mk(const Case& c) {
    auracast::GenConfig g;
    g.rate = 16e6; g.centerHz = 2440e6; g.advChannel = 17; g.syncChannel = 18; g.seconds = 1.0;
    auracast::BigGen& b = g.big;
    b.on = true; b.sduLen = 50; b.sduJitter = 0;
    auracast::BigInfo& i = b.info;
    i.numBis = c.numBis; i.nse = c.nse; i.bn = c.bn; i.pto = c.pto; i.irc = c.irc; i.maxPdu = 60; i.isoIntervalUnits = 16;
    i.subInterval = c.interleaved ? 800 * c.numBis : 800;
    i.bisSpacing = c.interleaved ? 800 : 800 * c.nse;
    i.seedAa = 0x78E52493; i.baseCrcInit = 0xA5C3; i.phy = c.phy;
    i.sduInterval = 20000; i.maxSdu = 50; i.framed = c.framed;
    i.chMap = 1ull << 14 | 1ull << 15 | 1ull << 19;
    return g;
}

struct Out { std::vector<AuracastSdu> sdus; AuracastBroadcast bc; bool one = false; };
Out run(const auracast::GenConfig& g, double told) {
    AuracastReceiver rx;
    rx.configure(g.rate, told);
    const auto cap = auracast::makeCapture(g);
    Out o;
    for (size_t i = 0; i < cap.size(); i += 4096) {
        rx.feed(cap.data() + i, std::min<size_t>(4096, cap.size() - i));
        auto v = rx.takeSdus(); o.sdus.insert(o.sdus.end(), v.begin(), v.end());
    }
    const auto b = rx.broadcasts();
    if (b.size() == 1) { o.one = true; o.bc = b[0]; }
    return o;
}

// Event number of an SDU (the first PDU's payload counter / BN) and the generator's SDU of it, or -1 when it is not the right SDU
int64_t eventOf(const AuracastSdu& s, const auracast::GenConfig& g) {
    const auracast::BigInfo& b = g.big.info;
    return (int64_t)(s.counter / (uint64_t)b.bn);
}
bool sduRight(const AuracastSdu& s, const auracast::GenConfig& g) {
    const uint64_t ev = s.counter / (uint64_t)g.big.info.bn;
    return s.data == auracast::testSdu(s.bis, ev, g);   // one SDU per 20 ms event in these cases
}

// Every event of [from, to) present for every BIS, all SDUs intact. Returns the number of missing (bis, event) pairs, or -1 when one is wrong.
int missing(const Out& o, const auracast::GenConfig& g, uint64_t from, uint64_t to) {
    std::set<std::pair<int, uint64_t>> have;
    for (const auto& s : o.sdus) {
        if (!sduRight(s, g)) return -1;
        have.insert({s.bis, (uint64_t)eventOf(s, g)});
    }
    int m = 0;
    for (int n = 1; n <= g.big.info.numBis; n++) for (uint64_t e = from; e < to; e++) if (!have.count({n, e})) m++;
    return m;
}

void mapChange(const char* what, const Case& c, auracast::GenConfig g, double told, uint64_t first = 100) {
    (void)c;
    g.big.firstEvent = first;
    g.big.chMapEvent = first + 10; g.big.chMapNew = 1ull << 16 | 1ull << 20 | 1ull << 15;
    const uint64_t instant = g.big.chMapEvent + (uint64_t)g.big.ctrlLead;
    const Out o = run(g, told);
    CHECK(o.one, "%s: not exactly one broadcast", what);
    if (!o.one) return;
    const int miss = missing(o, g, instant - 4, first + 45);     // from four events before the instant to the end of the capture
    const int missAfter = missing(o, g, instant, first + 45);
    printf("%-44s control PDUs %llu, map updates %llu, lost SDUs %llu, missing around the instant %d, after it %d, locked %d\n", what,
           (unsigned long long)o.bc.controlPdus, (unsigned long long)o.bc.chMapUpdates, (unsigned long long)o.bc.bisLostSdus, miss, missAfter, o.bc.bigLocked ? 1 : 0);
    CHECK(o.bc.controlPdus >= 1, "%s: no control PDU heard", what);
    CHECK(o.bc.chMapUpdates == 1, "%s: %llu map updates", what, (unsigned long long)o.bc.chMapUpdates);
    CHECK(miss == 0, "%s: %d SDUs missing or wrong around the instant", what, miss);
    CHECK(missAfter == 0, "%s: %d SDUs lost after the instant", what, missAfter);
    CHECK(!o.bc.bigTerminated, "%s: reported terminated", what);
    CHECK(o.bc.bigLocked, "%s: lost lock", what);
}

void terminate(const char* what, const Case& c, auracast::GenConfig g, double told, uint64_t first = 100) {
    (void)c;
    g.big.firstEvent = first;
    g.big.terminateEvent = first + 20; g.big.terminateReason = 0x13;
    const uint64_t instant = g.big.terminateEvent + (uint64_t)g.big.ctrlLead;
    const Out o = run(g, told);
    CHECK(o.one, "%s: not exactly one broadcast", what);
    if (!o.one) return;
    int after = 0;
    for (const auto& s : o.sdus) if ((uint64_t)eventOf(s, g) >= instant) after++;
    const int miss = missing(o, g, first + 2, instant);
    printf("%-44s control PDUs %llu, terminated %d reason 0x%02X, SDUs after the instant %d, missing before it %d\n", what,
           (unsigned long long)o.bc.controlPdus, o.bc.bigTerminated ? 1 : 0, o.bc.bigTerminateReason, after, miss);
    CHECK(o.bc.bigTerminated, "%s: not terminated", what);
    CHECK(o.bc.bigTerminateReason == 0x13, "%s: reason 0x%02X", what, o.bc.bigTerminateReason);
    CHECK(!o.bc.bigLocked, "%s: still locked", what);
    CHECK(after == 0, "%s: %d SDUs after the instant", what, after);
    CHECK(miss == 0, "%s: %d SDUs missing before the instant", what, miss);
    CHECK(o.bc.audioStatus.find("ended") != std::string::npos, "%s: status '%s'", what, o.bc.audioStatus.c_str());
}
}

int main() {
    const Case cases[] = {
        {"2 BIS seq, IRC2", 2, false, false, 1, 2, 2, 0, 0},
        {"2 BIS interleaved, IRC2", 2, true, false, 1, 2, 2, 0, 0},
        {"2 BIS seq framed", 2, false, true, 1, 2, 2, 0, 0},
        {"3 BIS pre-transmission", 3, false, false, 1, 3, 1, 1, 0},
        {"1 BIS", 1, false, false, 1, 1, 1, 0, 0},
        {"2M 2 BIS seq, IRC2", 2, false, false, 1, 2, 2, 0, 1},
        {"2M 2 BIS interleaved framed", 2, true, true, 1, 2, 2, 0, 1},
    };
    for (const Case& c : cases) {
        char t[100];
        auracast::GenConfig g = mk(c);
        snprintf(t, sizeof t, "map change: %s", c.name); mapChange(t, c, g, g.centerHz);
        snprintf(t, sizeof t, "terminate: %s", c.name); terminate(t, c, g, g.centerHz);
    }
    // the 16-bit event counter wraps between the first transmission of the PDU and its instant
    { const Case& c = cases[0]; auracast::GenConfig g = mk(c);
      g.big.firstEvent = 65530;
      g.big.chMapEvent = 65533; g.big.chMapNew = 1ull << 16 | 1ull << 20 | 1ull << 15;
      const Out o = run(g, g.centerHz);
      const uint64_t inst = g.big.chMapEvent + 8;
      CHECK(o.one && o.bc.chMapUpdates == 1, "wrap: %llu map updates", (unsigned long long)(o.one ? o.bc.chMapUpdates : 0));
      CHECK(o.one && missing(o, g, inst - 3, 65530 + 45) == 0, "wrap: SDUs missing around the instant");
      CHECK(o.one && missing(o, g, inst, 65530 + 45) == 0, "wrap: SDUs lost after the instant");
      printf("%-44s map updates %llu\n", "map change across the counter wrap", (unsigned long long)(o.one ? o.bc.chMapUpdates : 0)); }
    { const Case& c = cases[0]; auracast::GenConfig g = mk(c); terminate("terminate across the counter wrap", c, g, g.centerHz, 65520); }
    // impairments
    for (int k : {0}) {
        const Case& c = cases[k];
        char t[120];
        for (double cfo : {-100e3, 100e3}) { auracast::GenConfig g = mk(c); g.cfoHz = cfo; snprintf(t, sizeof t, "map change, %s: offset %.0f kHz", c.name, cfo / 1e3); mapChange(t, c, g, g.centerHz); }
        for (double oc : {-150e3, 150e3}) { auracast::GenConfig g = mk(c); g.centerHz += oc; snprintf(t, sizeof t, "map change, %s: off-centre %.0f kHz", c.name, oc / 1e3); mapChange(t, c, g, mk(c).centerHz); }
        for (double ppm : {-50.0, 50.0}) { auracast::GenConfig g = mk(c); g.clockPpm = ppm; snprintf(t, sizeof t, "map change, %s: clock %.0f ppm", c.name, ppm); mapChange(t, c, g, g.centerHz); }
        { auracast::GenConfig g = mk(c); g.cfoHz = 100e3; g.clockPpm = -50; g.centerHz += 150e3; snprintf(t, sizeof t, "terminate, %s: all three", c.name); terminate(t, c, g, mk(c).centerHz); }
    }
    // noise: the control PDU is sent six times; the update must still be applied
    { const Case& c = cases[0];
      double thr = 99;
      for (double snr = 30; snr >= 9; snr -= 6) {
          int pass = 0;
          for (uint32_t seed = 1; seed <= 2; seed++) {
              auracast::GenConfig g = mk(c); g.snrDb = snr; g.seed = seed;
              g.big.chMapEvent = 110; g.big.chMapNew = 1ull << 16 | 1ull << 20 | 1ull << 15;
              const Out o = run(g, g.centerHz);
              CHECK(!o.one || missing(o, g, 0, 0) != -1, "noise %.0f dB: wrong SDUs", snr);
              if (o.one && o.bc.chMapUpdates == 1 && missing(o, g, 118, 145) <= 4) pass++;
          }
          printf("noise %2.0f dB: map change followed in %d of 2 seeds\n", snr, pass);
          if (pass == 2) thr = snr; else if (snr < thr - 3) break;
      }
      printf("auracast control threshold: map change followed at %.0f dB carrier to noise in 1 MHz (2 of 2 seeds)\n", thr);
      CHECK(thr <= 18, "threshold %.0f dB is above 18 dB", thr); }
    return testSummary("auracast_ctrl");
}
