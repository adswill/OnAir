// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The airband blacklist (587): a carrier on the list is never opened by the scanner, within one channel's width; the list is saved as one
// line and damaged or out of band entries are skipped on load.
#include "dect2/airband/airband_blacklist.h"
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    const std::vector<double> list = {121.170e6, 119016666.7};
    CHECK(airbandBlocked(121.170e6, list), "the carrier itself is blocked");
    CHECK(airbandBlocked(121.1705e6, list), "within one channel's width is blocked");
    CHECK(!airbandBlocked(121.125e6, list), "the neighbour 45 kHz away is not blocked");
    CHECK(airbandBlocked(119016666.7 + 300, list), "an 8.33 kHz channel is matched within 600 Hz");
    CHECK(!airbandBlocked(121.170e6, {}), "an empty list blocks nothing");

    const std::string line = airbandBlacklistEncode(list);
    CHECK(line == "b1:121170000.0,119016666.7", "the saved line: %s", line.c_str());
    const auto back = airbandBlacklistDecode(line);
    CHECK(back.size() == 2 && std::abs(back[0] - 121.170e6) < 0.5 && std::abs(back[1] - 119016666.7) < 0.5, "round trip");

    const auto bad = airbandBlacklistDecode("b1:121170000.0,abc,999000000.0,118000000.0,121170200.0,");
    CHECK(bad.size() == 2 && std::abs(bad[0] - 121.170e6) < 0.5 && std::abs(bad[1] - 118e6) < 0.5,
          "damaged, out of band and repeated entries skipped, the rest kept (%zu)", bad.size());
    CHECK(airbandBlacklistDecode("").empty(), "no line, no entries");
    CHECK(airbandBlacklistDecode("v3:121170000.0").empty(), "another format is not read");
    return testSummary("airband_blacklist");
}
