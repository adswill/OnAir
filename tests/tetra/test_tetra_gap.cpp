// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TETRA clear SDS payloads that are not text or a location: the raw bits are shown as hex with the protocol identifier and the bit count.
// Frames are built bit by bit here: D-SDS-DATA (table 14.13: PDU type 15, calling party type 1 with a 24-bit ISSI, short data type 3, the 11-bit
// length, then the SDS-TL protocol identifier and the user data).
#include "dect2/tetra/tetra_pdu.h"
#include "dect2/tetra/tetra_sds.h"
#include <cstdio>
#include <string>
using namespace dect2::tetra;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void put(Bits& b, uint64_t v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((v >> i) & 1); }
// a D-SDS-DATA type 3 frame with `pid` and `nbits` user data bits taken from the low bits of `data`
static Bits sdsType3(int issi, int pid, uint64_t data, int nbits) {
    Bits b;
    put(b, 15, 5); put(b, 1, 2); put(b, (uint64_t)issi, 24); put(b, 3, 2);
    put(b, (uint64_t)(8 + nbits), 11); put(b, (uint64_t)pid, 8);
    put(b, data, nbits);
    return b;
}

int main() {
    SdsMsg m;
    // user data 0xDE 0xAD under an unknown PID 0x05: hex, no dots
    CHECK(parseSdsData(sdsType3(4321, 0x05, 0xDEAD, 16), m) && m.valid);
    CHECK(m.callingIssi == 4321 && m.pid == 0x05 && m.kind == "status / data");
    CHECK(m.text == "PID 0x05, 16 bits: DE AD");
    // 12 user data bits 1010 1011 1100 (0xABC): the last byte is padded with zero bits
    CHECK(parseSdsData(sdsType3(4321, 0x05, 0xABC, 12), m) && m.text == "PID 0x05, 12 bits: AB C0");
    // a PID 0x0A payload too short for a LIP PDU (type bits 11 are reserved): hex
    CHECK(parseSdsData(sdsType3(4321, 0x0A, 0xC4, 8), m) && m.pid == 0x0A && m.text == "PID 0x0A, 8 bits: C4");
    // simple text (PID 0x02, ISO 8859-1 coding byte 1) is still read as text
    Bits txt = sdsType3(4321, 0x02, 0x01414243, 32);
    CHECK(parseSdsData(txt, m) && m.kind == "text" && m.text == "ABC");
    printf(fails ? "%d failures\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
