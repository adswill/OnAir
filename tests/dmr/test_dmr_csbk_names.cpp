// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CSBK opcode names (rust/onair_dmr lc.rs csbk_name, reached through dect2::dmr::csbkName). Opcode values are the 6-bit CSBKO codes of
// ETSI TS 102 361-2 Table B.2 (CSBKO list) and ETSI TS 102 361-4 Table B.1 (CSBK/MBC/UDT opcode list), cross-checked against the binary forms.
#include "dect2/dmr/dmr_proto.h"
#include <cstdio>
#include <cstring>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    struct Case { int op; const char* name; };
    // TS 102 361-2 Table B.2
    const Case spec2[] = {
        {0x04, "unit to unit voice request"},   // 0001002
        {0x05, "unit to unit answer"},          // 0001012
        {0x07, "channel timing"},               // 0001112 CT_CSBK
        {0x26, "negative acknowledge"},         // 1001102 NACK_Rsp
        {0x38, "BS outbound activation"},       // 1110002 BS_Dwn_Act
        {0x3D, "preamble"},                     // 1111012 Pre_CSBK
    };
    // TS 102 361-4 Table B.1 (decimal opcode, 6-bit binary in comment)
    const Case spec4[] = {
        {25, "aloha (C_ALOHA)"},                        // 01 10012
        {26, "UDT outbound header"},                    // 01 10102 C_UDTHD
        {27, "UDT inbound header"},                     // 01 10112 C_UDTHU
        {28, "ahoy (C_AHOY / P_AHOY)"},                 // 01 11002
        {30, "ackvitation"},                            // 01 11102 C_ACKVIT
        {31, "random access service request"},          // 01 11112 C_RAND
        {32, "acknowledge outbound TSCC"},              // 10 00002 C_ACKD
        {33, "acknowledge inbound TSCC"},               // 10 00012 C_ACKU
        {34, "acknowledge outbound payload"},           // 10 00102 P_ACKD
        {35, "acknowledge inbound payload"},            // 10 00112 P_ACKU
        {36, "DGNA UDT outbound header"},               // 10 01002 C_DGNAHD
        {37, "DGNA UDT inbound header"},                // 10 01012 C_DGNAHU
        {40, "announcement / broadcast"},               // 10 10002 C_BCAST
        {42, "maintenance"},                            // 10 10102 P_MAINT
        {46, "clear"},                                  // 10 11102 P_CLEAR
        {47, "protect"},                                // 10 11112 P_PROTECT
        {48, "private voice channel grant"},            // 11 00002 PV_GRANT
        {49, "talkgroup voice channel grant"},          // 11 00012 TV_GRANT
        {50, "private broadcast voice channel grant"},  // 11 00102 BTV_GRANT
        {51, "private data channel grant (single item)"},  // 11 00112 PD_GRANT
        {52, "talkgroup data channel grant (single item)"}, // 11 01002 TD_GRANT
        {53, "duplex private voice channel grant"},     // 11 01012 PV_GRANT_DX
        {54, "duplex private data channel grant"},      // 11 01102 PD_GRANT_DX
        {55, "private data channel grant (multi-item)"},  // 11 01112 PD_GRANT_MI
        {57, "move"},                                   // 11 10012 C_MOVE
    };

    for (const Case& c : spec2) CHECK(std::strcmp(dect2::dmr::csbkName(c.op, 0), c.name) == 0);
    for (const Case& c : spec4) {
        const char* got = dect2::dmr::csbkName(c.op, 0);
        if (std::strcmp(got, c.name) != 0) printf("op %d: got \"%s\" want \"%s\"\n", c.op, got, c.name);
        CHECK(std::strcmp(got, c.name) == 0);
    }

    // Opcodes with no entry in either table keep the generic name, and a non-zero FID is manufacturer-specific
    CHECK(std::strcmp(dect2::dmr::csbkName(0x3F, 0), "CSBK") == 0);
    CHECK(std::strcmp(dect2::dmr::csbkName(29, 0), "CSBK") == 0);
    CHECK(std::strcmp(dect2::dmr::csbkName(0x30, 1), "manufacturer CSBK") == 0);

    if (fails) { printf("test_dmr_csbk_names: %d failure(s)\n", fails); return 1; }
    printf("test_dmr_csbk_names: all checks passed\n");
    return 0;
}
