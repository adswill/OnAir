// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Custom ENR for the noise figure meter: ENR interpolated from a frequency table, the Y-factor NF formula with known values, and the saved-by-name text.
#include "dect2/x40/enr_table.h"
#include <cmath>
#include <cstdio>
using namespace dect2::x40;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // ENR: one value holds at every frequency; a table is linear in dB between its points and flat outside
    const std::vector<EnrPoint> one = {{0, 15.0}};
    CHECK(std::fabs(enrAt(one, 1e6) - 15.0) < 1e-12, "single value at 1 THz: %g", enrAt(one, 1e6));
    CHECK(std::fabs(enrAt(one, 0) - 15.0) < 1e-12, "single value at 0 MHz");
    const std::vector<EnrPoint> tab = {{433, 6.0}, {144, 5.0}};   // out of order on purpose
    CHECK(std::fabs(enrAt(tab, 288.5) - 5.5) < 1e-9, "midpoint of 144 and 433 MHz: %g", enrAt(tab, 288.5));
    CHECK(std::fabs(enrAt(tab, 144) - 5.0) < 1e-12, "at 144 MHz");
    CHECK(std::fabs(enrAt(tab, 433) - 6.0) < 1e-12, "at 433 MHz");
    CHECK(std::fabs(enrAt(tab, 100) - 5.0) < 1e-12, "below the table: flat at %g", enrAt(tab, 100));
    CHECK(std::fabs(enrAt(tab, 1000) - 6.0) < 1e-12, "above the table: flat at %g", enrAt(tab, 1000));
    CHECK(std::fabs(enrAt(tab, 200) - (5.0 + 1.0 * 56.0 / 289.0)) < 1e-9, "a quarter-way point: %g", enrAt(tab, 200));
    CHECK(std::isnan(enrAt({}, 144)), "empty table is NaN");

    // NF = ENR - 10 log10(Y - 1), Y linear: known values
    CHECK(std::fabs(nfFromY(15.0, 10.0) - (15.0 - 10.0 * std::log10(9.0))) < 1e-9, "ENR 15, Y 10: NF %g (want 5.4576)", nfFromY(15.0, 10.0));
    CHECK(std::fabs(nfFromY(15.0, 10.0) - 5.4576) < 1e-3, "ENR 15, Y 10 literal");
    const double y3 = std::pow(10.0, 1.2) + 1.0;   // a receiver with NF 3 dB under a 15 dB ENR source: Y - 1 = 10^((15 - 3) / 10)
    CHECK(std::fabs(nfFromY(15.0, y3) - 3.0) < 1e-9, "NF 3 dB recovered: %g", nfFromY(15.0, y3));
    CHECK(std::isnan(nfFromY(15.0, 1.0)), "Y = 1 (no step) gives no NF");
    CHECK(std::isnan(nfFromY(15.0, 0.5)), "Y below 1 gives no NF");

    // known Y in dB and the interpolated ENR give the NF: ENR 5.5 dB at 288.5 MHz, Y 3 dB
    { const double y = std::pow(10.0, 0.3); const double want = 5.5 - 10.0 * std::log10(y - 1.0);
      CHECK(std::fabs(nfFromY(enrAt(tab, 288.5), y) - want) < 1e-9, "interpolated ENR into NF: %g want %g", nfFromY(enrAt(tab, 288.5), y), want); }

    // text: parse and format round trip, bad lines skipped, names cleaned
    const std::string text = "Lab|144:5, 433:6\nHot 15|15\nno bar here\n|3\nbad|x:y\n";
    const std::vector<NamedEnr> got = parseNamedEnr(text);
    CHECK(got.size() == 2, "two valid sources, got %zu", got.size());
    if (got.size() == 2) {
        CHECK(got[0].name == "Lab" && got[0].points.size() == 2 && std::fabs(got[0].points[1].mhz - 433) < 1e-9 && std::fabs(got[0].points[1].enrDb - 6) < 1e-9, "Lab table");
        CHECK(got[1].name == "Hot 15" && got[1].points.size() == 1 && got[1].points[0].mhz == 0 && std::fabs(got[1].points[0].enrDb - 15) < 1e-9, "single value at 0 MHz");
        const std::vector<NamedEnr> again = parseNamedEnr(formatNamedEnr(got));
        CHECK(again.size() == 2 && again[0].name == "Lab" && again[0].points.size() == 2 && again[1].points.size() == 1 && std::fabs(again[1].points[0].enrDb - 15) < 1e-9, "round trip");
    }
    CHECK(cleanEnrName("  a|b\nc  ") == "a b c", "name cleaned: '%s'", cleanEnrName("  a|b\nc  ").c_str());
    CHECK(parseEnrPoints("").empty() && parseEnrPoints("nan").empty() && parseEnrPoints("144:nan").empty(), "bad points are empty");
    CHECK(parseEnrPoints(" 15 ").size() == 1, "one value with blanks");
    CHECK(parseEnrPoints("144:5.2, 433:5.4").size() == 2, "two pairs");

    printf(fails ? "x40 nfenr: %d FAILED\n" : "x40 nfenr: ok\n", fails);
    return fails ? 1 : 0;
}
