// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NTRIP client (v1 "ICY 200 OK" and v2 HTTP/1.1 with chunked bodies) for the optional RTK-lite correction stream, plus the source-table parser for the
// mountpoint picker and the GGA sentence that VRS mountpoints want. Plain TCP only: OnAir has no TLS stack, so use the caster's plain port (usually
// 2101). OPT-IN: nothing here runs until the caller starts a Client or fetches a source table on the user's request. The password is only ever
// written to the socket (Basic authorisation); it is not logged, not part of any message text, and not copied anywhere else. The caller stores it as a
// credential setting (key names containing "password", see isSecretPrefKey in backup.h, e.g. "gnssNtripPassword").
// When a position is set, the GGA sentence sent to the caster carries it: that is the user's position leaving the machine (docs/gnss-rtk.md).
#pragma once
#include "dect2/gnss/rtcm3.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dect2::ntrip {

struct Config {
    std::string host;
    int port = 2101;
    std::string mountpoint;       // empty for a source table request
    std::string user, password;   // empty user = no authorisation header
    bool v2 = true;               // NTRIP 2.0 request (HTTP/1.1); an "ICY 200 OK" answer from an older caster is accepted either way
    int connectTimeoutMs = 8000;
    double ggaIntervalS = 10;     // GGA upload period while a position is set; 0 = never send one
    int silenceTimeoutS = 30;     // no data for this long ends the stream
};

struct Source {               // one STR line of the source table
    std::string mountpoint, identifier, format, formatDetails, navSystem, network, country, authentication, misc;
    int carrier = 0, bitrate = 0;
    double lat = 0, lon = 0;
    bool needsNmea = false;       // the caster wants a GGA position (a virtual reference station mountpoint)
    bool fee = false;
};
std::vector<Source> parseSourceTable(const std::string& text);   // STR lines only; CAS and NET lines and garbage are skipped

std::string base64(const std::string& s);
// "$GPGGA,..." with checksum and CRLF. utcSeconds = seconds since the Unix epoch (only the time of day is sent). Longitude east positive.
std::string buildGga(double latDeg, double lonDeg, double altM, double utcSeconds, int fixQuality = 1, int satellites = 12);
std::string buildRequest(const Config& c, bool sourceTable);

// Removes HTTP chunked transfer coding from a byte stream fed in any split. ok() turns false on a malformed stream, done() after the last chunk.
class Dechunker {
public:
    void feed(const uint8_t* d, size_t n, std::string& out);
    bool ok() const { return ok_; }
    bool done() const { return done_; }
private:
    enum { Size, Data, DataEnd, Trailer } st_ = Size;
    std::string line_;
    size_t left_ = 0;
    bool ok_ = true, done_ = false;
};

// Blocking: connect, GET /, read the table, parse it. False with err set (a full sentence with its code) on failure.
bool fetchSourceTable(const Config& c, std::vector<Source>& out, std::string& err);

class Client {
public:
    enum class State { Idle, Connecting, Streaming, Failed };
    Client() = default;
    ~Client() { stop(); }
    Client(const Client&) = delete; Client& operator=(const Client&) = delete;

    bool start(const Config& c);              // false if already running or host or mountpoint is empty; the connection is made on a thread
    void stop();                              // closes the connection and joins the thread (may take up to the connect timeout while connecting)
    void setPosition(double latDeg, double lonDeg, double altM);   // enables GGA upload
    void clearPosition();
    State state() const { return state_.load(); }
    std::string status() const;               // a sentence for the interface ("Connected to ...", or the error with its code); never holds the password
    uint64_t bytesReceived() const { return bytes_.load(); }
    uint64_t ggaSent() const { return gga_.load(); }
    void take(std::vector<rtcm::Message>& out);           // decoded messages since the last call
    void setRawSink(std::function<void(const uint8_t*, size_t)> f);   // the raw RTCM bytes as they arrive (to forward or record), called on the client's thread
    rtcm::Stats decoderStats() const;
private:
    void run(Config c);
    void setStatus(State s, const std::string& text);
    std::thread th_;
    std::atomic<bool> stop_{false};
    std::atomic<State> state_{State::Idle};
    std::atomic<uint64_t> bytes_{0}, gga_{0};
    std::atomic<long long> sock_{-1};
    mutable std::mutex mu_;
    std::string status_;
    bool havePos_ = false;
    double lat_ = 0, lon_ = 0, alt_ = 0;
    std::vector<rtcm::Message> pending_;
    rtcm::Decoder dec_;
    std::function<void(const uint8_t*, size_t)> sink_;
};

} // namespace dect2::ntrip
