// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FELiNET upload framing: protobuf PacketIn, gRPC message prefix, the I-Gate route rewrite and CRC. No network.
#include "dect2/net/felinet.h"
#include "dect2/cats/cats.h"
#include <cstdio>
#include <cstring>
using namespace dect2;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
using Bytes = std::vector<uint8_t>;
static Bytes withCrc(Bytes b) { const uint16_t c = cats::crc16(b.data(), b.size()); b.push_back((uint8_t)c); b.push_back((uint8_t)(c >> 8)); return b; }

int main() {
    const uint8_t x[] = {'1','2','3','4','5','6','7','8','9'};
    CHECK(cats::crc16(x, 9) == 0x906E);   // CRC-16/IBM-SDLC check value
    // protobuf PacketIn
    Bytes uuid(16); for (int i = 0; i < 16; i++) uuid[i] = (uint8_t)(0xA0 + i);
    const Bytes pb = felinet::encodePacketIn({1, 2, 3}, uuid);
    const Bytes wantPb = {0x0A, 3, 1, 2, 3, 0x12, 16, 0xA0,0xA1,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xAB,0xAC,0xAD,0xAE,0xAF};
    CHECK(pb == wantPb);
    // a raw field of 200 bytes needs a two byte varint length (0xC8 0x01)
    const Bytes big = felinet::encodePacketIn(Bytes(200, 7), uuid);
    CHECK(big.size() == 1 + 2 + 200 + 2 + 16 && big[0] == 0x0A && big[1] == 0xC8 && big[2] == 0x01 && big[203] == 0x12);
    // gRPC prefix
    const Bytes g = felinet::grpcMessage(pb);
    CHECK(g.size() == 5 + pb.size() && g[0] == 0 && g[1] == 0 && g[2] == 0 && g[3] == 0 && g[4] == pb.size() && Bytes(g.begin() + 5, g.end()) == pb);
    CHECK(felinet::grpcMessage(Bytes(300, 1))[3] == 1 && felinet::grpcMessage(Bytes(300, 1))[4] == 44);
    // route rewrite: no route yet -> our hop (past, no RSSI) and the internet marker, then the CRC
    const Bytes ident = {0x00, 9, 0x00, 0x00, 'N','0','C','A','L','L', 1};   // icon 0, N0CALL-1: len = 2 + 6 + 1
    Bytes fixedId = ident; fixedId[1] = 9;
    Bytes out;
    CHECK(felinet::igateForm(fixedId, "ME", 0, out));
    Bytes want = fixedId; const Bytes route = {0x04, 7, 0x00, 'M','E', 0xFF, 0x00, 0x00, 0xFE}; want.insert(want.end(), route.begin(), route.end());
    CHECK(out == withCrc(want));
    // a route with a planned hop that is us: it becomes a past hop, the internet marker is added
    Bytes w2 = fixedId; const Bytes r2 = {0x04, 1 + 5 + 3, 0x05, 'A','B', 0xFF, 0x00, 0x00, 'M','E', 0xFD, 0x00};
    Bytes r2f = {0x04, (uint8_t)(1 + 5 + 4), 0x05, 'A','B', 0xFF, 0x00, 0x00, 'M','E', 0xFD, 0x00};
    (void)r2; w2.insert(w2.end(), r2f.begin(), r2f.end());
    CHECK(felinet::igateForm(w2, "ME", 0, out));
    Bytes want2 = fixedId; const Bytes rr = {0x04, 1 + 5 + 4 + 1, 0x05, 'A','B', 0xFF, 0x00, 0x00, 'M','E', 0xFF, 0x00, 0x00, 0xFE}; want2.insert(want2.end(), rr.begin(), rr.end());
    CHECK(out == withCrc(want2));
    // already passed us: not uploaded; a planned hop that is someone else: dropped from the route, we are appended
    Bytes w3 = fixedId; const Bytes r3 = {0x04, 1 + 5 + 4, 0x05, 'M','E', 0xFF, 0x00, 0x00, 'X','Y', 0xFD, 0x00};
    w3.insert(w3.end(), r3.begin(), r3.end());
    CHECK(felinet::igateForm(w3, "ME", 0, out));   // first future is XY, not us: strips futures, appends us
    CHECK(out.size() > 2);
    Bytes w4 = fixedId; const Bytes r4 = {0x04, 1 + 5 + 4, 0x05, 'M','E', 0xFF, 0x00, 0x00, 'M','E', 0xFD, 0x00};
    w4.insert(w4.end(), r4.begin(), r4.end());
    CHECK(!felinet::igateForm(w4, "ME", 0, out));   // we are both past and future: duplicate
    CHECK(!felinet::igateForm({0x04, 5, 0}, "ME", 0, out));   // truncated whisker
    // the result parses as whiskers with a good CRC
    {
        felinet::igateForm(fixedId, "ME", 0, out);
        cats::Packet p;
        CHECK(cats::crc16(out.data(), out.size() - 2) == (uint16_t)(out[out.size() - 2] | (out[out.size() - 1] << 8)));
        CHECK(cats::parseWhiskers(out.data(), out.size() - 2, p) && p.callsign == "N0CALL" && p.whiskers == 2);
    }
    // station id
    const std::string id = felinet::makeStationId();
    Bytes b;
    CHECK(id.size() == 32 && felinet::parseStationId(id, b) && b.size() == 16 && !felinet::parseStationId("xyz", b));
    std::printf(fails ? "felinet_frames: %d FAILED\n" : "felinet_frames: ok\n", fails);
    return fails ? 1 : 0;
}
