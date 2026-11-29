// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// A minimal HTTP/2 client (RFC 9113) over tls_conn, just enough for one long-lived client-streaming gRPC call (felinet.h): connection preface,
// SETTINGS and ack, WINDOW_UPDATE, HEADERS (HPACK literals, RFC 7541, no Huffman), DATA, PING ack, GOAWAY, RST_STREAM. Response headers are not decoded:
// END_STREAM, RST_STREAM or GOAWAY on our stream end the call. The frame and HPACK helpers are plain functions so they can be tested on byte vectors.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::h2 {

enum : uint8_t { kData = 0, kHeaders = 1, kRstStream = 3, kSettings = 4, kPing = 6, kGoaway = 7, kWindowUpdate = 8, kContinuation = 9 };
enum : uint8_t { kEndStream = 1, kAck = 1, kEndHeaders = 4 };

struct Frame {
    uint8_t type = 0, flags = 0;
    uint32_t stream = 0;
    std::vector<uint8_t> payload;
};

constexpr size_t kMaxFrame = 16384;   // the default SETTINGS_MAX_FRAME_SIZE: larger frames from the server are refused

void appendFrame(std::vector<uint8_t>& out, uint8_t type, uint8_t flags, uint32_t stream, const uint8_t* p, size_t n);
// bytes used from buf (a whole frame), 0 when more bytes are needed, (size_t)-1 when the frame is larger than kMaxFrame
size_t parseFrame(const uint8_t* buf, size_t n, Frame& out);

// HPACK integer with an N-bit prefix (RFC 7541 5.1); `first` carries the pattern bits above the prefix
void hpackInt(std::vector<uint8_t>& out, uint8_t first, int prefixBits, uint32_t v);
// a literal header field (RFC 7541 6.2): kind 0x40 incremental indexing, 0x00 without indexing, 0x10 never indexed. nameIndex 0 = new name given as text
// (no Huffman: the H bit is 0).
void hpackLiteral(std::vector<uint8_t>& out, uint8_t kind, uint32_t nameIndex, const std::string& name, const std::string& value);
// the header block of a gRPC POST: :method :scheme :path :authority content-type te user-agent, all literals without indexing
std::vector<uint8_t> grpcRequestHeaders(const std::string& authority, const std::string& path);

struct Conn;
// one HTTP/2 connection with one request stream (id 1)
class Client {
public:
    Client();
    ~Client();
    bool open(const std::string& host, int port, std::string& err);    // TCP + TLS (ALPN h2) + preface + SETTINGS
    bool beginStream(const std::string& path, std::string& err);       // HEADERS for the gRPC call
    bool sendData(const uint8_t* p, size_t n, std::string& err);       // DATA on the stream, split to the frame size; false = flow-control window empty or the link failed
    bool pump(int waitMs, std::string& err);                           // read and answer frames for up to waitMs; false when the call or the connection ended (err says why)
    void close();
    bool streamEnded() const;
private:
    struct Impl;
    Impl* p_;
};

}  // namespace dect2::h2
