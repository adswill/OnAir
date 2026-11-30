// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HTTP/2 frame encoding and decoding and HPACK literals against known byte vectors (RFC 7541 appendix C.1 and C.2).
#include "../../core/src/net/h2_client.h"
#include <cstdio>
using namespace dect2::h2;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static std::vector<uint8_t> hex(const char* s) {
    std::vector<uint8_t> v; int hi = -1;
    for (; *s; ++s) { int x = *s >= 'a' ? *s - 'a' + 10 : *s >= '0' && *s <= '9' ? *s - '0' : -1; if (x < 0) continue; if (hi < 0) hi = x; else { v.push_back((uint8_t)(hi * 16 + x)); hi = -1; } }
    return v;
}

int main() {
    // RFC 7541 C.1: integers
    { std::vector<uint8_t> o; hpackInt(o, 0, 5, 10); CHECK(o == hex("0a")); }
    { std::vector<uint8_t> o; hpackInt(o, 0, 5, 1337); CHECK(o == hex("1f9a0a")); }
    { std::vector<uint8_t> o; hpackInt(o, 0, 8, 42); CHECK(o == hex("2a")); }
    // C.2.1 literal with incremental indexing, new name
    { std::vector<uint8_t> o; hpackLiteral(o, 0x40, 0, "custom-key", "custom-header"); CHECK(o == hex("400a637573746f6d2d6b65790d637573746f6d2d686561646572")); }
    // C.2.2 literal without indexing, indexed name (:path = 4)
    { std::vector<uint8_t> o; hpackLiteral(o, 0x00, 4, "", "/sample/path"); CHECK(o == hex("040c2f73616d706c652f70617468")); }
    // C.2.3 literal never indexed, new name
    { std::vector<uint8_t> o; hpackLiteral(o, 0x10, 0, "password", "secret"); CHECK(o == hex("100870617373776f726406736563726574")); }
    // without indexing, new name (what the gRPC request uses)
    { std::vector<uint8_t> o; hpackLiteral(o, 0x00, 0, "te", "trailers"); CHECK(o == hex("0002746508747261696c657273")); }
    // frames: SETTINGS ack, PING, WINDOW_UPDATE, DATA with END_STREAM
    { std::vector<uint8_t> o; appendFrame(o, kSettings, kAck, 0, nullptr, 0); CHECK(o == hex("000000040100000000")); }
    { std::vector<uint8_t> o; const uint8_t p[8] = {1, 2, 3, 4, 5, 6, 7, 8}; appendFrame(o, kPing, kAck, 0, p, 8); CHECK(o == hex("0000080601000000000102030405060708")); }
    { std::vector<uint8_t> o; const uint8_t w[4] = {0, 0, 0x10, 0}; appendFrame(o, kWindowUpdate, 0, 3, w, 4); CHECK(o == hex("000004080000000003 00001000")); }
    { std::vector<uint8_t> o; const uint8_t d[3] = {9, 8, 7}; appendFrame(o, kData, kEndStream, 1, d, 3); CHECK(o == hex("000003000100000001090807")); }
    // parse: whole frame, partial frame, oversized, reserved bit cleared, two frames back to back
    {
        const std::vector<uint8_t> b = hex("000003000180000001090807" "000000040100000000");
        Frame f;
        size_t u = parseFrame(b.data(), b.size(), f);
        CHECK(u == 12 && f.type == kData && f.flags == kEndStream && f.stream == 1 && f.payload == hex("090807"));
        CHECK(parseFrame(b.data(), 11, f) == 0);
        CHECK(parseFrame(b.data(), 5, f) == 0);
        size_t u2 = parseFrame(b.data() + u, b.size() - u, f);
        CHECK(u2 == 9 && f.type == kSettings && f.flags == kAck && f.payload.empty());
        const std::vector<uint8_t> big = hex("004001000000000001");
        CHECK(parseFrame(big.data(), big.size(), f) == (size_t)-1);
    }
    // gRPC request header block starts with :method POST as a literal and carries the path
    {
        const std::vector<uint8_t> h = grpcRequestHeaders("felinet.cats.radio", "/felinet.Handler/PushPackets");
        const std::vector<uint8_t> want = hex("0007" "3a6d6574686f64" "04" "504f5354");
        CHECK(std::vector<uint8_t>(h.begin(), h.begin() + want.size()) == want);
        const std::string s(h.begin(), h.end());
        CHECK(s.find("/felinet.Handler/PushPackets") != std::string::npos && s.find("application/grpc") != std::string::npos && s.find("trailers") != std::string::npos);
    }
    std::printf(fails ? "h2_frames: %d FAILED\n" : "h2_frames: ok\n", fails);
    return fails ? 1 : 0;
}
