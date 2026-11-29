// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast BIG following on a wide capture: every SDU the receiver hands back must be the generator's SDU (byte exact), for 1 to 4 BIS,
// sequential and interleaved, framed and unframed, pre-transmission, multi-fragment SDUs, the 16-bit event counter wrap, and the radio's
// impairments (carrier offset, off-centre, clock error, repeated transmissions with lost PDUs, noise).
#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_rx.h"
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
using namespace dect2;
#include "../common/test_util.h"

namespace {
struct Case {
    const char* name;
    int numBis; bool interleaved, framed;
    int bn, nse, irc, pto;
    int sduIntervalUs, sduLen, jitter;
    bool wide = false;           // 16 Msps at 2440 MHz, advertising on 17/18, BIS on 14-16, 19, 20
    int phy = 0;                 // 0 LE 1M, 1 LE 2M
};

auracast::GenConfig mk(const Case& c) {
    auracast::GenConfig g;
    if (c.wide) { g.rate = 16e6; g.centerHz = 2440e6; g.advChannel = 17; g.syncChannel = 18; }
    g.seconds = 1.0;
    auracast::BigGen& b = g.big;
    b.on = true; b.sduLen = c.sduLen; b.sduJitter = c.jitter;
    auracast::BigInfo& i = b.info;
    i.numBis = c.numBis; i.nse = c.nse; i.bn = c.bn; i.pto = c.pto; i.irc = c.irc; i.maxPdu = 60;
    i.isoIntervalUnits = 16;                                  // 20 ms
    i.subInterval = c.interleaved ? 800 * c.numBis : 800;
    i.bisSpacing = c.interleaved ? 800 : 800 * c.nse;
    i.seedAa = 0x78E52493; i.baseCrcInit = 0xA5C3; i.phy = c.phy;
    i.sduInterval = c.sduIntervalUs; i.maxSdu = c.sduLen + c.jitter; i.framed = c.framed;
    i.chMap = c.wide ? (1ull << 14 | 1ull << 15 | 1ull << 16 | 1ull << 19 | 1ull << 20) : (1ull << 10 | 1ull << 11);
    return g;
}

struct Result { int good = 0, wrong = 0, dup = 0, expected = 0; uint64_t pdus = 0, outWin = 0, heard = 0; bool locked = false; std::vector<int> perBis; std::string why; };

Result run(const auracast::GenConfig& g, double told, const Case& c) {
    AuracastReceiver rx;
    rx.configure(g.rate, told);
    const auto cap = auracast::makeCapture(g);
    std::vector<AuracastSdu> all;
    for (size_t i = 0; i < cap.size(); i += 4096) {
        rx.feed(cap.data() + i, std::min<size_t>(4096, cap.size() - i));
        auto v = rx.takeSdus(); all.insert(all.end(), v.begin(), v.end());
    }
    Result r; r.perBis.assign((size_t)c.numBis, 0);
    const auracast::BigInfo& b = g.big.info;
    const int m = std::max(1, (int)std::llround(b.isoIntervalUs() / b.sduInterval));
    const double ppm = 1.0 / (1.0 + g.clockPpm * 1e-6);
    const int events = (int)std::floor((g.seconds - 0.012 - g.big.startSec) / (b.isoIntervalUs() * 1e-6 * ppm)) + 1;
    r.expected = events * m;
    std::set<std::pair<int, uint64_t>> seen;
    for (const auto& s : all) {
        if (s.bis < 1 || s.bis > c.numBis) { r.wrong++; continue; }
        uint64_t idx;
        if (b.framed) idx = s.counter / (uint64_t)b.bn * (uint64_t)m + (uint64_t)(s.timeOffsetUs / b.sduInterval);
        else idx = s.index;
        if (s.data != auracast::testSdu(s.bis, idx, g)) { r.wrong++; continue; }
        if (!seen.insert({s.bis, idx}).second) { r.dup++; continue; }
        r.good++; r.perBis[(size_t)s.bis - 1]++;
    }
    const auto bc = rx.broadcasts();
    if (bc.size() != 1) r.why = "not exactly one broadcast";
    else { r.pdus = bc[0].bisPdus; r.outWin = bc[0].bisSlotsOutOfWindow; r.heard = bc[0].bisSlotsHeard; r.locked = bc[0].bigLocked; }
    return r;
}

// "" when every SDU is right and at least frac of the SDUs of every BIS arrived
std::string verdict(const Result& r, const Case& c, double frac) {
    char t[200];
    if (!r.why.empty()) return r.why;
    if (!r.locked) return "BIG not locked";
    if (r.wrong) { snprintf(t, sizeof t, "%d wrong SDUs", r.wrong); return t; }
    if (r.dup) { snprintf(t, sizeof t, "%d repeated SDUs", r.dup); return t; }
    for (int n = 0; n < c.numBis; n++)
        if (r.perBis[(size_t)n] < frac * r.expected) { snprintf(t, sizeof t, "BIS %d: %d of %d SDUs", n + 1, r.perBis[(size_t)n], r.expected); return t; }
    return "";
}

void report(const char* what, const Result& r) {
    printf("%-34s good %3d / %3d wrong %d dup %d pdus %llu slots %llu (outside window %llu) locked %d\n", what, r.good, r.expected * 1, r.wrong, r.dup,
           (unsigned long long)r.pdus, (unsigned long long)r.heard, (unsigned long long)r.outWin, r.locked ? 1 : 0);
}

bool ok(const char* what, const auracast::GenConfig& g, double told, const Case& c, double frac = 0.8) {
    const Result r = run(g, told, c);
    report(what, r);
    const std::string v = verdict(r, c, frac);
    CHECK(v.empty(), "%s: %s", what, v.c_str());
    return v.empty();
}
}

int main() {
    // layouts: 8 Msps with BIS channels 10 and 11 (at most two BIS), 16 Msps with five channels (up to four BIS)
    const Case cases[] = {
        {"1 BIS, BN1 NSE1", 1, false, false, 1, 1, 1, 0, 20000, 50, 0},
        {"2 BIS seq, BN1 NSE2 IRC2", 2, false, false, 1, 2, 2, 0, 20000, 50, 10},
        {"2 BIS seq pre-transmission", 2, false, false, 1, 3, 1, 1, 20000, 50, 0},
        {"2 BIS interleaved pre-transm.", 2, true, false, 1, 3, 1, 1, 20000, 50, 0},
        {"2 BIS seq, 10 ms SDUs, BN2", 2, false, false, 2, 2, 1, 0, 10000, 40, 15},
        {"multi-fragment SDUs (BN3)", 2, false, false, 3, 3, 1, 0, 20000, 150, 20},
        {"2 BIS seq framed", 2, false, true, 1, 2, 2, 0, 20000, 50, 0},
        {"2 BIS interleaved framed", 2, true, true, 1, 2, 2, 0, 20000, 50, 0},
        {"framed 10 ms SDUs, BN2", 2, false, true, 2, 2, 1, 0, 10000, 40, 0},
        {"framed multi-segment", 2, false, true, 2, 2, 1, 0, 20000, 100, 0},
        {"framed pre-transmission", 2, false, true, 1, 3, 1, 1, 20000, 50, 0},
        {"4 BIS seq unframed (16 Msps)", 4, false, false, 1, 2, 1, 0, 20000, 50, 0, true},
        {"4 BIS interleaved framed (16 Msps)", 4, true, true, 1, 2, 1, 0, 20000, 50, 0, true},
        {"3 BIS pre-transm. (16 Msps)", 3, false, false, 1, 3, 1, 1, 20000, 50, 0, true},
    };
    for (const Case& c : cases) { auracast::GenConfig g = mk(c); ok(c.name, g, g.centerHz, c); }

    // the 16-bit event counter wraps during the capture
    { const Case& c = cases[2]; auracast::GenConfig g = mk(c); g.big.firstEvent = 65530; ok("event counter wrap", g, g.centerHz, c); }
    { const Case& c = cases[7]; auracast::GenConfig g = mk(c); g.big.firstEvent = 65530; ok("event counter wrap, framed", g, g.centerHz, c); }

    // impairments on a pre-transmitting and on a framed BIG
    const Case imp[2] = {cases[2], cases[6]};
    for (const Case& c : imp) {
        char t[80];
        for (double cfo : {-100e3, 100e3}) { auracast::GenConfig g = mk(c); g.cfoHz = cfo; snprintf(t, sizeof t, "%s: offset %.0f kHz", c.name, cfo / 1e3); ok(t, g, g.centerHz, c); }
        for (double oc : {-150e3, 150e3}) { auracast::GenConfig g = mk(c); g.centerHz += oc; snprintf(t, sizeof t, "%s: off-centre %.0f kHz", c.name, oc / 1e3); ok(t, g, mk(c).centerHz, c); }
        for (double ppm : {-50.0, 50.0}) { auracast::GenConfig g = mk(c); g.clockPpm = ppm; snprintf(t, sizeof t, "%s: clock %.0f ppm", c.name, ppm); ok(t, g, g.centerHz, c); }
        { auracast::GenConfig g = mk(c); g.big.force300 = true; snprintf(t, sizeof t, "%s: 300 us offset units", c.name); ok(t, g, g.centerHz, c); }
        { auracast::GenConfig g = mk(c); g.cfoHz = 100e3; g.clockPpm = -50; g.centerHz += 150e3; snprintf(t, sizeof t, "%s: all three", c.name); ok(t, g, mk(c).centerHz, c); }
    }
    // lost PDUs: the repeated transmissions (IRC 2) carry the SDUs
    for (int drop : {10, 30}) {
        const Case& c = cases[1]; auracast::GenConfig g = mk(c); g.big.dropPct = drop;
        char t[80]; snprintf(t, sizeof t, "IRC 2, %d%% of PDUs lost", drop);
        ok(t, g, g.centerHz, c, drop == 10 ? 0.85 : 0.7);
    }

    // noise sweep: the lowest carrier to noise (1 MHz) at which a BIG is followed with 80% of its SDUs, all of them intact
    { const Case& c = cases[2];
      double thr = 99;
      for (double snr = 30; snr >= 3; snr -= 3) {
          int pass = 0;
          for (uint32_t seed = 1; seed <= 2; seed++) {
              auracast::GenConfig g = mk(c); g.snrDb = snr; g.seed = seed;
              const Result r = run(g, g.centerHz, c);
              CHECK(r.wrong == 0, "noise %.0f dB: %d wrong SDUs", snr, r.wrong);
              if (verdict(r, c, 0.8).empty()) pass++;
          }
          printf("noise %2.0f dB: %d of 2 seeds followed\n", snr, pass);
          if (pass == 2) thr = snr; else if (snr < thr - 3) break;
      }
      printf("auracast BIS threshold: SDUs received at %.0f dB carrier to noise in 1 MHz (2 of 2 seeds)\n", thr);
      CHECK(thr <= 15, "threshold %.0f dB is above 15 dB", thr); }

    // LE 2M PHY (BIGInfo phy 1): 1 to 4 BIS, unframed and framed, and the same impairments
    const Case c2m[] = {
        {"2M 1 BIS, BN1 NSE1", 1, false, false, 1, 1, 1, 0, 20000, 50, 0, false, 1},
        {"2M 2 BIS seq, IRC2", 2, false, false, 1, 2, 2, 0, 20000, 50, 10, false, 1},
        {"2M 2 BIS interleaved pre-transm.", 2, true, false, 1, 3, 1, 1, 20000, 50, 0, false, 1},
        {"2M 2 BIS seq framed", 2, false, true, 1, 2, 2, 0, 20000, 50, 0, false, 1},
        {"2M 2 BIS interleaved framed", 2, true, true, 1, 2, 2, 0, 20000, 50, 0, false, 1},
        {"2M multi-fragment SDUs (BN3)", 2, false, false, 3, 3, 1, 0, 20000, 150, 20, false, 1},
        {"2M 4 BIS seq unframed (16 Msps)", 4, false, false, 1, 2, 1, 0, 20000, 50, 0, true, 1},
        {"2M 4 BIS interleaved framed (16 Msps)", 4, true, true, 1, 2, 1, 0, 20000, 50, 0, true, 1},
        {"2M 3 BIS pre-transm. (16 Msps)", 3, false, false, 1, 3, 1, 1, 20000, 50, 0, true, 1},
    };
    for (const Case& c : c2m) { auracast::GenConfig g = mk(c); ok(c.name, g, g.centerHz, c); }
    { const Case& c = c2m[2]; auracast::GenConfig g = mk(c); g.big.firstEvent = 65530; ok("2M event counter wrap", g, g.centerHz, c); }
    const Case imp2[2] = {c2m[2], c2m[3]};
    for (const Case& c : imp2) {
        char t[80];
        for (double cfo : {-100e3, 100e3}) { auracast::GenConfig g = mk(c); g.cfoHz = cfo; snprintf(t, sizeof t, "%s: offset %.0f kHz", c.name, cfo / 1e3); ok(t, g, g.centerHz, c); }
        for (double oc : {-150e3, 150e3}) { auracast::GenConfig g = mk(c); g.centerHz += oc; snprintf(t, sizeof t, "%s: off-centre %.0f kHz", c.name, oc / 1e3); ok(t, g, mk(c).centerHz, c); }
        for (double ppm : {-50.0, 50.0}) { auracast::GenConfig g = mk(c); g.clockPpm = ppm; snprintf(t, sizeof t, "%s: clock %.0f ppm", c.name, ppm); ok(t, g, g.centerHz, c); }
        { auracast::GenConfig g = mk(c); g.cfoHz = 100e3; g.clockPpm = -50; g.centerHz += 150e3; snprintf(t, sizeof t, "%s: all three", c.name); ok(t, g, mk(c).centerHz, c); }
    }
    { const Case& c = c2m[1]; auracast::GenConfig g = mk(c); g.big.dropPct = 10; ok("2M IRC 2, 10% of PDUs lost", g, g.centerHz, c, 0.85); }
    { const Case& c = c2m[2];
      double thr = 99;
      for (double snr = 30; snr >= 3; snr -= 3) {
          int pass = 0;
          for (uint32_t seed = 1; seed <= 2; seed++) {
              auracast::GenConfig g = mk(c); g.snrDb = snr; g.seed = seed;
              const Result r = run(g, g.centerHz, c);
              CHECK(r.wrong == 0, "2M noise %.0f dB: %d wrong SDUs", snr, r.wrong);
              if (verdict(r, c, 0.8).empty()) pass++;
          }
          printf("2M noise %2.0f dB: %d of 2 seeds followed\n", snr, pass);
          if (pass == 2) thr = snr; else if (snr < thr - 3) break;
      }
      printf("auracast 2M BIS threshold: SDUs received at %.0f dB carrier to noise in 1 MHz (2 of 2 seeds)\n", thr);
      CHECK(thr <= 18, "2M threshold %.0f dB is above 18 dB", thr); }
    return testSummary("auracast_bis");
}
