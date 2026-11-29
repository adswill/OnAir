// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART monitor on wide captures: the test signal (whart_gen.h: hopping 10 ms slots on several of channels 11 - 26) through the receiver,
// under real-world impairments: carrier offsets (+-100 kHz), chip clock error (+-40 ppm), noise sweep (the SNR where it decodes is printed),
// the capture centred away from any channel, other sample rates, a channel mask, an unknown centre (a file), plain Zigbee frames that must not be
// read as WirelessHART, noise alone, and the saved results.
// Synthetic only: no real WirelessHART network was recorded.
#include "dect2/whart/whart_gen.h"
#include "dect2/whart/whart_proto.h"
#include "dect2/whart/whart_rx.h"
#include "dect2/whart/whart_tel.h"
#include "dect2/zigbee/zigbee_gen.h"
#include "dect2/zigbee/zigbee_proto.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static int expectedFrames(const WhartGenConfig& g, double secs) {
    double cyc = 0;
    for (const auto& f : g.frames) cyc += std::max(1, f.slotsPerFrame) * g.slotSec;
    int n = 0;
    double slot = 0;
    for (const auto& f : g.frames) {
        const double base = g.leadSec + slot + g.txOffsetSec;
        for (int k = 0; base + k * cyc + 0.0045 <= secs - 0.01; k++) n++;
        slot += std::max(1, f.slotsPerFrame) * g.slotSec;
    }
    return n;
}

static WhartTelemetry run(const WhartGenConfig& g, double rxCenter, double secs, uint32_t mask = 0xFFFF) {
    WhartGenerator gen(g);
    WhartReceiver r;
    r.configure(g.rate);
    r.setCenterHz(rxCenter);
    r.setChannelMask(mask);
    std::vector<cf32> buf(16384);
    const size_t total = (size_t)(secs * g.rate);
    for (size_t done = 0; done < total; done += buf.size()) { gen.generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
    WhartTelemetry t;
    r.telemetry(t, 0);
    return t;
}

static WhartGenConfig cfgFor(double rate, double center, int first, int last, double snr) {
    WhartGenConfig c;
    c.rate = rate; c.centerHz = center; c.snrDb = snr;
    c.frames = whartTestSchedule(first, last);
    return c;
}

static bool logHas(const WhartTelemetry& t, const char* s) {
    for (const auto& f : t.log) if (f.info.find(s) != std::string::npos) return true;
    return false;
}

static void content(const char* name, const WhartTelemetry& t) {
    const WhNetwork* a = nullptr; const WhNetwork* b = nullptr;
    for (const auto& n : t.networks) { if (n.networkId == 0x1A62) a = &n; if (n.networkId == 0x2B3C) b = &n; }
    CHECK(t.networks.size() == 2 && a && b, "%s: %zu networks", name, t.networks.size());
    if (a) CHECK(a->adverts > 0 && a->joinControl == 1 && a->channelMap == 0x7FFF && a->lastAsn >= 1000 && a->devices >= 6, "%s: network 1A62 adverts %llu join %d map %04X ASN %llu devices %d", name, (unsigned long long)a->adverts, a->joinControl, a->channelMap, (unsigned long long)a->lastAsn, a->devices);
    if (b) CHECK(b->joinControl == 0 && b->channelMap == 0x1FFF, "%s: network 2B3C join %d map %04X", name, b->joinControl, b->channelMap);
    bool mgr = false, gw = false, eui = false, eui2 = false;
    for (const auto& d : t.devices) {
        if (d.networkId != 0x1A62) continue;
        if (d.nickname == "0xF980" && d.role == "network manager") mgr = true;
        if (d.nickname == "0xF981" && d.role == "gateway") gw = true;
        if (d.eui64 == "00:1B:1E:00:A0:00:00:02") eui = true;
        if (d.eui64 == "00:20:7B:00:C0:00:00:03") eui2 = true;
    }
    CHECK(mgr && gw && eui && eui2, "%s: manager %d gateway %d EUI-64 %d %d", name, mgr, gw, eui, eui2);
    CHECK(t.perType[whart::Advertise] > 0 && t.perType[whart::KeepAlive] > 0 && t.perType[whart::Ack] > 0 && t.perType[whart::Disconnect] > 0 && t.perType[whart::Data] > 0, "%s: packet types", name);
    CHECK(logHas(t, "Advertise") && logHas(t, "Keep-Alive") && logHas(t, "source route 2 hops") && logHas(t, "proxy route") && logHas(t, "Disconnect") && logHas(t, "ACK"), "%s: log lines", name);
    CHECK(t.joinKeyFrames > 0 && t.adverts > 0, "%s: join key frames %llu, adverts %llu", name, (unsigned long long)t.joinKeyFrames, (unsigned long long)t.adverts);
    for (const auto& d : t.devices) CHECK(d.lastSec >= d.firstSec && d.packets > 0, "%s: device times", name);
}

static void report(const char* name, const WhartTelemetry& t, int expect) {
    printf("  %-34s %llu of about %d frames, %llu other, %d channels, %zu networks, %zu devices\n", name, (unsigned long long)t.blocksOk, expect, (unsigned long long)t.blocksBad, t.channelsListened, t.networks.size(), t.devices.size());
}

int main() {
    {   // a 20 Msps window around 2440 MHz: channels 17, 18, 19 inside, the network hops over them
        WhartGenConfig c = cfgFor(20e6, 2440e6, 17, 19, 30);
        const int sent = expectedFrames(c, 1.0);
        const WhartTelemetry t = run(c, 2440e6, 1.0);
        report("20 Msps, hopping on 17 - 19", t, sent);
        CHECK(t.blocksOk >= (uint64_t)(sent * 0.9) && t.blocksBad <= 2, "%llu good of %d, %llu other", (unsigned long long)t.blocksOk, sent, (unsigned long long)t.blocksBad);
        CHECK(t.channelsListened == 3 && t.channelMask == (7u << 6), "channels listened %d mask %X", t.channelsListened, t.channelMask);
        uint64_t sum = 0, outside = 0;
        for (int i = 0; i < kWhChannels; i++) { sum += t.perChannel[i]; if (i < 6 || i > 8) outside += t.perChannel[i]; }
        CHECK(outside == 0 && sum == t.blocksOk && t.perChannel[6] > 5 && t.perChannel[7] > 5 && t.perChannel[8] > 5, "per channel: outside %llu, 17: %llu 18: %llu 19: %llu", (unsigned long long)outside, (unsigned long long)t.perChannel[6], (unsigned long long)t.perChannel[7], (unsigned long long)t.perChannel[8]);
        content("20 Msps", t);
        for (const auto& f : t.log) CHECK(f.channel >= 17 && f.channel <= 19 && f.rssi > -120, "log channel %d", f.channel);
        // the saved results come back
        WhartReceiver r;
        r.configure(20e6);
        std::string blob;
        {
            WhartGenerator gen(c);
            WhartReceiver r1;
            r1.configure(20e6); r1.setCenterHz(2440e6);
            std::vector<cf32> buf(16384);
            for (size_t d = 0; d < 6000000; d += buf.size()) { gen.generate(buf.data(), buf.size()); r1.feed(buf.data(), buf.size()); }
            blob = r1.saveResults();
        }
        CHECK(r.loadResults(blob) && !r.loadResults("garbage"), "load");
        WhartTelemetry t2;
        r.telemetry(t2, 0);
        CHECK(t2.networks.size() == 2 && t2.devices.size() >= 6 && !t2.log.empty(), "restored %zu networks %zu devices", t2.networks.size(), t2.devices.size());
        r.clearResults();
        WhartTelemetry t3;
        r.telemetry(t3, 0);
        CHECK(t3.networks.empty() && t3.devices.empty() && t3.log.empty(), "cleared");
    }
    {   // a channel mask: only channel 18
        WhartGenConfig c = cfgFor(20e6, 2440e6, 17, 19, 30);
        const WhartTelemetry t = run(c, 2440e6, 1.0, 1u << 7);
        printf("  mask channel 18 only: %llu frames, %d channels\n", (unsigned long long)t.blocksOk, t.channelsListened);
        uint64_t others = 0;
        for (int i = 0; i < kWhChannels; i++) if (i != 7) others += t.perChannel[i];
        CHECK(t.channelsListened == 1 && others == 0 && t.perChannel[7] > 5, "mask: %d channels, others %llu, ch18 %llu", t.channelsListened, (unsigned long long)others, (unsigned long long)t.perChannel[7]);
    }
    {   // a wider window with five channels (16 - 20), 30 Msps
        WhartGenConfig c = cfgFor(30e6, 2440e6, 16, 20, 30);
        const int sent = expectedFrames(c, 0.75);
        const WhartTelemetry t = run(c, 2440e6, 0.75);
        report("30 Msps, hopping on 16 - 20", t, sent);
        CHECK(t.channelsListened == 5 && t.blocksOk >= (uint64_t)(sent * 0.9) && t.blocksBad <= 2, "%d channels, %llu good of %d", t.channelsListened, (unsigned long long)t.blocksOk, sent);
        int used = 0;
        for (int i = 5; i <= 9; i++) if (t.perChannel[i] > 0) used++;
        CHECK(used >= 4, "frames on %d of 5 channels", used);
    }
    {   // the capture centred between channels (2437.3 MHz): no channel is at the centre
        WhartGenConfig c = cfgFor(20e6, 2437.3e6, 16, 19, 30);
        const int sent = expectedFrames(c, 0.75);
        const WhartTelemetry t = run(c, 2437.3e6, 0.75);
        report("20 Msps, centre 2437.3 MHz", t, sent);
        CHECK(t.channelsListened == 4 && t.blocksOk >= (uint64_t)(sent * 0.9), "off-centre: %d channels, %llu of %d", t.channelsListened, (unsigned long long)t.blocksOk, sent);
    }
    {   // carrier offsets of the capture (the radio's error at 2.4 GHz is up to +-100 kHz) and the chip clock, in both directions, and together
        const double cfos[] = {100e3, -100e3, 60e3, -60e3};   // the first two without the devices' own offsets (up to +-40 kHz, in the schedule), the others with
        const double ppms[] = {40, -40, 40, -40};
        for (int i = 0; i < 4; i++) {
            WhartGenConfig c = cfgFor(8e6, 2440e6, 18, 18, 14);
            c.cfoHz = cfos[i]; c.clockPpm = ppms[i]; c.seed = (uint32_t)(31 + i);
            if (i < 2) for (auto& f : c.frames) f.cfoHz = 0;
            const int sent = expectedFrames(c, 1.0);
            const WhartTelemetry t = run(c, 2440e6, 1.0);
            char nm[80]; snprintf(nm, sizeof nm, "8 Msps %+.0f kHz %+.0f ppm 14 dB", cfos[i] / 1e3, ppms[i]);
            report(nm, t, sent);
            CHECK(t.blocksOk >= (uint64_t)(sent * 0.85) && t.blocksBad <= 3, "%s: %llu of %d", nm, (unsigned long long)t.blocksOk, sent);
        }
    }
    {   // other sample rates, one channel at the centre
        const double rates[] = {4e6, 6.4e6, 10e6, 13e6};
        for (double rate : rates) {
            WhartGenConfig c = cfgFor(rate, 2440e6, 18, 18, 20);
            c.cfoHz = 20e3; c.clockPpm = 15; c.seed = 77;
            const int sent = expectedFrames(c, 1.0);
            const WhartTelemetry t = run(c, 2440e6, 1.0);
            char nm[64]; snprintf(nm, sizeof nm, "%.1f Msps, 20 dB", rate / 1e6);
            report(nm, t, sent);
            CHECK(t.blocksOk >= (uint64_t)(sent * 0.9) && t.blocksBad <= 2 && t.channelsListened >= 1, "%s: %llu of %d", nm, (unsigned long long)t.blocksOk, sent);
        }
    }
    {   // noise sweep: carrier to noise in 2 MHz, one channel
        double threshold = 99;
        double frac[16] = {};
        const double snrs[] = {0, 2, 4, 6, 8, 10, 12};
        for (int i = 0; i < 7; i++) {
            WhartGenConfig c = cfgFor(8e6, 2440e6, 18, 18, snrs[i]);
            c.seed = (uint32_t)(51 + i);
            const int sent = expectedFrames(c, 1.0);
            const WhartTelemetry t = run(c, 2440e6, 1.0);
            frac[i] = sent ? (double)t.blocksOk / sent : 0;
            printf("  SNR %4.1f dB: %llu of %d (%.0f %%), %llu damaged\n", snrs[i], (unsigned long long)t.blocksOk, sent, 100 * frac[i], (unsigned long long)t.blocksBad);
            if (frac[i] >= 0.9 && threshold > 98) threshold = snrs[i];
        }
        printf("  decode threshold (90 %% of frames): %.0f dB carrier to noise in 2 MHz\n", threshold);
        CHECK(frac[4] >= 0.8 && frac[6] >= 0.9, "8 dB: %.2f, 12 dB: %.2f", frac[4], frac[6]);
        CHECK(frac[2] >= 0.4, "4 dB: %.2f", frac[2]);
    }
    {   // an unknown centre (a file): one channel at the centre of the capture, channel number unknown
        WhartGenConfig c = cfgFor(4e6, zigbee::channelMhz(15) * 1e6, 15, 15, 25);
        const int sent = expectedFrames(c, 1.0);
        const WhartTelemetry t = run(c, 0, 1.0);
        report("unknown centre", t, sent);
        CHECK(t.channelsListened == 1 && t.channelMask == 0 && t.blocksOk >= (uint64_t)(sent * 0.9), "unknown centre: %llu of %d", (unsigned long long)t.blocksOk, sent);
        for (const auto& f : t.log) CHECK(f.channel == 0, "channel %d", f.channel);
    }
    {   // plain Zigbee frames on a channel: 802.15.4 frames, none of them WirelessHART
        ZigbeeGenConfig z;
        z.rate = 4e6; z.snrDb = 30; z.frames = zigbeeTestSchedule();
        ZigbeeGenerator gen(z);
        WhartReceiver r;
        r.configure(4e6); r.setCenterHz(zigbee::channelMhz(15) * 1e6);
        std::vector<cf32> buf(16384);
        for (size_t d = 0; d < 4000000; d += buf.size()) { gen.generate(buf.data(), buf.size()); r.feed(buf.data(), buf.size()); }
        WhartTelemetry t;
        r.telemetry(t, 0);
        printf("  Zigbee frames: %llu read as WirelessHART, %llu other 802.15.4 frames\n", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
        CHECK(t.blocksOk == 0 && t.blocksBad >= 20 && t.networks.empty() && t.devices.empty() && t.log.empty(), "Zigbee read as WirelessHART: %llu, other %llu", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
        CHECK(t.otherPerChannel[4] == t.blocksBad, "other frames by channel");
    }
    {   // noise alone: nothing
        WhartGenConfig c; c.rate = 20e6; c.snrDb = 0; c.amp = 0.3;
        const WhartTelemetry t = run(c, 2440e6, 0.5);
        printf("  noise: %llu good, %llu other\n", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
        CHECK(t.blocksOk == 0 && t.networks.empty() && t.devices.empty() && t.log.empty() && t.channelsListened == 3, "noise: %llu frames, %zu networks, %d channels", (unsigned long long)t.blocksOk, t.networks.size(), t.channelsListened);
    }
    {   // below 4 Msps the mode says so and listens to nothing
        WhartReceiver r;
        r.configure(2e6);
        CHECK(!r.ready(), "2 Msps ready");
        std::vector<cf32> buf(65536);
        for (int i = 0; i < 40; i++) r.feed(buf.data(), buf.size());
        WhartTelemetry t;
        r.telemetry(t, 0);
        CHECK(t.channelsListened == 0 && t.blocksOk == 0, "2 Msps: %d channels", t.channelsListened);
    }
    return testSummary("whart rx");
}
