// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MBC header and USBD fields (dmr_mbc.h): hand-built ten-octet blocks, bit positions from ETSI TS 102 361-1 figure 7.11,
// table 9.9, table 9.43, table 9.25, figure 8.21 and table 9.55.
#include "dect2/dmr/dmr_mbc.h"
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
    // MBC header: octet 0 = LB(1) PF(1) CSBKO(6) = 0 0 110001 = 0x31; octet 1 = FID 0x06; octets 2-9 = data 01..08
    uint8_t hdr[10] = {0x31, 0x06, 1, 2, 3, 4, 5, 6, 7, 8};
    const dmr::MbcHeader h = dmr::mbcHeaderDecode(hdr);
    CHECK(h.lastBlock == 0, "header bit 7 clear: LB 0 (MBC header or continuation)");
    CHECK(h.protectFlag == 0, "header bit 6 clear: PF 0");
    CHECK(h.opcode == 0x31, "CSBKO is the low six bits of octet 0 (0x31)");
    CHECK(h.fid == 0x06, "FID is octet 1 (0x06)");
    CHECK(dmr::mbcHeaderText(hdr) == "MBC header opcode 0x31, FID 0x06, LB 0, PF 0, data 01 02 03 04 05 06 07 08",
          "MBC header text: opcode, FID, LB, PF, then the eight data octets as hex");

    // LB and PF set: octet 0 = 1 1 000101 = 0xC5
    uint8_t flags[10] = {0xC5, 0x00};
    const dmr::MbcHeader f = dmr::mbcHeaderDecode(flags);
    CHECK(f.lastBlock == 1 && f.protectFlag == 1 && f.opcode == 0x05 && f.fid == 0,
          "bits 7 and 6 set: LB 1, PF 1, CSBKO 0x05, FID 0");

    // USBD: service type = upper nibble of octet 0 (table 9.55); the other octets stay as hex
    uint8_t usbd[10];
    for (int i = 0; i < 10; ++i) usbd[i] = (uint8_t)(i * 0x11);
    CHECK(dmr::usbdServiceType(usbd) == 0, "0x00 upper nibble: service type 0");
    CHECK(dmr::usbdServiceName(0) == "LIP", "service type 0000 is LIP");
    CHECK(dmr::usbdText(usbd) == "USBD LIP, raw 00 11 22 33 44 55 66 77 88 99", "LIP block: name, then the ten octets as hex");

    uint8_t manuf[10] = {0x81};
    CHECK(dmr::usbdServiceType(manuf) == 8, "0x81 upper nibble: service type 8");
    CHECK(dmr::usbdServiceName(8) == "manufacturer service 1", "service type 1000 is manufacturer specific service 1");
    CHECK(dmr::usbdServiceName(15) == "manufacturer service 8", "service type 1111 is manufacturer specific service 8");
    CHECK(dmr::usbdServiceName(5) == "reserved", "service type 0101 is reserved");
    CHECK(dmr::usbdText(manuf) == "USBD manufacturer service 1, raw 81 00 00 00 00 00 00 00 00 00",
          "manufacturer block names service 1 and shows octet 0 first");

    if (fails == 0) std::printf("test_dmr_mbc: all checks passed\n");
    return fails ? 1 : 0;
}
