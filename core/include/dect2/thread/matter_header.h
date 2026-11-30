// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Matter message header for Matter over Thread: the UDP payload on port 5540 starts with it (Matter core spec, section 4.4).
// The layout follows the header comment and constants of connectedhomeip's src/transport/raw/MessageHeader.cpp and Header.h
// (Apache-2.0, Copyright 2020-2021 Project CHIP Authors); the parser here is written from that layout. Little endian throughout:
//   byte 0     message flags: version (high 4 bits, must be 0) | S 0x04 (source node ID present) | DSIZ (0x01 destination node ID,
//              0x02 destination group ID; both set is invalid, a group ID needs a group session)
//   bytes 1-2  session ID
//   byte 3     security flags: P 0x80 (privacy) | C 0x40 (control message) | MX 0x20 (message extensions) | session type (low 2 bits:
//              0 unicast, 1 group)
//   bytes 4-7  message counter
//   8 bytes    source node ID (when S)
//   8 bytes    destination node ID (DSIZ 1) or 2 bytes group ID (DSIZ 2)
//   2 + N      message extensions: a 16-bit length and N bytes (when MX)
// The payload follows. On a unicast session with session ID 0 (an unsecured session) the payload is not encrypted; every other
// session's payload is encrypted and is only counted here. Nothing is decrypted.
#pragma once
#include <cstddef>
#include <cstdint>

namespace dect2 {
namespace thread {

struct MatterHeader {
    int version = -1;
    uint8_t flags = 0, secFlags = 0;
    uint16_t sessionId = 0;
    uint32_t counter = 0;
    bool hasSource = false, hasDestNode = false, hasDestGroup = false;
    uint64_t srcNode = 0, dstNode = 0;
    uint16_t dstGroup = 0;
    bool privacy = false, control = false, extensions = false;
    int sessionType = -1;                    // 0 unicast, 1 group
    size_t payloadAt = 0, payloadLen = 0;    // the payload, from the start of the Matter message
    bool secured() const { return !(sessionType == 0 && sessionId == 0); }
};

// Reads the unencrypted header of a Matter message. False when it is too short, the version is not 0, or the flags contradict each other.
inline bool parseMatterHeader(const uint8_t* p, size_t n, MatterHeader& h) {
    if (n < 8) return false;
    const uint8_t f = p[0], s = p[3];
    if ((f >> 4) != 0) return false;                                  // Matter message header version 0
    const bool node = (f & 0x01) != 0, group = (f & 0x02) != 0;
    if (node && group) return false;
    const int st = s & 0x03;
    if (st > 1 || (group && st != 1)) return false;
    h = MatterHeader{};
    h.version = 0;
    h.flags = f;
    h.secFlags = s;
    h.sessionType = st;
    h.hasSource = (f & 0x04) != 0;
    h.hasDestNode = node;
    h.hasDestGroup = group;
    h.privacy = (s & 0x80) != 0;
    h.control = (s & 0x40) != 0;
    h.extensions = (s & 0x20) != 0;
    h.sessionId = (uint16_t)(p[1] | p[2] << 8);
    h.counter = (uint32_t)p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
    auto le = [p](size_t at, size_t len) {
        uint64_t v = 0;
        for (size_t k = 0; k < len; k++) v |= (uint64_t)p[at + k] << (8 * k);
        return v;
    };
    size_t o = 8;
    if (h.hasSource) { if (n < o + 8) return false; h.srcNode = le(o, 8); o += 8; }
    if (node) { if (n < o + 8) return false; h.dstNode = le(o, 8); o += 8; }
    if (group) { if (n < o + 2) return false; h.dstGroup = (uint16_t)le(o, 2); o += 2; }
    if (h.extensions) {
        if (n < o + 2) return false;
        const size_t mx = (size_t)le(o, 2);
        o += 2;
        if (mx > n - o) return false;
        o += mx;
    }
    h.payloadAt = o;
    h.payloadLen = n - o;
    return true;
}

} // namespace thread
} // namespace dect2
