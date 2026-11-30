// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The position-fix fields shown in the vessel panel: the EPFD fix device (messages 4, 5, 11, 19, 21), the position accuracy and RAIM flags
// (messages 1 - 3, 18, 27), and the current subframes of the environmental report (DAC 1 FI 26, types 4 - 6, shown as hex). Each frame is built
// bit by bit from ITU-R M.1371-6 (field positions from the parameter tables, cumulative bit numbers) and IMO SN.1/Circ.289 for the subframe.
#include "dect2/ais/ais_apps.h"
#include "dect2/ais/ais_proto.h"
#include "dect2/ais/ais_tel.h"
#include <cstdio>
#include <string>

using namespace dect2;
using namespace dect2::ais;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static Bits header(int type, uint32_t mmsi, size_t len) {
    Bits b;
    putU(b, 0, 6, (uint32_t)type);
    putU(b, 8, 30, mmsi);
    b.resize(len, 0);
    return b;
}

static std::string field(const AisAppRecord& r, const char* key) {
    for (const auto& f : r.fields) if (f.key == key) return f.value;
    return "";
}

int main() {
    const uint32_t mmsi = 219000001;

    // position reports 1 - 3: position accuracy at bit 60, RAIM at bit 148
    for (int t = 1; t <= 3; t++) {
        AisMsg m;
        Bits b = header(t, mmsi, 168);
        putU(b, 60, 1, 1);                               // high accuracy, RAIM not in use
        CHECK(decodeMessage(b, m) && m.valid && m.posAccuracy == 1 && m.raim == 0, "type %d: PA 1 RAIM 0 read as %d %d", t, m.posAccuracy, m.raim);
        Bits c = header(t, mmsi, 168);
        putU(c, 148, 1, 1);                              // RAIM in use, accuracy low
        CHECK(decodeMessage(c, m) && m.valid && m.posAccuracy == 0 && m.raim == 1, "type %d: PA 0 RAIM 1 read as %d %d", t, m.posAccuracy, m.raim);
    }

    // standard class B position report 18: accuracy at bit 56, RAIM at bit 147
    {
        AisMsg m;
        Bits b = header(18, mmsi, 168);
        putU(b, 56, 1, 1);
        putU(b, 147, 1, 1);
        CHECK(decodeMessage(b, m) && m.valid && m.posAccuracy == 1 && m.raim == 1, "type 18: PA 1 RAIM 1 read as %d %d", m.posAccuracy, m.raim);
        Bits c = header(18, mmsi, 168);
        putU(c, 147, 1, 1);
        CHECK(decodeMessage(c, m) && m.valid && m.posAccuracy == 0 && m.raim == 1, "type 18: PA 0 RAIM 1 read as %d %d", m.posAccuracy, m.raim);
    }

    // long-range position 27 (96 bits): accuracy at bit 38, RAIM at bit 39
    {
        AisMsg m;
        Bits b = header(27, mmsi, 96);
        putU(b, 38, 1, 0);
        putU(b, 39, 1, 1);
        CHECK(decodeMessage(b, m) && m.valid && m.posAccuracy == 0 && m.raim == 1, "type 27: PA 0 RAIM 1 read as %d %d", m.posAccuracy, m.raim);
    }

    // EPFD: message 4 at bit 134 (4 bits), message 5 at 270, message 19 at 301, message 21 at 249
    {
        AisMsg m;
        Bits b = header(4, mmsi, 168);
        putU(b, 134, 4, 1);
        CHECK(decodeMessage(b, m) && m.valid && m.epfd == 1, "type 4: EPFD 1 read as %d", m.epfd);
        CHECK(std::string(aisEpfdText(m.epfd)) == "GPS", "type 4 fix device text");
    }
    {
        AisMsg m;
        Bits b = header(5, mmsi, 424);
        putU(b, 270, 4, 8);
        CHECK(decodeMessage(b, m) && m.valid && m.epfd == 8, "type 5: EPFD 8 read as %d", m.epfd);
        CHECK(std::string(aisEpfdText(m.epfd)) == "Galileo", "type 5 fix device text");
    }
    {
        AisMsg m;
        Bits b = header(19, mmsi, 312);
        putU(b, 301, 4, 13);
        CHECK(decodeMessage(b, m) && m.valid && m.epfd == 13, "type 19: EPFD 13 read as %d", m.epfd);
    }
    {
        AisMsg m;
        Bits b = header(21, mmsi, 272);
        putU(b, 249, 4, 15);
        CHECK(decodeMessage(b, m) && m.valid && m.epfd == 15, "type 21: EPFD 15 read as %d", m.epfd);
        CHECK(std::string(aisEpfdText(m.epfd)) == "internal GNSS", "type 21 fix device text");
    }
    CHECK(std::string(aisEpfdText(0)) == "not available" && std::string(aisEpfdText(10)) == "reserved", "EPFD table entries 0 and 10");
    CHECK(std::string(aisEpfdText(16)).empty() && std::string(aisEpfdText(-1)).empty(), "EPFD text out of range is empty");

    // environmental report, DAC 1 FI 26: a type 4 current subframe at bit 56 (112 bits), site 7 at bit 76 (7 bits)
    {
        AisMsg m; AisAppRecord r;
        Bits b = header(8, mmsi, 168);
        putU(b, 40, 10, 1);
        putU(b, 50, 6, 26);
        putU(b, 56, 4, 4);                               // subframe type 4
        putU(b, 76, 7, 7);                               // site 7
        CHECK(decodeMessage(b, m) && m.dac == 1 && m.fi == 26, "environmental: DAC 1 FI 26 header");
        CHECK(interpretApp(b, m, r) && r.title == "Environmental report", "environmental: title");
        // 112 bits as 28 hex digits: 4 (type), 00000, E (bits 80-83 = 1110), then zeros
        CHECK(field(r, "Site 7") == "current report, type 4, hex 400000E" + std::string(21, '0'), "subframe hex, got '%s'", field(r, "Site 7").c_str());
    }

    printf(fails ? "%d failures\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
