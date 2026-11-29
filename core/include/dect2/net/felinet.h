// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FELiNET upload (#643): received CATS packets go to felinet.cats.radio, the network that feeds aprs.fi. FELiNET is gRPC over HTTP/2 + TLS; the one call
// used is felinet.Handler/PushPackets (client streaming, message PacketIn { bytes raw = 1; bytes uuid = 2; }, proto from gitlab.scd31.com/cats/sdr-igate).
// raw is the packet as an I-Gate sees it: the whiskers with an "internet" hop appended to the route, then the CRC-16 (the CATS "semi-encoded" form).
// The protobuf and gRPC framing are hand-written (no protobuf library); the frame and HPACK layer is net/h2_client.h.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace felinet {

constexpr const char* kHost = "felinet.cats.radio";
constexpr int kPort = 443;
constexpr const char* kPushPath = "/felinet.Handler/PushPackets";

// protobuf PacketIn: field 1 bytes (tag 0x0A), field 2 bytes (tag 0x12)
std::vector<uint8_t> encodePacketIn(const std::vector<uint8_t>& raw, const std::vector<uint8_t>& uuid);
// gRPC message framing: 1 byte compressed flag (0), 4 bytes big-endian length, the message
std::vector<uint8_t> grpcMessage(const std::vector<uint8_t>& msg);
// whiskers -> the I-Gate form: our hop (call, ssid) appended and the route ended with the internet marker (the sdr-igate rules), then the CRC-16 added.
// false when the route cannot take it (already passed us, too many hops, no room): that packet is not uploaded.
bool igateForm(const std::vector<uint8_t>& whiskers, const std::string& call, int ssid, std::vector<uint8_t>& out);

struct Config {
    bool enabled = false;
    std::string call;                 // the I-Gate callsign (without SSID), from the station setting
    int ssid = 0;
    std::string stationId;            // 32 hex digits = the 16 byte station id; makeStationId() when empty
};
struct Status {
    bool connected = false;
    uint64_t sent = 0, dropped = 0;
    std::string lastError;
};

bool available();                     // false when this build has no TLS
std::string makeStationId();          // 16 random bytes as 32 hex digits
bool parseStationId(const std::string& hex, std::vector<uint8_t>& out);
void configure(const Config& c);      // starts or stops the upload thread
void submit(const std::vector<uint8_t>& whiskers);   // a decoded packet (never blocks); ignored when the upload is off
Status status();

}  // namespace felinet
}  // namespace dect2
