// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Matter over Thread: the clear Matter message header on UDP 5540 (matter_header.h), read through the Thread layers, and the parser's edge cases.
#include "dect2/thread/thread_proto.h"
#include "dect2/thread/matter_header.h"
#include "dect2/zigbee/zigbee_proto.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static std::vector<uint8_t> dataFrame(const std::vector<uint8_t>& payload, bool secured = false) {
    zigbee::MacBuild b; b.type = zigbee::Data; b.destPan = 0xFFFF; b.destShort = 0xFFFF; b.srcShort = 0x1C00; b.secured = secured; b.payload = payload;
    return zigbee::buildMac(b);
}
static thread::Frame an(const std::vector<uint8_t>& psdu) {
    const zigbee::Frame z = zigbee::parse(psdu.data(), psdu.size());
    return thread::analyse(z, psdu.data(), psdu.size());
}
// 6LoWPAN for a UDP datagram on 5540 to 5540: IPHC with the next header compressed, the addresses elided and the hop limit
// elided (both ends from the link layer), the UDP header compressed with both ports inline and an inline checksum; then the Matter message
static std::vector<uint8_t> udp5540(const std::vector<uint8_t>& matter) {
    std::vector<uint8_t> pl = {0x7D, 0x33, 0xF0, 0x15, 0xA4, 0x15, 0xA4, 0x00, 0x00};
    pl.insert(pl.end(), matter.begin(), matter.end());
    return pl;
}

int main() {
    {   // unicast secured session: source and destination node IDs (little endian on air), counter 42, 6 payload bytes
        const std::vector<uint8_t> m = {0x05, 0x34, 0x12, 0x00, 42, 0, 0, 0,
                                        0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00,
                                        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                                        0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
        const thread::Frame t = an(dataFrame(udp5540(m)));
        CHECK(t.udp && t.dstPort == 5540 && t.service == "Matter", "udp 5540 not read as Matter (%d %d %s)", (int)t.udp, t.dstPort, t.service.c_str());
        CHECK(t.matter, "Matter header not read");
        CHECK(t.matterHdr.sessionId == 0x1234 && t.matterHdr.counter == 42, "session %u counter %u", (unsigned)t.matterHdr.sessionId, (unsigned)t.matterHdr.counter);
        CHECK(t.matterHdr.hasSource && t.matterHdr.srcNode == 0x0011223344556677ULL, "source node");
        CHECK(t.matterHdr.hasDestNode && t.matterHdr.dstNode == 0x8877665544332211ULL, "destination node");
        CHECK(t.matterHdr.secured() && t.matterHdr.payloadLen == 6, "payload %zu", t.matterHdr.payloadLen);
        CHECK(t.info.find("payload encrypted, 6 bytes") != std::string::npos, "info: %s", t.info.c_str());
    }
    {   // unsecured session (session ID 0, unicast): the payload is in the clear, so it is said, not hidden
        const std::vector<uint8_t> m = {0x00, 0x00, 0x00, 0x00, 1, 0, 0, 0, 0xDE, 0xAD};
        const thread::Frame t = an(dataFrame(udp5540(m)));
        CHECK(t.matter && !t.matterHdr.secured() && t.matterHdr.payloadLen == 2, "unsecured session not read");
        CHECK(t.info.find("payload not encrypted, 2 bytes") != std::string::npos, "unsecured info: %s", t.info.c_str());
    }
    {   // group session: destination group ID 0x1234, no node IDs
        const std::vector<uint8_t> m = {0x02, 0x05, 0x00, 0x01, 9, 0, 0, 0, 0x34, 0x12, 0xAA};
        const thread::Frame t = an(dataFrame(udp5540(m)));
        CHECK(t.matter && t.matterHdr.hasDestGroup && t.matterHdr.dstGroup == 0x1234 && t.matterHdr.sessionType == 1, "group session");
        CHECK(!t.matterHdr.hasDestNode && !t.matterHdr.hasSource && t.matterHdr.payloadLen == 1, "group session fields");
    }
    {   // the encrypted MAC layer hides the 6LoWPAN and so the Matter header: nothing is read
        const thread::Frame t = an(dataFrame(udp5540({0x00, 0x34, 0x12, 0x00, 1, 0, 0, 0, 0xAA}), true));
        CHECK(!t.matter, "a Matter header was read from an encrypted MAC frame");
    }
    {   // parser: message extensions are skipped
        const std::vector<uint8_t> m = {0x00, 0x01, 0x00, 0x20, 1, 0, 0, 0, 0x03, 0x00, 0xEE, 0xEE, 0xEE, 0x11, 0x22, 0x33, 0x44};
        thread::MatterHeader h;
        CHECK(thread::parseMatterHeader(m.data(), m.size(), h) && h.extensions && h.payloadAt == 13 && h.payloadLen == 4, "message extensions");
    }
    {   // parser: rejects a short message, another version, both destinations, a group ID on a unicast session, a bad session type,
        // and an extension longer than the message
        thread::MatterHeader h;
        const uint8_t shortMsg[7] = {0, 1, 0, 0, 1, 0, 0};
        CHECK(!thread::parseMatterHeader(shortMsg, 7, h), "short message accepted");
        const std::vector<uint8_t> ver = {0x10, 1, 0, 0, 1, 0, 0, 0, 0xAA};
        CHECK(!thread::parseMatterHeader(ver.data(), ver.size(), h), "version 1 accepted");
        const std::vector<uint8_t> both = {0x03, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        CHECK(!thread::parseMatterHeader(both.data(), both.size(), h), "node and group accepted");
        const std::vector<uint8_t> grp = {0x02, 1, 0, 0, 1, 0, 0, 0, 0x34, 0x12, 0xAA};
        CHECK(!thread::parseMatterHeader(grp.data(), grp.size(), h), "group ID on a unicast session accepted");
        const std::vector<uint8_t> type2 = {0x00, 1, 0, 0x02, 1, 0, 0, 0, 0xAA};
        CHECK(!thread::parseMatterHeader(type2.data(), type2.size(), h), "session type 2 accepted");
        const std::vector<uint8_t> mx = {0x00, 1, 0, 0x20, 1, 0, 0, 0, 0x09, 0x00, 0xAA};
        CHECK(!thread::parseMatterHeader(mx.data(), mx.size(), h), "extension longer than the message accepted");
    }
    return testSummary("thread_matter");
}
