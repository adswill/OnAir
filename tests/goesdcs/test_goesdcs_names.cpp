// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DCS platform name table: CSV loading (header, quotes, comments, bad rows) and the lookup by the receiver's 8-hex-digit address.
#include "dect2/goesdcs/dcs_names.h"
#include <cstdio>
#include <string>
using namespace dect2::dcs;
#include "../common/test_util.h"

int main() {
    // lookup is case-insensitive, accepts 0x, and an unknown address is shown as it is
    {
        StationNames t;
        const std::string csv =
            "\xEF\xBB\xBF" "address,name,lat,lon,agency\r\n"
            "# comment line\r\n"
            "\r\n"
            "3F2A0C10,Kansas City River Gauge,39.1,-94.6,USGS\r\n"
            "0x0AB00000,\"Tide, Pier 3\",52.5,4.75,NOAA\r\n"
            "zzzz0000,bad address,1,2,x\r\n"
            "12345678,,1,2,x\r\n";
        CHECK(t.loadText(csv), "table loads");
        CHECK(t.size() == 2, "two valid rows, got %zu", t.size());
        CHECK(t.skipped() == 2, "two bad rows counted, got %zu", t.skipped());
        CHECK(t.label("3f2a0c10") == "Kansas City River Gauge", "lower case address matches: %s", t.label("3f2a0c10").c_str());
        CHECK(t.label("0x3F2A0C10") == "Kansas City River Gauge", "0x prefix matches");
        CHECK(t.label("0AB00000") == "Tide, Pier 3", "quoted comma kept in the name: %s", t.label("0AB00000").c_str());
        const StationName* s = t.find("0AB00000");
        CHECK(s && s->hasPos && s->lon > 4.7 && s->lon < 4.8, "position read");
        CHECK(s && s->agency == "NOAA", "agency read");
        CHECK(t.label("00000001") == "00000001", "unknown address shown as it is");
        CHECK(t.find("00000001") == nullptr, "unknown address has no station");
    }
    // a later row for the same address wins; a bad position leaves hasPos false
    {
        StationNames t;
        CHECK(t.loadText("3F2A0C10,Old name,,,\n3F2A0C10,New name,95,10,X\n"), "loads");
        CHECK(t.size() == 1, "duplicates collapse");
        CHECK(t.label("3F2A0C10") == "New name", "the later row wins");
        const StationName* s = t.find("3F2A0C10");
        CHECK(s && !s->hasPos, "latitude 95 is rejected, no position");
    }
    // no valid row: the load fails and the previous table is kept
    {
        StationNames t;
        CHECK(t.loadText("3F2A0C10,Keep me,,,\n"), "first load");
        CHECK(!t.loadText("just words\n"), "a text with no address is not a table");
        CHECK(t.label("3F2A0C10") == "Keep me", "the old table is kept after a failed load");
    }
    // normalizeAddressHex and splitCsvLine on their own
    {
        CHECK(normalizeAddressHex("0x3f2a0c10") == "3F2A0C10", "normalize");
        CHECK(normalizeAddressHex("3F2A0C1") == "", "seven digits are not an address");
        CHECK(normalizeAddressHex("3F2A0C1G") == "", "non hex is not an address");
        const auto f = splitCsvLine("a, \"b \"\"x\"\", y\" ,c");
        CHECK(f.size() == 3 && f[0] == "a" && f[1] == "b \"x\", y" && f[2] == "c", "quoted field with escaped quotes: %zu", f.size());
    }
    return testSummary("goesdcs_names");
}
