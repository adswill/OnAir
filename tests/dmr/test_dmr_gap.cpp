// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hex view of DMR payloads without a decoded layout (PI header, MBC header, USBD, binary data packets): the text against
// hand-built bytes, including the truncation rule and the empty case.
#include "dect2/dmr/dmr_raw.h"
#include <cstdarg>
#include <cstdio>
#include <string>
using namespace dect2;
static int fails = 0;
static void fail(const char* fmt, ...) {   // one printf with a constant format, as Codacy wants
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::printf("FAIL: %s\n", b);
    fails++;
}
#define CHECK(c, ...) do { if (!(c)) fail(__VA_ARGS__); } while (0)

int main() {
    const uint8_t three[3] = {0x00, 0x0A, 0xFF};
    CHECK(dmr::rawHex(three, 3) == "00 0A FF", "three bytes shown in full, upper-case hex");
    CHECK(dmr::rawHex(three, 2, 2) == "00 0A ...", "more bytes than maxBytes: truncated with ...");
    CHECK(dmr::rawHex(three, 0) == "", "no bytes: empty text");
    CHECK(dmr::rawHex(three, 3, 3) == "00 0A FF", "exactly maxBytes: no ellipsis");

    // a hand-built 80-bit information block, as the PI header / MBC header / USBD views show it (10 bytes)
    uint8_t block[10];
    for (int i = 0; i < 10; ++i) block[i] = (uint8_t)(0x10 + i * 0x11);
    CHECK(dmr::rawHex(block, 10) == "10 21 32 43 54 65 76 87 98 A9", "PI-sized block is shown as 10 hex bytes");

    // a data packet body of 40 bytes: the first 32 are shown, then ...
    uint8_t body[40];
    for (int i = 0; i < 40; ++i) body[i] = (uint8_t)i;
    const std::string s = dmr::rawHex(body, 40, 32);
    CHECK(s.size() > 3 && s.compare(s.size() - 4, 4, " ...") == 0, "data packet longer than 32 bytes ends in ...");
    CHECK(s.rfind("1F", s.size() - 4) != std::string::npos, "data packet view ends with byte 31 (1F) before the ellipsis");

    if (fails == 0) std::printf("test_dmr_gap: all checks passed\n");
    return fails ? 1 : 0;
}
