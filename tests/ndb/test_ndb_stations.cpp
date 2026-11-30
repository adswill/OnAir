// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NDB station list: CSV parsing (header, comments, CRLF, quoted names, bad rows) and the match of heard beacons by ident and frequency. Text only, no radio.
#include "dect2/ndb/ndb_stations.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    // a header, a comment, a blank line, a CRLF line with a quoted name holding a comma, a quoted name with an escaped quote, a lower-case ident, no name
    {
        const std::string csv =
            "ident,freq_khz,lat,lon,name\r\n"
            "# a comment\n"
            "\n"
            "ndb,400,54.5,10.25,\"Kiel, north\"\r\n"
            "KLP,1020.5,55.0,11.0,\"the \"\"old\"\" beacon\"\n"
            "vil,215,-33.9,18.6\n";
        size_t bad = 99;
        const std::vector<NdbStation> s = parseNdbStations(csv, &bad);
        CHECK(s.size() == 3, "stations %zu, want 3", s.size());
        CHECK(bad == 0, "skipped %zu, want 0", bad);
        if (s.size() == 3) {
            CHECK(s[0].ident == "NDB" && std::fabs(s[0].freqKhz - 400) < 1e-9, "first station %s %.3f", s[0].ident.c_str(), s[0].freqKhz);
            CHECK(std::fabs(s[0].lat - 54.5) < 1e-9 && std::fabs(s[0].lon - 10.25) < 1e-9, "first position");
            CHECK(s[0].name == "Kiel, north", "name '%s'", s[0].name.c_str());
            CHECK(s[1].name == "the \"old\" beacon", "escaped name '%s'", s[1].name.c_str());
            CHECK(s[2].ident == "VIL" && std::fabs(s[2].freqKhz - 215) < 1e-9, "lower-case ident became %s", s[2].ident.c_str());
            CHECK(s[2].name.empty(), "missing name is empty");
        }
    }

    // no header: the first line is a station
    {
        const std::vector<NdbStation> s = parseNdbStations("NDB,400,54.5,10.25\n", nullptr);
        CHECK(s.size() == 1 && s[0].ident == "NDB", "headerless first line kept (%zu)", s.size());
    }

    // lines that do not read are dropped and counted
    {
        const std::string csv =
            "ident,freq_khz,lat,lon,name\n"
            "ABC,abc,1,2,x\n"       // frequency is not a number
            "ABC,300,95,2,x\n"      // latitude out of range
            ",300,1,2,x\n"          // no ident
            "AB-C,300,1,2,x\n"      // ident not alphanumeric
            "XYZ,0,1,2,x\n"         // zero frequency
            "OK,300,1,2\n";         // good
        size_t bad = 0;
        const std::vector<NdbStation> s = parseNdbStations(csv, &bad);
        CHECK(s.size() == 1 && s[0].ident == "OK", "kept %zu stations", s.size());
        CHECK(bad == 5, "skipped %zu, want 5", bad);
        CHECK(parseNdbStations("", nullptr).empty(), "empty text gives no stations");
    }

    // a heard beacon matches by ident (any case) and a frequency within 1 kHz
    {
        const std::vector<NdbStation> st = parseNdbStations("NDB,400,1,1\nKLP,1020,2,2\nVIL,215,3,3\n", nullptr);
        const std::vector<NdbHeard> h = {{"ndb", 400.4}, {"KLP", 1022.0}, {"VIL", 215.0}, {"ABC", 2.0}};
        const std::vector<bool> hit = matchNdbHeard(st, h);
        CHECK(hit.size() == 3, "flags %zu, want 3", hit.size());
        if (hit.size() == 3) {
            CHECK(hit[0], "NDB heard within 1 kHz, lower-case ident, matches");
            CHECK(!hit[1], "KLP heard 2 kHz off does not match");
            CHECK(hit[2], "VIL exact frequency matches");
        }
        const std::vector<bool> none = matchNdbHeard(st, {});
        CHECK(none.size() == 3 && !none[0] && !none[1] && !none[2], "nothing heard, nothing matches");
        const std::vector<bool> wrongIdent = matchNdbHeard(st, {{"KLP", 400.0}});
        CHECK(!wrongIdent[0], "same frequency, other ident does not match");
    }

    return testSummary("ndb_stations");
}
