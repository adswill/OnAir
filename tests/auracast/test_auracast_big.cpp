// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// BIS access addresses (Core spec vol 6 part C 5, Table 5.1) and channel selection algorithm #2 with subevents (part C 3, Tables 3.1 and 3.2).
#include "dect2/auracast/auracast_big.h"
#include <cstdio>
using namespace dect2;
using namespace dect2::auracast;
#include "../common/test_util.h"

int main() {
    static const uint32_t kBis[31] = {
        0x85E32493, 0x79D52493, 0x86752493, 0x7A572493, 0x85F12493, 0x79D32493, 0x86732493, 0x7B652493, 0x85C72493, 0x78E12493, 0x86412493,
        0x7B632493, 0x85D52493, 0x78F72493, 0x86572493, 0x7B712493, 0x85D32493, 0x78C52493, 0x87652493, 0x7B472493, 0x84E12493, 0x78C32493,
        0x87632493, 0x7B552493, 0x84F72493, 0x78D12493, 0x87712493, 0x7B532493, 0x84C52493, 0x79E72493, 0x87472493};
    for (int n = 1; n <= 31; n++) CHECK(bisAccessAddress(0x78E52493, n) == kBis[n - 1], "BIS %d access address %08X", n, bisAccessAddress(0x78E52493, n));
    CHECK(bisAccessAddress(0x78E52493, 0) == 0x7A412493, "control link access address");
    CHECK(channelIdentifier(0x8E89BED6) == 0x305F, "channelIdentifier");

    const uint16_t id = 0x305F;
    const uint64_t all = (1ull << 37) - 1;
    const uint16_t pe1[4] = {56857, 1685, 38301, 27475};
    const int s1[4][4] = {{25, 1, 16, 36}, {20, 36, 12, 34}, {6, 18, 32, 21}, {21, 4, 22, 8}};
    for (int c = 0; c < 4; c++) {
        std::vector<int> o;
        CHECK(csa2PrnE(id, (uint16_t)c) == pe1[c], "prn_e counter %d", c);
        CHECK(csa2Subevents(id, all, (uint16_t)c, 4, o) && o.size() == 4, "37 channels counter %d", c);
        for (int k = 0; k < 4 && (int)o.size() == 4; k++) CHECK(o[(size_t)k] == s1[c][k], "37 channels counter %d subevent %d: %d", c, k + 1, o[(size_t)k]);
    }
    const uint64_t m2 = 0b11110ull << 32 | 0b00000000ull << 24 | 0b11100000ull << 16 | 0b00000110ull << 8 | 0;
    const uint16_t pe2[3] = {10975, 5490, 46970};
    const int s2[3][4] = {{23, 35, 21, 36}, {9, 22, 36, 33}, {34, 9, 33, 10}};
    for (int c = 0; c < 3; c++) {
        std::vector<int> o;
        CHECK(csa2PrnE(id, (uint16_t)(6 + c)) == pe2[c], "9 channels prn_e counter %d", 6 + c);
        CHECK(csa2Subevents(id, m2, (uint16_t)(6 + c), 4, o) && o.size() == 4, "9 channels counter %d", 6 + c);
        for (int k = 0; k < 4 && (int)o.size() == 4; k++) CHECK(o[(size_t)k] == s2[c][k], "9 channels counter %d subevent %d: %d", 6 + c, k + 1, o[(size_t)k]);
    }
    { std::vector<int> o; CHECK(!csa2Subevents(id, 0, 0, 2, o), "empty map refused"); }
    return testSummary("auracast_big");
}
