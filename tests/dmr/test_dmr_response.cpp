// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Response packet header (ETSI TS 102 361-1 clause 9.2.4 table 9.13, meanings table 8.3): hand-built octets, each field checked.
#include "dect2/dmr/dmr_response.h"
#include <cstdio>
#include <string>

using namespace dect2::dmr;
static int fails = 0;

static void check(bool ok, const char* what) {
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}

int main() {
    // ACK (class 00, type 001) with status 011: 00 001 011 = 0x0B
    ResponseHead a = responseHead(0x0B);
    check(a.cls == 0 && a.type == 1 && a.status == 3, "ACK fields");
    check(responseText(a) == "ACK, all blocks received (status 3)", "ACK text");

    // NACK (class 01, type 001 CRC failed) with status 101: 01 001 101 = 0x4D
    ResponseHead n = responseHead(0x4D);
    check(n.cls == 1 && n.type == 1 && n.status == 5, "NACK fields");
    check(responseText(n) == "NACK, packet CRC failed (status 5)", "NACK text");

    // NACK (class 01, type 110 invalid user disallowed) with status 0: 01 110 000 = 0x70
    check(responseText(responseHead(0x70)) == "NACK, invalid user disallowed (status 0)", "NACK type 6 text");

    // SACK (class 10, type 000) with status 0: 10 000 000 = 0x80
    check(responseText(responseHead(0x80)) == "SACK, selective retry (status 0)", "SACK text");

    // class 11 is not in table 8.3: the raw fields are shown. 11 111 010 = 0xFA
    ResponseHead u = responseHead(0xFA);
    check(u.cls == 3 && u.type == 7 && u.status == 2, "unlisted fields");
    check(responseText(u) == "response class 3, type 7, status 2", "unlisted text");

    // a NACK type with no entry in table 8.3 (class 01, type 111) falls back to the raw fields: 01 111 000 = 0x78
    check(responseText(responseHead(0x78)) == "response class 1, type 7, status 0", "unlisted NACK text");

    if (fails) { printf("%d response checks failed\n", fails); return 1; }
    printf("response header checks passed\n");
    return 0;
}
