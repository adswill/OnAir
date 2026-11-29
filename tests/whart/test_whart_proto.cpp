// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART DLPDU and network header reader: every packet type, 2-byte and 8-byte addressing, priorities, key bit, graph / proxy / source
// routes, byte-exact fields; the reader must refuse plain Zigbee frames, damaged headers and random bytes (never read them as WirelessHART).
#include "dect2/whart/whart_gen.h"
#include "dect2/whart/whart_proto.h"
#include "dect2/zigbee/zigbee_gen.h"
#include "dect2/zigbee/zigbee_proto.h"
#include <cstdio>
#include <random>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    using namespace whart;
    // every type and priority, short and long addresses, both key states
    int built = 0;
    for (int type : {Ack, Advertise, KeepAlive, Disconnect, Data})
        for (int prio = 0; prio < 4; prio++)
            for (int key = 0; key < 2; key++)
                for (int dl = 0; dl < 2; dl++)
                    for (int sl = 0; sl < 2; sl++) {
                        DlBuild b; b.type = type; b.priority = prio; b.networkKey = key; b.destLong = dl; b.srcLong = sl;
                        b.networkId = 0xBEEF; b.destExt = 0x001B1E0102030405ull; b.srcExt = 0x00207B1112131415ull; b.destShort = 0x1234; b.srcShort = 0x4321;
                        b.seq = 0x77;
                        if (type == Advertise) { b.destLong = false; b.destShort = 0xFFFF; b.seq = 0x77; b.payload = buildAdvertise(0x0234567877ull, 3, 0x7FF0); }
                        if (type == Ack) b.payload = {0x00, 0x34, 0x12};
                        if (type == Data) { NpduBuild n; n.destShort = 0xF981; n.srcShort = 0x0020; n.secured = {1, 2, 3, 4, 5}; b.payload = buildNpdu(n); }
                        const std::vector<uint8_t> psdu = whart::build(b);
                        Dlpdu d;
                        const bool ok = analyse(psdu.data(), psdu.size(), d);
                        built++;
                        CHECK(ok && d.ok && d.type == type && d.priority == prio && d.networkKey == (key != 0) && d.networkId == 0xBEEF && d.seq == 0x77, "type %d prio %d key %d: ok %d type %d prio %d", type, prio, key, ok, d.type, d.priority);
                        CHECK(d.destLong == b.destLong && d.srcLong == b.srcLong, "address sizes");
                        if (ok) {
                            if (b.srcLong) CHECK(d.srcExt == b.srcExt && srcText(d) == "00:20:7B:11:12:13:14:15", "src %s", srcText(d).c_str()); else CHECK(d.srcShort == 0x4321 && srcText(d) == "0x4321", "src %s", srcText(d).c_str());
                            if (b.destLong) CHECK(d.destExt == b.destExt, "dest ext"); else if (type != Advertise) CHECK(d.destShort == 0x1234, "dest");
                            CHECK(d.mic == 0x5A5A1234u, "MIC %08X", d.mic);
                            CHECK(!d.info.empty(), "no info line");
                        }
                    }
    printf("  %d frames built and read back\n", built);

    {   // the advertisement fields
        DlBuild b; b.type = Advertise; b.destShort = 0xFFFF; b.srcShort = 0xF980; b.seq = 0xA5; b.networkKey = false; b.priority = Command;
        b.payload = buildAdvertise(0x00000003E8A5ull, 0x02, 0x7FFE);
        Dlpdu d; const auto psdu = whart::build(b);
        CHECK(analyse(psdu.data(), psdu.size(), d) && d.asn == 0x3E8A5ull && d.joinControl == 2 && d.channelMap == 0x7FFE && d.mapChannels == 14 && d.broadcast && !d.networkKey, "advertise: ASN %llX map %04X", (unsigned long long)d.asn, d.channelMap);
        CHECK(d.info.find("Advertise") != std::string::npos && d.info.find("ASN 256165") != std::string::npos, "advertise info: %s", d.info.c_str());
        // the sequence number does not belong to the ASN, the channel map is empty or names channel 26, the ASN is not a slot count: not an advertisement
        for (int k = 0; k < 6; k++) {
            DlBuild c = b;
            if (k == 0) c.seq = 0x10;
            if (k == 1) c.payload = buildAdvertise(0x3E8A5ull, 2, 0x0000);
            if (k == 2) c.payload = buildAdvertise(0x3E8A5ull, 2, 0x8001);
            if (k == 4) { c.payload = buildAdvertise(0x3E8A5ull, 2, 0x7FFF); c.payload[6] = 0; }    // map size 0
            if (k == 5) { c.payload = buildAdvertise(0x3E8A5ull, 2, 0x7FFF); c.payload[6] = 40; }   // map larger than the 2.4 GHz band
            if (k == 3) c.payload = buildAdvertise(0x10000000A5ull, 2, 0x7FFF);
            const auto p2 = whart::build(c);
            Dlpdu e;
            CHECK(!analyse(p2.data(), p2.size(), e), "bad advertisement %d accepted", k);
        }
        // not broadcast
        DlBuild c = b; c.destShort = 0x0010;
        const auto p3 = whart::build(c); Dlpdu e;
        CHECK(!analyse(p3.data(), p3.size(), e), "unicast advertisement accepted");
    }
    {   // the network layer header, routes, byte exact
        DlBuild b; b.type = Data; b.priority = ProcessData; b.destShort = 0x0011; b.srcShort = 0x0012;
        NpduBuild n; n.ttl = 25; n.graphId = 0x0234; n.asnSnippet = 0xBEEF; n.destShort = 0xF981; n.srcShort = 0x0033; n.sourceRoute = true; n.route = {0x0011, 0x0012, 0x0013}; n.proxy = true; n.proxyNick = 0x0044;
        n.secured = {9, 9, 9, 9};
        b.payload = buildNpdu(n);
        const auto psdu = whart::build(b); Dlpdu d;
        CHECK(analyse(psdu.data(), psdu.size(), d) && d.npdu && d.ttl == 25 && d.graphId == 0x0234 && d.asnSnippet == 0xBEEF && d.netDestShort == 0xF981 && d.netSrcShort == 0x0033, "npdu fields");
        CHECK(d.sourceRoute && d.route.size() == 3 && d.route[0] == 0x0011 && d.route[2] == 0x0013 && d.proxyRoute && d.proxy == 0x0044, "routes");
        CHECK(d.info.find("source route 3 hops") != std::string::npos && d.info.find("encrypted") != std::string::npos, "info %s", d.info.c_str());
        // 8-byte network addresses
        NpduBuild m; m.destLong = m.srcLong = true; m.destExt = 0x001B1E0000000001ull; m.srcExt = 0x00207B0000000009ull; m.secured = {1, 2, 3};
        DlBuild c; c.type = Data; c.payload = buildNpdu(m); c.srcShort = 5; c.destShort = 6;
        const auto p2 = whart::build(c); Dlpdu e;
        CHECK(analyse(p2.data(), p2.size(), e) && e.npdu && e.netDestExt == m.destExt && e.netSrcExt == m.srcExt, "npdu long");
        // a source route that does not fit: the DLPDU is read, the network header is not
        NpduBuild o; o.sourceRoute = true; o.route = {1, 2}; o.destShort = 1; o.srcShort = 2;
        DlBuild f; f.type = Data; f.payload = buildNpdu(o); f.payload.resize(f.payload.size() - 3);
        const auto p3 = whart::build(f); Dlpdu g;
        CHECK(analyse(p3.data(), p3.size(), g) && !g.npdu && g.info.find("not readable") != std::string::npos, "short route");
    }
    {   // plain Zigbee frames are not WirelessHART
        int n = 0, bad = 0;
        for (const ZigbeeGenFrame& f : zigbeeTestSchedule()) { Dlpdu d; n++; if (analyse(f.psdu.data(), f.psdu.size(), d)) { bad++; printf("    taken for WirelessHART: %s\n", d.info.c_str()); } }
        CHECK(bad == 0 && n >= 10, "%d of %d Zigbee frames read as WirelessHART", bad, n);
    }
    {   // damaged headers
        DlBuild b; b.type = Data; b.priority = Normal; b.destShort = 1; b.srcShort = 2;
        NpduBuild n; n.destShort = 1; n.srcShort = 2; n.secured = {1, 2, 3};
        b.payload = buildNpdu(n);
        const auto good = whart::build(b);
        Dlpdu d;
        CHECK(analyse(good.data(), good.size(), d), "reference frame");
        auto t = good; t[0] = 0x61; CHECK(!analyse(t.data(), t.size(), d), "first byte 0x61");
        t = good; t[1] = 0x98; CHECK(!analyse(t.data(), t.size(), d), "address specifier 0x98");
        t = good; t[1] = 0xC8; CHECK(!analyse(t.data(), t.size(), d) || d.srcLong, "specifier long source on a short frame is read as long");
        const size_t sp = 5 + 2 + 2;
        t = good; t[sp] |= 0x40; CHECK(!analyse(t.data(), t.size(), d), "reserved bit 6");
        t = good; t[sp] = (uint8_t)((t[sp] & ~7) | 4); CHECK(!analyse(t.data(), t.size(), d), "type 4");
        t = good; t[sp] = (uint8_t)((t[sp] & ~7) | 5); CHECK(!analyse(t.data(), t.size(), d), "type 5");
        t = good; t[sp] = (uint8_t)((t[sp] & ~7) | 6); CHECK(!analyse(t.data(), t.size(), d), "type 6");
        for (size_t len = 0; len < 16; len++) CHECK(!analyse(good.data(), len, d), "length %zu", len);
        DlBuild k; k.type = KeepAlive; k.payload = {1};
        const auto kp = whart::build(k);
        CHECK(!analyse(kp.data(), kp.size(), d), "keep-alive with a payload");
        DlBuild dc; dc.type = Disconnect; dc.payload = {1, 2};
        const auto dp = whart::build(dc);
        CHECK(!analyse(dp.data(), dp.size(), d), "disconnect with a payload");
    }
    {   // random bytes with the fixed first two bytes: never a crash, and a random frame is rarely taken
        std::mt19937 rng(7);
        int taken = 0, total = 0;
        for (int i = 0; i < 20000; i++) {
            std::vector<uint8_t> v((size_t)(16 + rng() % 100));
            for (auto& x : v) x = (uint8_t)rng();
            v[0] = 0x41; v[1] = (uint8_t)(i % 4 == 0 ? 0x88 : i % 4 == 1 ? 0x8C : i % 4 == 2 ? 0xC8 : 0xCC);
            Dlpdu d;
            total++;
            if (analyse(v.data(), v.size(), d)) taken++;
        }
        printf("  random frames with the WirelessHART header bytes: %d of %d read\n", taken, total);
        CHECK(taken < total / 4, "%d of %d random frames read", taken, total);
    }
    return testSummary("whart proto");
}
