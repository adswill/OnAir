// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Zigbee / Thread "Save PCAP": the classic libpcap header (link type 195, IEEE 802.15.4 with FCS) and one record per frame, byte by byte.
// The record carries the time the frame was received and the PSDU exactly as it came off the air, FCS included.
#include "dect2/zigbee/zigbee_pcap.h"
#include <cstdio>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    {   // the 24-byte file header, little endian: magic, version 2.4, zone 0, sigfigs 0, snaplen 262144, link type 195
        const wire::Bytes h = zigbee::pcapFileHeader();
        const uint8_t want[24] = {0xD4, 0xC3, 0xB2, 0xA1,  0x02, 0x00, 0x04, 0x00,  0, 0, 0, 0,  0, 0, 0, 0,  0x00, 0x00, 0x04, 0x00,  0xC3, 0x00, 0x00, 0x00};
        CHECK(h.size() == 24, "header size %zu", h.size());
        bool same = h.size() == 24;
        for (size_t i = 0; same && i < 24; i++) same = h[i] == want[i];
        CHECK(same, "header bytes differ");
    }
    {   // one record: 16-byte record header (seconds, microseconds, captured length, original length), then the PSDU with its 2-byte FCS
        const uint8_t psdu[] = {0x41, 0x88, 0x2A, 0x34, 0x12, 0xFF, 0xFF, 0x01, 0x00, 0xAB, 0xCD};   // a data frame; the last two bytes are the FCS as received
        const wire::Bytes r = zigbee::pcapFrameRecord(1700000000123456ll, psdu, sizeof psdu);
        const uint8_t want[16] = {0x00, 0xF1, 0x53, 0x65,  0x40, 0xE2, 0x01, 0x00,  11, 0, 0, 0,  11, 0, 0, 0};   // 1700000000 s, 123456 us, 11 bytes both lengths
        CHECK(r.size() == 16 + sizeof psdu, "record size %zu", r.size());
        bool hdrOk = r.size() >= 16;
        for (size_t i = 0; hdrOk && i < 16; i++) hdrOk = r[i] == want[i];
        CHECK(hdrOk, "record header bytes differ");
        bool body = r.size() == 16 + sizeof psdu;
        for (size_t i = 0; body && i < sizeof psdu; i++) body = r[16 + i] == psdu[i];
        CHECK(body, "record payload is not the PSDU as received");
    }
    printf(fails ? "zigbee pcap: %d FAILED\n" : "zigbee pcap: all passed\n", fails);
    return fails ? 1 : 0;
}
