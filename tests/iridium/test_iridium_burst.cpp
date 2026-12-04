// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium Burst (toolkit "GDB"): a pager message whose text is base64 ('*' for '/', '-' for '=') of bytes ending in a CRC-16/XMODEM.
// The assembler marks it and keeps the bytes; ordinary pager text is not touched; SafetyCast carried in a Burst is found.
#include "dect2/iridium/iridium_frame.h"
#include "dect2/iridium/iridium_safetycast.h"
#include "dect2/iridium/iridium_sbd.h"
#include "dect2/iridium/iridium_tel.h"
#include <cstdio>
using namespace dect2;
#include "../common/test_util.h"

static std::vector<IridiumPagerMessage> run(const std::string& text, int ric) {
    IridiumMsgAssembler as;
    std::vector<IridiumPagerMessage> got;
    double now = 100;
    for (const auto& bits : iridiumBuildMsgParts(ric, 5, text)) {
        IridiumBurstBits b; b.bits = bits;
        auto o = as.feed(decodeIridiumBurst(b), now += 3);
        got.insert(got.end(), o.begin(), o.end());
    }
    return got;
}

int main() {
    // bytes whose base64 uses '/' and '=' so the substitutions are exercised
    std::vector<uint8_t> payload = {0xFB, 0xFF, 0xBF, 0x01, 0x02, 0x03, 0xFE, 0xEF, 0x7F};
    const std::string txt = iridiumBuildBurstText(payload);
    CHECK(txt.find('*') != std::string::npos || txt.find('-') != std::string::npos, "substitutions used: %s", txt.c_str());
    auto g = run(txt, 4001);
    CHECK(g.size() == 1 && g[0].complete && g[0].burst, "burst classified (%zu messages)", g.size());
    if (g.size() == 1) {
        CHECK(g[0].burstBytes.size() == payload.size() + 2 && std::equal(payload.begin(), payload.end(), g[0].burstBytes.begin()), "bytes recovered");
    }
    // ordinary text, and base64-looking text with a wrong CRC, are not bursts
    auto n = run("HELLO WORLD THIS IS PAGER TEXT", 4002);
    CHECK(n.size() == 1 && !n[0].burst && n[0].burstBytes.empty(), "plain text is not a burst");
    std::string bad = txt; bad[0] = bad[0] == 'A' ? 'B' : 'A';
    std::vector<uint8_t> tmp;
    CHECK(!iridiumDecodeBurstText(bad, tmp), "wrong CRC rejected");
    // SafetyCast inside a Burst payload is found by the same parser the SBD path uses
    const auto sc = iridiumBuildSbdSafetyCast(1, 31, "08", 11, "NAVAREA VIII 123/26. GULF OF OMAN. BUOY ADRIFT.", 17);
    auto g2 = run(iridiumBuildBurstText(sc), 4003);
    CHECK(g2.size() == 1 && g2[0].burst, "safetycast burst classified (%zu)", g2.size());
    if (g2.size() == 1 && g2[0].burst) {
        std::vector<uint8_t> d(g2[0].burstBytes.begin(), g2[0].burstBytes.end() - 2);
        IridiumTelemetry t; IridiumIdaPacket pk; pk.data = d;
        const int r = iridiumSafetyCastIngest(t.safetycast, t.safetycastSerial, pk, iridiumParseSbd(d, true), 1000);
        CHECK(r == 1 && t.safetycast.size() == 1 && t.safetycast[0].m.c2 == 31 && t.safetycast[0].m.area == "NAVAREA/METAREA 08", "safetycast found in burst (r=%d)", r);
    }
    printf(fails ? "iridium burst: %d FAILED\n" : "iridium burst: all passed\n", fails);
    return fails ? 1 : 0;
}
