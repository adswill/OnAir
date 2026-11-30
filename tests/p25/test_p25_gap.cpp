// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Data the P25 receivers show as hex, since its layout is not decoded: TSBK 0x1A / 0x1C / 0x1F arguments (p25_cc.cpp), non-voice link control words
// in LDU1 (p25_rx.cpp) and Phase 2 MAC messages 0x08 / 0x11 / 0x12 (p25p2_rx.cpp). Each check builds the input from its bit layout.
#include "dect2/p25/p25_cc.h"
#include "dect2/p25/p25_proto.h"
#include "dect2/p25p2/p25p2_proto.h"
#include <cstdio>
#include <string>

using namespace dect2;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fails++; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

int main() {
    // TSBK, mfid 0 (standard): the 64-bit argument field is shown as 16 hex digits with the message name
    p25::CcItem c;
    CHECK(p25::tsbkDescribe(0, 0x1F, 0x0123456789ABCDEFull, c));
    CHECK(c.kind == p25::kCcMessage && has(c.text, "call alert (opcode 0x1F)") && has(c.text, "0x0123456789ABCDEF"));
    CHECK(p25::tsbkDescribe(1, 0x1A, 0xFEDCBA9876543210ull, c));
    CHECK(c.kind == p25::kCcMessage && has(c.text, "status query (opcode 0x1A)") && has(c.text, "0xFEDCBA9876543210"));
    CHECK(p25::tsbkDescribe(0, 0x1C, 0x0000000000000001ull, c));
    CHECK(c.kind == p25::kCcMessage && has(c.text, "message update (opcode 0x1C)") && has(c.text, "0x0000000000000001"));
    CHECK(!p25::tsbkDescribe(0x90, 0x1F, 1, c));   // a manufacturer's own TSBK is not taken here

    // LDU1 link control, LCO 0x04 (not group or unit): the 56 payload bits survive the 72-bit word and parse back as raw
    p25::Lc l;
    l.lco = 0x04; l.mfid = 0; l.raw = 0x0123456789ABCDull;
    uint8_t hex[12];
    p25::lcHexbits(l, hex);
    p25::Lc back;
    CHECK(p25::lcParse(hex, back));
    CHECK(back.lco == 0x04 && back.mfid == 0 && back.raw == 0x0123456789ABCDull);
    CHECK(has(p25::lcRawText(back.lco, back.mfid, back.raw), "link control 0x04, manufacturer 0x00, payload 0x0123456789ABCD"));
    CHECK(has(p25::lcRawText(0x0F, 0, 0x00FEDCBA98765432ull), "link control 0x0F (terminator)"));
    CHECK(has(p25::lcRawText(0x0F, 0, 0x00FEDCBA98765432ull), "payload 0xFEDCBA98765432"));

    // Phase 2 MAC 0x11 with a 2-byte payload: opcode, length and payload bytes as hex
    const uint8_t pay[2] = {0xAB, 0x01};
    CHECK(has(p25p2::macRawText(0x11, pay, 2), "MAC 0x11 variable length, 2 bytes, payload 0xAB01"));
    CHECK(has(p25p2::macRawText(0x08, pay, 0), "MAC 0x08 null avoid zero bias, 0 bytes, payload 0x"));
    CHECK(has(p25p2::macRawText(0x12, pay, 1), "MAC 0x12 variable length, 1 bytes, payload 0xAB"));

    printf(fails ? "%d failures\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
