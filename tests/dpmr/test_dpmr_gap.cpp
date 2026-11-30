// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// dPMR data shown in the UI: the data block payload bytes as sent (non-printable included), and the CCH 2-bit version field.
#include "dect2/common/payload_hex.h"
#include "dect2/dpmr/dpmr_proto.h"
#include <cstdio>
#include <string>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    // a data block with a payload byte 0x9C in the middle (dataBits takes the text as bytes)
    uint8_t info[192];
    std::string text21 = "HELLO";
    text21 += (char)0x9C;
    text21 += "WORLD";
    text21.resize(21, '\0');
    dpmr::dataBits(3, text21, info);
    int blk = -1; std::string txt;
    CHECK(dpmr::dataParse(info, blk, txt) && blk == 3, "data block parses (block %d)", blk);
    CHECK(txt.find("HELLO.WORLD") == 0, "text shows the byte as a dot (%s)", txt.c_str());
    uint8_t raw[21];
    dpmr::dataBytes(info, raw);
    CHECK(raw[5] == 0x9C && raw[0] == 'H' && raw[10] == 'D', "raw bytes keep 0x9C (%02X)", (unsigned)raw[5]);
    CHECK(payloadBinary(raw[5]) && !payloadBinary(raw[0]), "0x9C is binary, H is not");
    // CCH version field (2 bits) comes back as sent
    dpmr::Cch c; c.frame = 1; c.idPart = 0x123; c.commMode = dpmr::kVoice; c.version = 2; c.callType = dpmr::kGroup; c.slowData = 0x2A5A5;
    uint8_t ci[48];
    dpmr::cchBits(c, ci);
    dpmr::Cch d;
    CHECK(dpmr::cchParse(ci, d), "CCH parses");
    CHECK(d.version == 2, "CCH version 2 kept (got %d)", d.version);
    return testSummary("dpmr gap");
}
