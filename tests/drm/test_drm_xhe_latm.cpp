// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The LOAS / LATM packer for the optional libxaac decoder (core/include/dect2/drm/latm_pack.h): round trips of access units of
// several lengths (the 255 escape of PayloadLengthInfo included), the bytes of the sync header written out by hand (syncword 0x2B7,
// then the element length), and refusals of a too long element, a bad syncword and truncated input. No decoder is used.
#include "dect2/drm/latm_pack.h"
#include "../common/test_util.h"
#include <cstdio>
#include <vector>

using dect2::drm::latm::packLoas;
using dect2::drm::latm::parseLoas;

int main() {
    const std::vector<uint8_t> asc = {0x2B, 0x92, 0x08, 0x00};   // any ASC bytes: the packer does not read them
    for (size_t n : {1u, 2u, 254u, 255u, 256u, 509u, 600u}) {
        std::vector<uint8_t> au(n);
        for (size_t i = 0; i < n; i++) au[i] = (uint8_t)(i * 7 + 3);
        const std::vector<uint8_t> loas = packLoas(asc, au);
        CHECK(loas.size() > 3, "packed %zu bytes: too short", n);
        std::vector<uint8_t> asc2, au2;
        CHECK(parseLoas(loas.data(), loas.size(), asc2, au2), "AU of %zu bytes: parse failed", n);
        CHECK(asc2 == asc, "AU of %zu bytes: ASC differs", n);
        CHECK(au2 == au, "AU of %zu bytes: access unit differs", n);
    }
    // Sync header by hand: 0x2B7 in 11 bits is 0x56 0xE0 at the start; the 13 bit element length follows
    {
        const std::vector<uint8_t> au = {0xAA, 0xBB};
        const std::vector<uint8_t> loas = packLoas(asc, au);
        CHECK(loas.size() >= 3 && loas[0] == 0x56, "first byte is not 0x56 (syncword 0x2B7)");
        const size_t elemLen = loas.size() >= 3 ? (((size_t)(loas[1] & 0x1F) << 8) | loas[2]) : 0;
        CHECK(elemLen == loas.size() - 3, "length field %zu, element bytes %zu", elemLen, loas.size() - 3);
        CHECK(loas.size() >= 3 && (loas[1] >> 5) == 0x7, "the low 3 syncword bits (111) are not in the top of byte 2");
    }
    // Refusals
    {
        std::vector<uint8_t> big(9000, 0x11);
        CHECK(packLoas(asc, big).empty(), "a 9000 byte access unit should not fit the 13 bit length");
        CHECK(packLoas({}, {0x01}).empty(), "an empty ASC should give nothing");
        std::vector<uint8_t> loas = packLoas(asc, {0x01, 0x02, 0x03});
        std::vector<uint8_t> a, u;
        CHECK(!loas.empty() && parseLoas(loas.data(), loas.size(), a, u), "reference parse failed");
        std::vector<uint8_t> bad = loas;
        bad[0] ^= 0x80;
        CHECK(!parseLoas(bad.data(), bad.size(), a, u), "a wrong syncword was accepted");
        CHECK(!parseLoas(loas.data(), loas.size() - 1, a, u), "a truncated element was accepted");
        CHECK(!parseLoas(loas.data(), 2, a, u), "two bytes were accepted");
    }
    return testSummary("drm_xhe_latm");
}
