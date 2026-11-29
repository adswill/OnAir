// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART (IEC 62591) link and network headers on the IEEE 802.15.4 O-QPSK PHY, receive only: what a sniffer shows without the keys.
//
// A WirelessHART DLPDU is the PSDU of an 802.15.4 frame whose first bytes are an 802.15.4 header of fixed shape:
//   0x41, address specifier (0x88 short / short, 0xC8, 0x8C, 0xCC with 8-byte EUI-64 destination and / or source), sequence number (the low byte of the
//   absolute slot number, ASN), network ID (2 bytes, little endian), destination address, source address (2-byte nickname or 8-byte EUI-64),
//   DLPDU specifier (1 byte), the DLL payload, a 4-byte keyed MIC, the 2-byte FCS.
// DLPDU specifier: bits 7-6 reserved (0), bits 5-4 packet priority (3 command, 2 process data, 1 normal, 0 alarm), bit 3 network key use (0: the
// join key, so the device is not yet part of the network), bits 2-0 packet type (0 ACK, 1 Advertise, 2 Keep-Alive, 3 Disconnect, 7 Data).
// Advertise payload: ASN (5 bytes), join control (1 byte), channel map (2 bytes, bit k = channel 11 + k).
// Data payload (the network layer PDU): control (1 byte: bit 7 destination is an EUI-64, bit 6 source is an EUI-64, bit 5 proxy route, bit 4 source
// route), TTL, ASN snippet (2 bytes), graph ID (2 bytes), destination, source, optional proxy nickname (2) and source route (count byte, then
// 2-byte nicknames); the rest (security control, session counter, the encrypted transport / application payload) is not read.
// Only what is published in the open literature is decoded; the bit assignments of the network control byte and the order of the advertise fields
// are the ones of the public descriptions, and the decoder refuses (returns false) when a frame does not fit them, so a Zigbee frame is not read as
// WirelessHART. ISA100.11a is not decoded (its header layout is not in the open literature this mode was built from); its frames are 802.15.4 frames
// that this analyser leaves alone (docs/whart.md). Nothing is decrypted and no key is used.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace whart {

enum PduType { Ack = 0, Advertise = 1, KeepAlive = 2, Disconnect = 3, Data = 7 };
enum Priority { Alarm = 0, Normal = 1, ProcessData = 2, Command = 3 };

struct Dlpdu {
    bool ok = false;                       // a WirelessHART DLPDU
    uint16_t networkId = 0;
    int seq = 0;                           // the low byte of the ASN when sent
    bool destLong = false, srcLong = false;
    uint16_t destShort = 0, srcShort = 0;  // nicknames
    uint64_t destExt = 0, srcExt = 0;      // EUI-64 as the usual number (the air carries it little endian)
    int specifier = 0, priority = 0, type = -1;
    bool networkKey = false;               // bit 3: sent under the network key (the device has joined), not the join key
    size_t payloadAt = 0, payloadLen = 0;  // within the PSDU, MIC and FCS excluded
    uint32_t mic = 0;
    bool broadcast = false;                // destination 0xFFFF
    // Advertise
    uint64_t asn = 0;                      // 5 bytes
    int joinControl = -1;
    uint16_t channelMap = 0;
    int mapChannels = 0;                   // channels in the map
    // Data: the network layer header
    bool npdu = false;
    int netControl = 0, ttl = 0, graphId = 0;
    uint16_t asnSnippet = 0;
    bool netDestLong = false, netSrcLong = false;
    uint16_t netDestShort = 0, netSrcShort = 0;
    uint64_t netDestExt = 0, netSrcExt = 0;
    bool proxyRoute = false, sourceRoute = false;
    uint16_t proxy = 0;
    std::vector<uint16_t> route;           // the source route as carried
    std::string info;                      // one line: what the frame is
};

// Reads a PSDU (FCS included, already checked by the receiver). False when it is not a WirelessHART DLPDU (d.ok stays false).
bool analyse(const uint8_t* psdu, size_t n, Dlpdu& d);

const char* typeName(int t);
const char* priorityName(int p);
std::string eui64Text(uint64_t v);         // "00:1B:1E:..."
std::string nicknameText(uint16_t v);      // "0xF980"
// Receive side names: source / destination text of the DLPDU
std::string srcText(const Dlpdu& d);
std::string dstText(const Dlpdu& d);

// Frame builder for the test signal and the tests (FCS added)
struct DlBuild {
    uint16_t networkId = 0x1A62;
    uint8_t seq = 0;
    bool destLong = false, srcLong = false;
    uint16_t destShort = 0xFFFF, srcShort = 0;
    uint64_t destExt = 0, srcExt = 0;
    int type = Data, priority = Normal;
    bool networkKey = true;
    std::vector<uint8_t> payload;          // the DLL payload (without MIC)
    uint32_t mic = 0x5A5A1234;
};
std::vector<uint8_t> build(const DlBuild& b);
std::vector<uint8_t> buildAdvertise(uint64_t asn, int joinControl, uint16_t channelMap);
struct NpduBuild {
    int ttl = 32, graphId = 0x0101;
    uint16_t asnSnippet = 0;
    bool destLong = false, srcLong = false;
    uint16_t destShort = 0, srcShort = 0;
    uint64_t destExt = 0, srcExt = 0;
    bool proxy = false; uint16_t proxyNick = 0;
    std::vector<uint16_t> route; bool sourceRoute = false;
    std::vector<uint8_t> secured;          // what follows the header: security control, counter, ciphertext
};
std::vector<uint8_t> buildNpdu(const NpduBuild& b);

} // namespace whart
} // namespace dect2
