// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FIS-B payload view: text products show their text, other products (and any binary payload) show a hex view.
#include "dect2/uat/uat_fisb_view.h"
#include <cstdio>
#include <string>
#include <vector>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // A METAR payload is text: shown as it is, with the trailing line break dropped.
    const std::string metar = "METAR KSEA 011153Z 18010KT\r\n";
    const std::string t1 = uatFisbPayloadText(0, (const uint8_t*)metar.data(), metar.size());
    CHECK(t1 == "METAR KSEA 011153Z 18010KT", "metar text: [%s]", t1.c_str());

    // Winds aloft (product 413) has no parser: its octets are shown as a hex view with offsets.
    const uint8_t wa[5] = {0x01, 0xAB, 0x7F, 0x00, 0x10};
    const std::string hv = uatFisbHexView(wa, 5);
    CHECK(hv == "0000: 01 AB 7F 00 10", "hex view: [%s]", hv.c_str());
    CHECK(uatFisbPayloadText(413, wa, 5) == "0000: 01 AB 7F 00 10", "product 413 shows hex");

    // A hex view wraps after 16 octets onto a new line that starts with its offset.
    uint8_t big[17] = {0};
    big[16] = 0xFF;
    const std::string wrap = uatFisbHexView(big, 17);
    CHECK(wrap.find("\n0010: FF") != std::string::npos, "second line offset: [%s]", wrap.c_str());

    // A text product whose payload holds binary is shown as hex, not as garbage text.
    CHECK(uatFisbPayloadText(8, wa, 5) == "0000: 01 AB 7F 00 10", "binary in a text product shows hex");

    // Products with no name (3 here) are hex even when the octets are printable.
    const std::string plain = "ABC";
    CHECK(uatFisbPayloadText(3, (const uint8_t*)plain.data(), 3) == "0000: 41 42 43", "unnamed product shows hex");

    // No payload, no text.
    CHECK(uatFisbPayloadText(0, nullptr, 0).empty(), "empty payload");

    printf(fails ? "test_uat_gap: %d failed\n" : "test_uat_gap: all passed\n", fails);
    return fails ? 1 : 0;
}
