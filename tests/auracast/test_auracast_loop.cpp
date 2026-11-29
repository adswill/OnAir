// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast receiver loopback on a wide capture: metadata byte-exact, impairments (carrier offset, off-centre, clock error), noise sweep.
#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_rx.h"
#include <cstdio>
#include <cstring>
using namespace dect2;
#include "../common/test_util.h"

// Runs the receiver over a capture; told == the centre the receiver believes (Hz)
static std::vector<AuracastBroadcast> run(const auracast::GenConfig& g, double told, int* channels = nullptr) {
    AuracastReceiver rx;
    rx.configure(g.rate, told);
    if (channels) *channels = rx.channelsInWindow();
    const auto cap = auracast::makeCapture(g);
    for (size_t i = 0; i < cap.size(); i += 4096) rx.feed(cap.data() + i, std::min<size_t>(4096, cap.size() - i));
    return rx.broadcasts();
}

// all the metadata of the generator's broadcast, or the text of the first thing that differs
static const char* wrong(const std::vector<AuracastBroadcast>& v, const auracast::GenConfig& g) {
    if (v.size() != 1) return "not exactly one broadcast";
    const AuracastBroadcast& b = v[0];
    if (memcmp(b.advA, g.advA, 6) || b.sid != g.sid) return "address / set";
    if (!b.hasId || b.broadcastId != g.broadcastId) return "broadcast id";
    if (b.name != g.name) return "name";
    if (!b.hasPublic || b.encrypted != ((g.features & 1) != 0)) return "public / encrypted";
    if (!b.hasSync || b.sync.aa != g.syncAa || b.sync.crcInit != g.syncCrcInit) return "SyncInfo";
    if (!b.hasBase) return "no BASE (periodic train not read)";
    const auracast::Base ref = g.base.subgroups.empty() ? auracast::defaultBase() : g.base;
    if (auracast::buildBase(b.base) != auracast::buildBase(ref)) return "BASE bytes";
    if (b.numBis != ref.numBis() || b.presentationDelayUs != ref.presentationDelayUs) return "BIS count / delay";
    if (b.samplingHz != ref.subgroups[0].samplingHz || b.octets != ref.subgroups[0].octets || b.language != ref.subgroups[0].language || b.programInfo != ref.subgroups[0].programInfo) return "codec / metadata";
    if (!b.hasBig || b.bigInfo.size() != (g.bigInfo.empty() ? auracast::kBigInfoPlain : g.bigInfo.size())) return "BIGInfo";
    if (b.audioReceived || b.audioStatus.find("audio not received") != 0) return "audio status";
    return nullptr;
}

int main() {
    auracast::GenConfig g;
    int nch = 0;
    auto v = run(g, g.centerHz, &nch);
    CHECK(nch >= 3, "channels in the window: %d", nch);
    const char* w = wrong(v, g);
    CHECK(!w, "clean loopback: %s", w ? w : "");
    if (!v.empty()) printf("clean: %s id %06X \"%s\" bis %d %d Hz rssi %.1f dBFS ch %d, %d announcements %d periodic\n", v[0].address.c_str(), v[0].broadcastId, v[0].name.c_str(), v[0].numBis, v[0].samplingHz, v[0].rssiDbfs, v[0].channel, v[0].announcements, v[0].periodics);

    // nothing but noise: no broadcast
    { auracast::GenConfig n = g; n.amp = 0; n.snrDb = 99; auto cap = std::vector<cf32>((size_t)(n.rate * 0.3)); AuracastReceiver rx; rx.configure(n.rate, n.centerHz);
      for (size_t i = 0; i < cap.size(); i++) cap[i] = cf32((float)((i * 2654435761u >> 7 & 255) - 128) / 400.f, (float)((i * 40503u >> 3 & 255) - 128) / 400.f);
      rx.feed(cap.data(), cap.size()); CHECK(rx.broadcasts().empty(), "a broadcast out of noise"); }

    // carrier offset, off-centre (the capture is really centred 300 kHz away from what the receiver is told), clock error
    for (double cfo : {-100e3, 100e3}) { auracast::GenConfig q = g; q.cfoHz = cfo; auto r = run(q, g.centerHz); const char* e = wrong(r, q); CHECK(!e, "offset %.0f kHz: %s", cfo / 1e3, e ? e : ""); }
    for (double oc : {-300e3, 300e3}) { auracast::GenConfig q = g; q.centerHz = g.centerHz + oc; auto r = run(q, g.centerHz); const char* e = wrong(r, q); CHECK(!e, "off-centre %.0f kHz: %s", oc / 1e3, e ? e : ""); }
    for (double ppm : {-50.0, 50.0}) { auracast::GenConfig q = g; q.clockPpm = ppm; auto r = run(q, g.centerHz); const char* e = wrong(r, q); CHECK(!e, "clock %.0f ppm: %s", ppm, e ? e : ""); }

    // other capture rates and parameter combinations
    { auracast::GenConfig q = g; q.rate = 10e6; auto r = run(q, q.centerHz); const char* e = wrong(r, q); CHECK(!e, "10 Msps: %s", e ? e : ""); }
    { auracast::GenConfig q = g; q.rate = 16e6; q.centerHz = 2440e6; q.advChannel = 17; q.syncChannel = 24; auto r = run(q, q.centerHz); const char* e = wrong(r, q); CHECK(!e, "16 Msps, other channels: %s", e ? e : ""); }
    { auracast::GenConfig q = g; q.features = 0x01; q.bigInfo.assign(auracast::kBigInfoEncrypted, 0x33); q.sid = 15; q.name = "Kino Lietuva 2"; q.broadcastId = 0xFFFFFF;
      auto r = run(q, q.centerHz); const char* e = wrong(r, q); CHECK(!e, "encrypted: %s", e ? e : "");
      CHECK(!r.empty() && r[0].encrypted && r[0].bigEncrypted && r[0].audioStatus.find("encrypted") != std::string::npos, "encrypted shown as metadata only"); }
    { auracast::GenConfig q = g; q.base = auracast::defaultBase(); q.base.subgroups.push_back(q.base.subgroups[0]); q.base.subgroups[1].language = "lit"; q.base.subgroups[1].samplingHz = 24000; q.base.subgroups[1].octets = 60;
      auto r = run(q, q.centerHz); const char* e = wrong(r, q); CHECK(!e, "two subgroups: %s", e ? e : ""); CHECK(!r.empty() && r[0].numBis == 4, "4 BIS"); }

    // noise sweep: the lowest carrier-to-noise (in 1 MHz) where everything is read within 1 s, three noise seeds each
    double thr = 99;
    for (double snr = 30; snr >= 2; snr -= 2) {
        int okAll = 0;
        for (uint32_t seed = 1; seed <= 3; seed++) { auracast::GenConfig q = g; q.snrDb = snr; q.seed = seed; if (!wrong(run(q, q.centerHz), q)) okAll++; }
        if (okAll == 3) thr = snr; else if (snr < thr - 6) break;
    }
    printf("auracast threshold: all metadata read at %.0f dB carrier to noise in 1 MHz (3 of 3 seeds)\n", thr);
    CHECK(thr <= 20, "threshold %.0f dB is above 20 dB", thr);
    return testSummary("auracast_loop");
}
