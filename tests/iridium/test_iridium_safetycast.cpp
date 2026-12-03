// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium SafetyCast: the message layer of MSC.1/Circ.1613/Rev.2 (C codes, text, NNNN) carried in short burst data. The carrier is
// inferred, so the test checks the parser and the list against the manual's own examples, through the IDA frame layer.
#include "dect2/iridium/iridium_frame.h"
#include "dect2/iridium/iridium_safetycast.h"
#include "dect2/iridium/iridium_tel.h"
#include <cstdio>
using namespace dect2;
#include "../common/test_util.h"

static IridiumFrame ida(const std::vector<uint8_t>& payload, int ctr, bool more) {
    IridiumBurstBits b;
    b.bits = iridiumBuildIda(payload, ctr, more);
    return decodeIridiumBurst(b);
}

// pushes a packet through IDA frames, the assembler, the SBD parser and the SafetyCast list; returns the ingest result (-1 nothing joined)
static int feed(IridiumTelemetry& t, const std::vector<uint8_t>& pk, double time, bool corrupt = false) {
    IridiumIdaAssembler a;
    const auto parts = iridiumSplitIda(pk);
    int res = -1;
    for (size_t i = 0; i < parts.size(); i++) {
        IridiumFrame f = ida(parts[i], (int)i, i + 1 < parts.size());
        if (corrupt && i == 1) { IridiumBurstBits b; b.bits = iridiumBuildIda(parts[i], (int)i, true); for (size_t k = 0; k < 12; k++) b.bits[b.bits.size() / 2 + k] ^= 1; f = decodeIridiumBurst(b); }
        if (!(f.type == IridiumType::IDA && f.ok)) return -2;
        for (const auto& p : a.feed(f, true, 1626.0e6, time + 0.09 * i)) {
            res = iridiumSafetyCastIngest(t.safetycast, t.safetycastSerial, p, iridiumParseSbd(p.data, true), 1000);
        }
    }
    return res;
}

int main() {
    IridiumTelemetry t;
    // 1: NAVAREA warning (C2 = 31, C3 = the NAVAREA number), 2: circular piracy warning, 3: SAR coordination to a rectangle (urgency)
    const auto m1 = iridiumBuildSbdSafetyCast(1, 31, "08", 11, "NAVAREA VIII 123/26. GULF OF OMAN. BUOY ADRIFT.", 17);
    const auto m2 = iridiumBuildSbdSafetyCast(2, 24, "26S054W070", 16, "PIRACY ATTACK WARNING. SKIFF SIGHTED.", 18, true);
    const auto m3 = iridiumBuildSbdSafetyCast(2, 34, "60N010W30025", 1, "SAR. VESSEL OVERDUE. KEEP LOOKOUT.", 19);
    CHECK(feed(t, m1, 10) == 1 && feed(t, m2, 20) == 1 && feed(t, m3, 30) == 1, "three new messages, got %zu", t.safetycast.size());
    CHECK(t.safetycast.size() == 3, "list %zu", t.safetycast.size());
    if (t.safetycast.size() == 3) {
        const auto& a = t.safetycast[0].m;
        CHECK(a.valid && a.c1 == 1 && a.priority == "safety" && a.c2 == 31 && a.c3 == "08" && a.c4 == 11 && a.c5 == 0 && a.areaKind == 1 && a.area == "NAVAREA/METAREA 08" && a.msgId == 17, "m1 fields '%s' '%s' id %d", a.priority.c_str(), a.area.c_str(), a.msgId);
        CHECK(a.text == "NAVAREA VIII 123/26. GULF OF OMAN. BUOY ADRIFT." && !a.test && a.service == "NAVAREA/METAREA warning", "m1 text '%s'", a.text.c_str());
        const auto& b = t.safetycast[1].m;
        CHECK(b.c1 == 2 && b.priority == "urgency" && b.c2 == 24 && b.areaKind == 4 && b.lat == -26 && b.lon == -54 && b.radiusNm == 70 && b.c4 == 16 && b.msgId == 18, "m2 fields lat %.0f lon %.0f r %d", b.lat, b.lon, b.radiusNm);
        CHECK(b.text == "PIRACY ATTACK WARNING. SKIFF SIGHTED." && b.area == "26S 054W r70 nm", "m2 text/area '%s' '%s'", b.text.c_str(), b.area.c_str());
        const auto& c = t.safetycast[2].m;
        CHECK(c.c2 == 34 && c.areaKind == 3 && c.lat == 60 && c.lon == -10 && c.extLat == 30 && c.extLon == 25 && c.c4 == 1 && c.msgId == 19, "m3 fields lat %.0f lon %.0f ext %d/%d", c.lat, c.lon, c.extLat, c.extLon);
        CHECK(c.text == "SAR. VESSEL OVERDUE. KEEP LOOKOUT." && c.area == "SW 60N 010W +30N +25E" && c.service == "SAR coordination, rectangle", "m3 text '%s' area '%s'", c.text.c_str(), c.area.c_str());
    }
    // the service repeats a message: counted, not listed again
    CHECK(feed(t, m1, 40) == 2 && t.safetycast.size() == 3 && t.safetycast[0].repeats == 1, "repeat %zu", t.safetycast.size());
    // a frame with a flipped bit does not join, so nothing is listed
    const size_t before = t.safetycast.size();
    CHECK(feed(t, iridiumBuildSbdSafetyCast(1, 31, "09", 11, "NAVAREA IX. SHOULD NOT APPEAR.", 20), 50, true) == -2 && t.safetycast.size() == before, "corrupted frame accepted (%zu)", t.safetycast.size());
    // the parser keeps to the manual's syntax
    CHECK(!iridiumParseSafetyCast("0 1 31 08 11 00\r\nNO END MARKER").valid, "no NNNN");
    CHECK(!iridiumParseSafetyCast("0 1 31 22 11 00\r\nBAD NAVAREA\r\nNNNN").valid, "NAVAREA 22");
    CHECK(!iridiumParseSafetyCast("0 1 24 26S054W07 11 00\r\nSHORT ADDRESS\r\nNNNN").valid, "circle address one digit short");
    CHECK(!iridiumParseSafetyCast("0 4 31 08 11 00\r\nBAD PRIORITY\r\nNNNN").valid, "priority 4");
    CHECK(!iridiumParseSafetyCast("0 1 99 08 11 00\r\nBAD SERVICE\r\nNNNN").valid, "service 99");
    CHECK(iridiumParseSafetyCast("0 3 14 26S054W010 01 00\r\nTEST MESSAGE DISTRESS RELAY\r\nNNNN").test, "test message flag");
    CHECK(iridiumParseSafetyCast("0 1 13 08BA 11 00\r\nCOASTAL WARNING\r\nNNNN").area == "coastal 08 B A", "coastal area");
    printf(fails ? "iridium safetycast: %d FAILED\n" : "iridium safetycast: all passed\n", fails);
    return fails ? 1 : 0;
}
