// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i: protocol round trip, loopback at several radio rates, impairments (carrier offset, off-centre, clock error), the SNR threshold,
// bad CRC rejected, FLARM frames and noise give no aircraft.
#include "dect2/flarm/flarm_gen.h"
#include "dect2/p3i/p3i_gen.h"
#include "dect2/p3i/p3i_proto.h"
#include "dect2/p3i/p3i_rx.h"
#include "dect2/p3i/p3i_tel.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static P3iTx mk(double t, uint32_t id, double lat, double lon, int alt, int trk, int kt, int type) {
    P3iTx tx; tx.timeSec = t;
    tx.pkt.icao = id; tx.pkt.lat = lat; tx.pkt.lon = lon; tx.pkt.altM = alt; tx.pkt.trackDeg = trk; tx.pkt.speedKt = kt; tx.pkt.acType = type;
    tx.pkt.msd[0] = 0xf; tx.pkt.msd[1] = 0x5;
    return tx;
}

static P3iTelemetry run(const std::vector<cf32>& x, double rate, double offHz = 0) {
    P3iReceiver r;
    r.configure(rate);
    r.setSignalOffset(offHz);
    r.setReference(52.0, 0.0);
    P3iTelemetry last; uint64_t seq = 0;
    for (size_t i = 0; i < x.size(); i += 16384) {
        r.feed(x.data() + i, std::min<size_t>(16384, x.size() - i));
        P3iTelemetry t;
        if (r.telemetry(t, seq)) { seq = t.seq; last = std::move(t); }
    }
    P3iTelemetry t;
    if (r.telemetry(t, 0)) last = std::move(t);
    return last;
}

static const P3iAircraft* find(const P3iTelemetry& t, uint32_t id) {
    for (const auto& a : t.aircraft) if (a.id == id) return &a;
    return nullptr;
}

static std::vector<P3iTx> three() {
    return {mk(0.02, 0x374780, 56.5, 38.9, 138, 90, 62, 0x1f), mk(0.06, 0x4CA123, 52.25, -0.5, 1200, 270, 95, 1), mk(0.10, 0x405FEE, 51.5, 0.25, 640, 359, 40, 7)};
}

int main() {
    // ---- protocol
    {   // the example packet of the public source (icao=374780, lon 38.9, lat 56.5, alt 138, type 0x1f), CRC byte 0x3b
        const uint8_t ex[24] = {0x24, 0x80, 0x47, 0x37, 0x9a, 0x99, 0x1b, 0x42, 0x00, 0x00, 0x62, 0x42, 0x8a, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x1f, 0x3b};
        p3i::Packet p;
        CHECK(p3i::parsePayload(ex, p) && p.icao == 0x374780 && p.altM == 138 && p.acType == 0x1f && std::fabs(p.lon - 38.9) < 1e-4 && std::fabs(p.lat - 56.5) < 1e-4,
              "public example payload");
        uint8_t f[p3i::kAfterSync]; p3i::Packet q = mk(0, 0xABCDEF, -33.5, 151.25, 300, 180, 120, 3).pkt, r;
        p3i::buildFrame(q, f);
        CHECK(p3i::parseFrame(f, r) && r.icao == q.icao && r.altM == 300 && r.speedKt == 120 && r.trackDeg == 180 && r.acType == 3, "frame round trip");
        f[10] ^= 1;
        CHECK(!p3i::parseFrame(f, r), "frame with a flipped bit rejected");
        CHECK(p3i::crc8((const uint8_t*)"123456789", 9, 0) == 0xF4, "CRC-8 check value");
    }
    CHECK(p3iTuning().stdMode == 911, "tuning");
    // ---- loopback at several radio rates
    for (double rate : {307200.0, 1e6, 2.4e6, 2.56e6}) {
        const auto x = p3iScene(rate, 0.25, three(), -200);
        const auto t = run(x, rate);
        CHECK(t.blocksOk == 3 && t.aircraftCount == 3, "rate %.0f: %llu packets, %u aircraft", rate, (unsigned long long)t.blocksOk, t.aircraftCount);
        const P3iAircraft* a = find(t, 0x374780);
        CHECK(a && a->altM == 138 && a->acTypeRaw == 0x1f && std::fabs(a->lat - 56.5) < 1e-4 && a->hasRange, "rate %.0f: aircraft fields", rate);
        const P3iAircraft* b = find(t, 0x4CA123);
        CHECK(b && b->speedKt == 95 && b->trackDeg == 270 && b->altM == 1200, "rate %.0f: second aircraft", rate);
    }
    // ---- impairments at 1 Msps: carrier offset, clock error, off-centre
    for (double cfo : {-6000.0, 0.0, 6000.0}) {
        auto txs = three(); for (auto& tx : txs) tx.cfoHz = cfo;
        const auto t = run(p3iScene(1e6, 0.25, txs, 20), 1e6);
        CHECK(t.blocksOk == 3, "cfo %+.0f Hz: %llu of 3 at 20 dB", cfo, (unsigned long long)t.blocksOk);
    }
    for (double ppm : {-300.0, 300.0}) {
        const auto t = run(p3iScene(1e6, 0.25, three(), 20, ppm), 1e6);
        CHECK(t.blocksOk == 3, "clock %+.0f ppm: %llu of 3", ppm, (unsigned long long)t.blocksOk);
    }
    for (double off : {-350000.0, 220000.0}) {
        auto txs = three(); for (auto& tx : txs) tx.cfoHz = off;
        const auto t = run(p3iScene(2.4e6, 0.25, txs, 20), 2.4e6, off);
        CHECK(t.blocksOk == 3, "off-centre %+.0f Hz: %llu of 3", off, (unsigned long long)t.blocksOk);
    }
    // ---- SNR sweep (burst power over noise in 50 kHz): packets decoded out of 60
    {
        double thr = 99;
        for (double snr = 20; snr >= 0; snr -= 1) {
            int ok = 0;
            for (int rep = 0; rep < 6; rep++) {
                std::vector<P3iTx> txs;
                for (int i = 0; i < 10; i++) txs.push_back(mk(0.01 + i * 0.012, 0x100000 + rep * 16 + i, 51.0 + 0.01 * i, 0.1, 500 + i, 10 * i, 60, 1));
                ok += (int)run(p3iScene(1e6, 0.14, txs, snr, 0, 100 + rep), 1e6).blocksOk;
            }
            printf("snr %4.1f dB: %d / 60\n", snr, ok);
            if (ok >= 54) thr = snr;
        }
        printf("P3i threshold (90%% of packets): %.1f dB in 50 kHz\n", thr);
        CHECK(thr <= 13.0, "threshold %.1f dB is worse than 13 dB", thr);
    }
    // ---- bad CRC, noise, FLARM
    {
        auto txs = three(); for (auto& tx : txs) tx.badCrc = true;
        const auto t = run(p3iScene(1e6, 0.25, txs, 25), 1e6);
        CHECK(t.blocksOk == 0 && t.aircraftCount == 0, "bad CRC packets accepted");
        const auto n = run(p3iScene(1e6, 4.0, {}, 0), 1e6);
        CHECK(n.blocksOk == 0 && n.aircraftCount == 0, "noise only: %llu packets", (unsigned long long)n.blocksOk);
        std::vector<FlarmTx> fx;
        for (int i = 0; i < 20; i++) { FlarmTx f; f.timeSec = 0.05 + i * 0.1; f.channel = i & 1; f.raw.assign(24, (uint8_t)(0x35 * i + 7)); f.keyTime = 1800000000; fx.push_back(f); }
        const auto fs = flarmScene(1e6, 2.2, fx, 25);
        for (double off : {0.0, 100000.0, -100000.0}) {
            const auto t2 = run(fs, 1e6, off);
            CHECK(t2.blocksOk == 0 && t2.aircraftCount == 0, "FLARM frames decoded as P3i (offset %.0f)", off);
        }
    }
    return testSummary("p3i");
}
