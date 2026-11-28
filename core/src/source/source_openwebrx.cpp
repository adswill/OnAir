// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// An OpenWebRX web SDR (WebSocket, port 8073) as an IQ source. The server demodulates one channel for us (USB, LSB, AM or narrow FM) and sends 12 kHz
// mono audio, optionally IMA ADPCM compressed. The audio becomes IQ the way a sound card's does (audioIfProcess, MonoReal: the analytic signal, the dial at
// 0 Hz, mirrored for LSB) and is interpolated like the KiwiSDR's 12 kHz stream (kiwi::Upsampler, 21 x 12 kHz = 252 kHz). So it suits narrow modes (FT8, WSPR,
// RTTY, SSTV ...), not wide ones. The server has no password. One connection per radio, a pause before a new one after a loss; a first failure is not repeated.
// Not tested against a real server: only the pure parts in tests/source/test_openwebrx.cpp.
#include "../net/tcp_client.h"
#include "../net/ws_client.h"
#include "kiwisdr_proto.h"
#include "native_common.h"
#include "openwebrx_proto.h"
#include "dect2/net/openwebrx.h"
#include "dect2/source/audio_if.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>

namespace dect2 {

namespace {
std::mutex gOwMu;
std::map<std::string, std::string> gPath;
std::string pathFor(const std::string& a) {
    std::lock_guard<std::mutex> lk(gOwMu);
    auto it = gPath.find(a);
    return it == gPath.end() || it->second.empty() ? std::string("/ws/") : it->second;
}
}  // namespace

void openWebRxSetPath(const std::string& hp, const std::string& path) { std::lock_guard<std::mutex> lk(gOwMu); if (path.empty()) gPath.erase(hp); else gPath[hp] = path; }

namespace native {
namespace {

constexpr int kConnectMs = 4000, kAnswerMs = 2000, kStallMs = 8000, kPauseMs = 5000;
constexpr size_t kMaxMessage = 1u << 20;

struct OwInfo { double centerHz = 0, sampRate = 0; std::string compression = "none"; bool gotConfig = false; };

bool splitHostPort(const std::string& a, std::string& host, int& port) {
    const size_t c = a.rfind(':');
    if (c == std::string::npos || c == 0) return false;
    host = a.substr(0, c);
    if (host.size() > 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    port = atoi(a.c_str() + c + 1);
    return port > 0 && port < 65536;
}

void readConfig(const std::vector<unsigned char>& m, OwInfo& info) {
    const std::string t(m.begin(), m.end());
    double v;
    if (owrx::jsonNumber(t, "center_freq", v)) { info.centerHz = v; info.gotConfig = true; }
    if (owrx::jsonNumber(t, "samp_rate", v)) info.sampRate = v;
    std::string c;
    if (owrx::jsonString(t, "audio_compression", c)) info.compression = c;
}

// connection, upgrade, hello, connectionproperties; then reads until the config says where the receiver is centred
bool connectAndConfig(WsClient& ws, const std::string& host, int port, const std::string& path, int timeoutMs, OwInfo& info, std::string& err) {
    const std::string addr = (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port);
    const sock_t s = tcpConnect(host, port, timeoutMs, err);
    if (s == kBadSock) { err = "cannot connect to the OpenWebRX server at " + addr + ": " + err; return false; }
    ws.attach(s);
    sockRecvTimeout(s, kAnswerMs);
    std::string e;
    if (!ws.handshake(host, port, path, e)) { err = addr + ": " + e + " (is it OpenWebRX? the default port is 8073)"; return false; }
    if (!ws.sendText(owrx::helloText()) || !ws.sendText(owrx::connPropsText())) { err = "the connection to " + addr + " dropped"; return false; }
    std::vector<unsigned char> m;
    const auto t0 = std::chrono::steady_clock::now();
    while (!(info.gotConfig && info.sampRate > 0)) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(std::max(timeoutMs, 3000) * 2)) { err = addr + " did not send its configuration: too slow, or not an OpenWebRX server"; return false; }
        const auto kind = ws.readMessage(m, kMaxMessage);
        if (kind == WsClient::Kind::Timeout) continue;
        if (kind == WsClient::Kind::Closed || kind == WsClient::Kind::Bad) { err = addr + " closed the connection or sent bad data during the hand-shake"; return false; }
        if (kind == WsClient::Kind::Text) readConfig(m, info);
    }
    return true;
}

void closeWs(WsClient& ws) {
    if (ws.sock() != kBadSock) { ws.sendClose(); sockShutdown(ws.sock()); sockClose(ws.sock()); }
    ws.attach(kBadSock);
}

}  // namespace

bool openWebRxProbe(const std::string& host, int port, int timeoutMs, std::string& err) {
    WsClient ws;
    OwInfo info;
    const bool ok = connectAndConfig(ws, host, port, pathFor((host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port)), timeoutMs, info, err);
    closeWs(ws);
    return ok;
}

namespace {

class OwSource : public NativeSource {
public:
    explicit OwSource(std::string addr) : addr_(std::move(addr)) {}
    ~OwSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        std::string host;
        int port = 0;
        if (!splitHostPort(addr_, host, port)) { err = "OpenWebRX: bad address " + addr_ + " (host:port)"; openFailure_ = OpenFailure::Final; return false; }
        const auto now = std::chrono::steady_clock::now();
        if (established_ && now < nextTry_) { err = lastReason_; openFailure_ = OpenFailure::Retry; return false; }
        OwInfo info;
        std::string e;
        if (!connectAndConfig(ws_, host, port, pathFor(addr_), kConnectMs, info, e)) {
            closeWs(ws_);
            err = "OpenWebRX: " + e;
            lastReason_ = err;
            if (established_) nextTry_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(kPauseMs);
            else openFailure_ = OpenFailure::Final;
            return false;
        }
        info_ = info;
        const int off = (int)std::llround(offsetOf(s));
        const int L = std::abs(off) > 100000 ? 84 : 21;
        if (ups_.factor() != L) ups_.configure(L, (double)off);
        else ups_.setShift((double)off);
        curShift_ = pendShift_ = (double)off;
        rate_ = ups_.outRate();
        adpcm_.reset();
        ifState_ = AudioIfState();
        sentKey_.clear();
        if (!ws_.sendText(owrx::startText())) { closeWs(ws_); err = "OpenWebRX: the connection to " + addr_ + " dropped"; if (established_) nextTry_ = now + std::chrono::milliseconds(kPauseMs); else openFailure_ = OpenFailure::Final; return false; }
        sockRecvTimeout(ws_.sock(), 500);
        if (!configure(s, err, false)) { closeWs(ws_); if (established_) nextTry_ = now + std::chrono::milliseconds(kPauseMs); else openFailure_ = OpenFailure::Final; return false; }
        fprintf(stderr, "OpenWebRX: connected to %s (centre %.0f Hz, %.0f Hz wide, audio %s)\n", addr_.c_str(), info.centerHz, info.sampRate, info.compression.c_str());
        fflush(stderr);
        lastReason_.clear();
        established_ = true;
        return true;
    }

    bool configure(const TuneSettings& s, std::string& err, bool live) override {
        (void)live;
        if (ws_.sock() == kBadSock) return false;
        const double off = offsetOf(s);
        double dial = s.centerHz - off;
        std::string warn;
        const double half = info_.sampRate / 2;
        double rel = dial - info_.centerHz;
        if (info_.sampRate > 0 && std::fabs(rel) > half) {
            warn = "OpenWebRX: " + std::to_string((long long)std::llround(dial)) + " Hz is outside this server's band (" + std::to_string((long long)std::llround(info_.centerHz - half)) + " to " +
                   std::to_string((long long)std::llround(info_.centerHz + half)) + " Hz)";
            rel = rel > 0 ? half : -half;
        }
        std::string mod = radioOption(s, "mod", "usb");
        std::string sb = s.rigSideband;
        for (auto& c : sb) c = (char)tolower((unsigned char)c);
        if (sb == "usb" || sb == "pktusb") mod = "usb";
        else if (sb == "lsb" || sb == "pktlsb") mod = "lsb";
        if (mod != "usb" && mod != "lsb" && mod != "am" && mod != "nfm") mod = "usb";
        int lo = 100, hi = 3100;
        if (mod == "lsb") { lo = -3100; hi = -100; }
        else if (mod == "am" || mod == "nfm") { lo = -4000; hi = 4000; }
        mod_ = mod;
        pendShift_ = off;
        const std::string msg = owrx::paramsText(lo, hi, std::llround(rel), mod);
        if (msg != sentKey_) {
            if (!ws_.sendText(msg)) { err = "OpenWebRX: the connection to " + addr_ + " dropped"; return false; }
            sentKey_ = msg;
        }
        requested_ = s.sampleRate;
        err = warn;
        return true;
    }

    void closeDevice() override { closeWs(ws_); }
    bool restartForRate() const override { return false; }
    void interrupt() override { if (ws_.sock() != kBadSock) sockShutdown(ws_.sock()); }

    void streamLoop() override {
        std::vector<unsigned char> m;
        std::vector<int16_t> pcm;
        std::vector<float> st;
        std::vector<cf32> in, out;
        std::string endText;
        auto lastAudio = std::chrono::steady_clock::now();
        while (run_) {
            const auto now = std::chrono::steady_clock::now();
            if (now - lastAudio > std::chrono::milliseconds(kStallMs)) { endText = "no audio from the server for " + std::to_string(kStallMs / 1000) + " s"; break; }
            const auto kind = ws_.readMessage(m, kMaxMessage);
            if (kind == WsClient::Kind::Timeout) continue;
            if (kind == WsClient::Kind::Closed) { endText = "the server closed the connection"; break; }
            if (kind == WsClient::Kind::Bad) { endText = "bad data from the server"; break; }
            if (kind != WsClient::Kind::Binary || m.size() < 2 || m[0] != owrx::kFrameAudio) continue;   // spectrum, HD audio, text: not used here
            pcm.clear();
            if (info_.compression == "adpcm") adpcm_.decode(m.data() + 1, m.size() - 1, pcm);
            else for (size_t i = 1; i + 1 < m.size(); i += 2) pcm.push_back((int16_t)(m[i] | m[i + 1] << 8));
            if (pcm.empty()) continue;
            lastAudio = now;
            const int n = (int)pcm.size();
            st.resize((size_t)n * 2);
            for (int k = 0; k < n; k++) st[2 * k] = st[2 * k + 1] = pcm[(size_t)k] / 32768.0f;
            in.resize((size_t)n);
            AudioIfConfig c;
            c.mode = AudioIqMode::MonoReal;
            c.chan = 0;
            c.ifHz = 0;
            c.invert = mod_ == "lsb";
            c.rate = owrx::kAudioRate;
            audioIfProcess(st.data(), n, c, in.data(), ifState_);
            if (pendShift_ != curShift_) { ups_.setShift(pendShift_); curShift_ = pendShift_; }
            out.clear();
            ups_.process(in.data(), in.size(), out);
            push(out.data(), out.size());
        }
        if (run_) {
            lastReason_ = "OpenWebRX: " + (endText.empty() ? std::string("the connection was lost") : endText);
            fprintf(stderr, "%s\n", lastReason_.c_str());
            fflush(stderr);
            nextTry_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(kPauseMs);
        }
    }

private:
    static double offsetOf(const TuneSettings& s) {
        auto it = s.radio.find("tune_offset_hz");
        return it == s.radio.end() ? 0.0 : atof(it->second.c_str());
    }

    std::string addr_;
    WsClient ws_;
    kiwi::Upsampler ups_;
    owrx::ImaAdpcm adpcm_;
    AudioIfState ifState_;
    OwInfo info_;
    std::atomic<double> pendShift_{0};
    double curShift_ = 0;
    std::string mod_ = "usb", sentKey_, lastReason_;
    bool established_ = false;
    std::chrono::steady_clock::time_point nextTry_{};
};

void setCaps(DeviceInfo& d) {
    d.minRateHz = 12000.0 * 21;
    d.maxRateHz = 12000.0 * 84;
    d.minFreqHz = 10e3;
    d.maxFreqHz = 6e9;   // the server's own band decides; configure() warns when the dial is outside it
    d.gainMinDb = 0;
    d.gainMaxDb = 0;
    d.settings.clear();
    d.settings.push_back(choiceSetting("mod", "Demodulator", "What the server demodulates for you. A mode that asks for a sideband (a radio's USB or LSB) overrides this. USB suits FT8, WSPR and most digital modes.",
                                       {"usb", "lsb", "am", "nfm"}, {"USB", "LSB", "AM", "Narrow FM"}, "usb"));
}

}  // namespace

DeviceInfo openWebRxDevice(const std::string& host, int port) {
    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "openwebrx";
    d.nativeArgs = (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port);
    d.serial = d.nativeArgs;
    d.name = "OpenWebRX " + d.nativeArgs + " (network, 12 kHz audio)";
    setCaps(d);
    return d;
}

void openWebRxCaps(DeviceInfo& d) { setCaps(d); }
std::unique_ptr<IqSource> makeOpenWebRx(const DeviceInfo& d) { return std::make_unique<OwSource>(d.nativeArgs); }

}  // namespace native
}  // namespace dect2
