// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DTMB receiver on the test signal for every valid combination: 11 profiles (constellation and code rate) x 3 PN headers x both
// interleavers (240 and 720 symbols) x multi-carrier (C=3780) and single carrier (C=1). Issue #725: 32QAM 0.8, PN595, interleaver 2, C=1
// showed the constellation but no codeword. Packets must be bit exact and flow soon after the start.
#include "dect2/dtmb/dtmb_gen.h"
#include "dect2/dtmb/dtmb_rx.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace dect2;
using namespace dect2::dtmb;

static int failures = 0;

struct Res { uint64_t good = 0, wrong = 0; double firstGood = -1; DtmbTelemetry tel; };

static Res run(const SignalConfig& sc, double seconds) {
    Res r;
    Signal sig(sc, testPacketSource(1));
    DtmbReceiver rx;
    rx.configure(sc.rate);
    rx.setDecoderThreads(0);   // decode inside feed(): nothing is dropped for lack of time
    double now = 0;
    rx.setPacketCallback([&](const uint8_t* p, size_t n, double) {
        for (size_t i = 0; i < n; i++) {
            uint32_t num = 0xFFFFFFFFu;
            if (checkTestPacket(p + i * 188, 1, &num)) { r.good++; if (r.firstGood < 0) r.firstGood = now; } else r.wrong++;
        }
    });
    const size_t total = (size_t)(seconds * sc.rate);
    std::vector<cf32> buf;
    uint64_t last = 0;
    for (size_t done = 0; done < total;) {
        const size_t n = std::min<size_t>(16384, total - done);
        buf.resize(n);
        sig.generate(buf.data(), n);
        now = (double)done / sc.rate;
        rx.feed(buf.data(), n);
        done += n;
        DtmbTelemetry t;
        if (rx.telemetry(t, last)) { last = t.seq; r.tel = t; }
    }
    rx.flush();
    return r;
}

int main(int argc, char** argv) {
    const char* only = argc > 1 ? argv[1] : nullptr;
    const Header headers[] = {Header::Pn420, Header::Pn595, Header::Pn945};
    int cases = 0;
    for (int pn = 0; pn < 11; pn++) {
        Profile p; profileFromSi(3 + 2 * pn, p);
        for (Header h : headers) for (int mode2 = 0; mode2 < 2; mode2++) for (int c1 = 0; c1 < 2; c1++) {
            p.mode2 = mode2 != 0;
            char name[96];
            snprintf(name, sizeof name, "%s %s %s mode %d %s", headerInfo(h).name, mappingName(p.map), rateName(p.rate), mode2 + 1, c1 ? "C=1" : "C=3780");
            if (only && !strstr(name, only)) continue;
            SignalConfig sc;
            sc.rate = 8e6; sc.snrDb = 32;
            sc.tx.header = h; sc.tx.profile = p;
            sc.tx.phaseRotate = h != Header::Pn595;
            if (c1) { sc.tx.carriers = 1; sc.tx.phaseRotate = false; }
            const double seconds = mode2 ? 2.4 : 1.6;
            const Res r = run(sc, seconds);
            const double perSec = netBitrate(h, p) / kTsBits;
            const double lock = mode2 ? 1.2 : 0.8;
            printf("  %-44s first packet %.2f s, %llu good, %llu wrong (of about %.0f); blocks ok %llu bad %llu\n", name, r.firstGood, (unsigned long long)r.good,
                   (unsigned long long)r.wrong, perSec * (seconds - lock), (unsigned long long)r.tel.blocksOk, (unsigned long long)r.tel.blocksBad);
            cases++;
            bool ok = r.firstGood >= 0 && r.firstGood < lock && r.wrong == 0 && (double)r.good >= 0.9 * perSec * (seconds - lock);
            if (!ok) { failures++; printf("FAIL %s\n", name); }
        }
    }
    printf("%d combinations, %d failed\n", cases, failures);
    return failures ? 1 : 0;
}
