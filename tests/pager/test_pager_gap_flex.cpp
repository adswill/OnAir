// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FLEX gaps: a short instruction and a binary page are shown as hex (21-bit words), and the FIW place (cycle, frame, phase) of a page is kept.
// Hand-built frame: the layout follows test_pager_proto.cpp (BIW voff 5, short addresses at 1 and 2, vector words 5 and 6).
#include "dect2/pager/pager_proto.h"
#include "dect2/pager/pager_tel.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
using namespace dect2::pager;
#include "../common/test_util.h"

static void hexViewTest() {
    uint32_t f[kFlexPhaseWords] = {};
    f[0] = flexWithCheck(5u << 10);                       // BIW: address words from index 1, vector words from index 5
    f[1] = 0x8000 + 1234567;                              // short address: an instruction
    f[2] = 0x8000 + 77;                                   // short address: a binary page
    f[5] = flexWithCheck((1u << 4) | (7u << 7) | (2u << 14));   // vector type 1 (short instruction): words 7 and 8
    f[6] = flexWithCheck((6u << 4) | (9u << 7) | (3u << 14));   // vector type 6 (binary): words 9 to 11
    f[7] = 0x12345;
    f[8] = 0xABCDE;
    f[9] = 0x1F0000;
    f[10] = 0x000001;
    f[11] = 0x0FF0F0;
    std::vector<uint8_t> bits(2816);
    for (int blk = 0; blk < 11; blk++)
        for (int w = 0; w < 8; w++) {
            const uint32_t W = encodeWord(rev21(f[blk * 8 + w]));
            for (int j = 0; j < 32; j++) bits[(size_t)(blk * 256 + j * 8 + w)] = (uint8_t)((W >> (31 - j)) & 1);
        }
    std::vector<PagerMessage> out;
    FlexPhaseStat st;
    flexDecodePhase(bits.data(), out, st);
    bool instr = false, bin = false;
    for (const PagerMessage& m : out) {
        if (m.address == 1234567) {
            instr = m.type == kPagerBinary && m.text == "short instruction, hex: 012345 0ABCDE" && !m.damaged;
            CHECK(instr, "instruction page '%s' type %d damaged %d", m.text.c_str(), m.type, (int)m.damaged);
        } else if (m.address == 77) {
            bin = m.type == kPagerBinary && m.text == "binary, hex: 1F0000 000001 0FF0F0" && !m.damaged;
            CHECK(bin, "binary page '%s' type %d damaged %d", m.text.c_str(), m.type, (int)m.damaged);
        } else CHECK(false, "unexpected capcode %u", m.address);
    }
    CHECK(instr && bin, "hex view: %zu pages", out.size());
    printf("  FLEX hex view: %zu pages\n", out.size());
}

static void whereTest() {
    PagerMessage m;
    m.flex = true;
    m.flexCycle = 9; m.flexFrame = 77; m.flexPhase = 1;
    CHECK(flexWhereText(m) == "cycle 9, frame 77, phase 2", "where '%s'", flexWhereText(m).c_str());
    m.flexPhase = -1;
    CHECK(flexWhereText(m) == "cycle 9, frame 77", "where without phase '%s'", flexWhereText(m).c_str());
    PagerMessage none;
    none.flex = true;
    CHECK(flexWhereText(none).empty(), "no FIW kept: empty");
    PagerMessage p;
    p.flex = false; p.flexCycle = 1;
    CHECK(flexWhereText(p).empty(), "POCSAG page: empty");
}

int main() {
    hexViewTest();
    whereTest();
    printf("%s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
