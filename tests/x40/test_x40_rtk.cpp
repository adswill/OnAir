// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RTK radio (RTCM3): RTCM 3 frames (1005, 1008, MSM4 for GPS and BeiDou) sent as GMSK 9600 (plain, scrambled and NRZI) and 4-FSK 19200, FM modulated.
#include "x40_gen.h"
#include "dect2/x40/rtk_proto.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using namespace x40gen; using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

struct BitW {
    std::vector<uint8_t> b;
    void put(uint64_t v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((uint8_t)((v >> i) & 1)); }
    void putS(int64_t v, int n) { put((uint64_t)v & ((1ull << n) - 1), n); }
    std::vector<uint8_t> bytes() const { std::vector<uint8_t> o((b.size() + 7) / 8, 0); for (size_t i = 0; i < b.size(); i++) if (b[i]) o[i >> 3] |= (uint8_t)(0x80 >> (i & 7)); return o; }
};
static std::vector<uint8_t> frame(const std::vector<uint8_t>& pl) {
    std::vector<uint8_t> f = {0xD3, (uint8_t)((pl.size() >> 8) & 3), (uint8_t)(pl.size() & 0xFF)};
    f.insert(f.end(), pl.begin(), pl.end());
    const uint32_t c = rtk::crc24q(f.data(), f.size());
    f.push_back((uint8_t)(c >> 16)); f.push_back((uint8_t)(c >> 8)); f.push_back((uint8_t)c);
    return f;
}
static void ecef(double latDeg, double lonDeg, double h, double& x, double& y, double& z) {
    const double a = 6378137.0, f = 1 / 298.257223563, e2 = f * (2 - f), la = latDeg * kPi / 180, lo = lonDeg * kPi / 180;
    const double N = a / std::sqrt(1 - e2 * std::sin(la) * std::sin(la));
    x = (N + h) * std::cos(la) * std::cos(lo); y = (N + h) * std::cos(la) * std::sin(lo); z = (N * (1 - e2) + h) * std::sin(la);
}
static const double kLat = 25.2048, kLon = 55.2708, kH = 12.5;
static std::vector<uint8_t> msg1005(int stn) {
    double x, y, z; ecef(kLat, kLon, kH, x, y, z);
    BitW w; w.put(1005, 12); w.put((uint64_t)stn, 12); w.put(0, 6); w.put(1, 1); w.put(1, 1); w.put(1, 1); w.put(0, 1);
    w.putS((int64_t)std::llround(x * 1e4), 38); w.put(0, 1); w.put(0, 1); w.putS((int64_t)std::llround(y * 1e4), 38); w.put(0, 2); w.putS((int64_t)std::llround(z * 1e4), 38);
    return frame(w.bytes());
}
static std::vector<uint8_t> msm4(int type, int stn, int sats, int sigs) {
    BitW w; w.put((uint64_t)type, 12); w.put((uint64_t)stn, 12); w.put(123456, 30); w.put(0, 1); w.put(0, 3); w.put(0, 7); w.put(0, 2); w.put(0, 2); w.put(0, 1); w.put(0, 3);
    uint64_t sm = 0; for (int i = 0; i < sats; i++) sm |= 1ull << (63 - 3 * i);
    w.put(sm, 64);
    uint32_t gm = 0; for (int i = 0; i < sigs; i++) gm |= 1u << (31 - 2 * i);
    w.put(gm, 32);
    for (int i = 0; i < sats * sigs; i++) w.put(1, 1);
    for (int i = 0; i < 20 * 8; i++) w.put((uint64_t)(i * 7 & 1), 1);   // satellite data, not looked at
    return frame(w.bytes());
}
static std::vector<uint8_t> msg1008(int stn) {
    const char* a = "TRM57971.00"; const char* sn = "SN12345";
    BitW w; w.put(1008, 12); w.put((uint64_t)stn, 12); w.put(strlen(a), 8); for (const char* c = a; *c; c++) w.put((uint8_t)*c, 8);
    w.put(0, 8); w.put(strlen(sn), 8); for (const char* c = sn; *c; c++) w.put((uint8_t)*c, 8);
    return frame(w.bytes());
}

static uint32_t lcg = 12345;
static int rbit() { lcg = lcg * 1664525u + 1013904223u; return (lcg >> 24) & 1; }

enum Coding { kNrz, kNrzi, kG3 };
static std::vector<int> coded(const std::vector<int>& d, Coding c) {
    std::vector<int> o(d.size()); uint32_t h = 0; int prev = 0;
    for (size_t i = 0; i < d.size(); i++) {
        int s = d[i];
        if (c == kNrzi) { s = d[i] ? prev : 1 - prev; prev = s; }                                           // 1 = no transition
        else if (c == kG3) { s = d[i] ^ (int)((h >> 11) & 1) ^ (int)((h >> 16) & 1); h = (h << 1) | (uint32_t)s; }
        o[i] = s;
    }
    return o;
}
static std::vector<float> smooth(const std::vector<float>& x, double sigma) {
    const int hw = (int)std::ceil(3 * sigma); std::vector<float> k((size_t)(2 * hw + 1)); double s = 0;
    for (int i = -hw; i <= hw; i++) { k[(size_t)(i + hw)] = (float)std::exp(-0.5 * i * i / (sigma * sigma)); s += k[(size_t)(i + hw)]; }
    std::vector<float> y(x.size(), 0.f);
    for (size_t i = 0; i < x.size(); i++) { double a = 0; for (int j = -hw; j <= hw; j++) { const long q = (long)i + j; if (q >= 0 && q < (long)x.size()) a += x[(size_t)q] * k[(size_t)(j + hw)]; } y[i] = (float)(a / s); }
    return y;
}

// FM signal of the symbol levels (unit amplitude): devHz per level unit, Gaussian pulse of the given BT
static std::vector<cf32> fm(const std::vector<float>& sym, double baud, double fs, double devHz, double bt, double offHz) {
    const size_t n = (size_t)((double)sym.size() * fs / baud);
    std::vector<float> f(n);
    for (size_t i = 0; i < n; i++) f[i] = sym[std::min(sym.size() - 1, (size_t)((double)i * baud / fs))];
    const double sigma = std::sqrt(std::log(2.0)) / (2 * kPi * bt) * fs / baud;
    f = smooth(f, sigma);
    std::vector<cf32> x(n); double ph = 0;
    for (size_t i = 0; i < n; i++) { x[i] = cf32((float)std::cos(ph), (float)std::sin(ph)); ph += 2 * kPi * (offHz + devHz * f[i]) / fs; }
    return x;
}

// All bits of the test run: random idle, then the frames four times with random idle between
static std::vector<int> stream(int rounds, int idleBits) {
    std::vector<int> d;
    for (int i = 0; i < idleBits * 2; i++) d.push_back(rbit());
    for (int r = 0; r < rounds; r++) {
        for (const auto& fr : {msg1005(1234), msm4(1074, 1234, 5, 2), msg1008(1234), msm4(1124, 1234, 3, 2)})
            for (uint8_t b : fr) for (int k = 7; k >= 0; k--) d.push_back((b >> k) & 1);
        for (int i = 0; i < idleBits; i++) d.push_back(rbit());
    }
    if (d.size() & 1) d.push_back(0);
    return d;
}

static int factInt(const X40Telemetry& t, const char* label) { for (auto& f : t.facts) if (f.first == label) return atoi(f.second.c_str()); return -1; }
static std::string factStr(const X40Telemetry& t, const char* label) { for (auto& f : t.facts) if (f.first == label) return f.second; return ""; }
static void dump(const X40Telemetry& t) { printf("    %s\n", t.headline.c_str()); for (auto& f : t.facts) printf("    %s: %s\n", f.first.c_str(), f.second.c_str()); }

static void check(const char* what, const X40Telemetry& t) {
    const int frames = factInt(t, "frames"), rows = countKind(t, "RTCM3");
    CHECK(frames == 12, "%s: %d frames, expected 12", what, frames);
    CHECK(rows == 12, "%s: %d rows", what, rows);
    CHECK(factInt(t, "type 1005") == 3 && factInt(t, "type 1074") == 3 && factInt(t, "type 1008") == 3 && factInt(t, "type 1124") == 3, "%s: counts 1005 %d 1074 %d 1008 %d 1124 %d", what, factInt(t, "type 1005"), factInt(t, "type 1074"), factInt(t, "type 1008"), factInt(t, "type 1124"));
    CHECK(factInt(t, "reference station ID") == 1234, "%s: station %d", what, factInt(t, "reference station ID"));
    double X = 0, Y = 0, Z = 0, ex, ey, ez; ecef(kLat, kLon, kH, ex, ey, ez);
    if (sscanf(factStr(t, "ECEF").c_str(), "%lf %lf %lf", &X, &Y, &Z) == 3) CHECK(std::hypot(std::hypot(X - ex, Y - ey), Z - ez) < 1.0, "%s: position off by %.3f m", what, std::hypot(std::hypot(X - ex, Y - ey), Z - ez));
    else CHECK(false, "%s: no ECEF position", what);
    double la = 0, lo = 0, h = 0;
    if (sscanf(factStr(t, "position").c_str(), "%lf %lf  height %lf", &la, &lo, &h) == 3) CHECK(std::fabs(la - kLat) < 2e-5 && std::fabs(lo - kLon) < 2e-5 && std::fabs(h - kH) < 1.0, "%s: lat %.7f lon %.7f h %.3f", what, la, lo, h);
    else CHECK(false, "%s: no position fact", what);
    CHECK(factStr(t, "satellites GPS").find("5 satellites, 2 signals") == 0, "%s: GPS sats '%s'", what, factStr(t, "satellites GPS").c_str());
    CHECK(factStr(t, "satellites BeiDou").find("3 satellites, 2 signals") == 0, "%s: BeiDou sats '%s'", what, factStr(t, "satellites BeiDou").c_str());
    CHECK(factStr(t, "antenna").find("TRM57971.00") != std::string::npos, "%s: antenna '%s'", what, factStr(t, "antenna").c_str());
    if (fails) dump(t);
}

int main() {
    // CRC-24Q: the check value, and a whole frame leaves zero
    const char* s = "123456789";
    CHECK(rtk::crc24q((const uint8_t*)s, 9) == 0xCDE703u, "CRC-24Q of 123456789 is %06X", rtk::crc24q((const uint8_t*)s, 9));
    { const auto f = msg1005(1); CHECK(rtk::crc24q(f.data(), f.size()) == 0, "CRC over a whole frame is not zero"); CHECK(f.size() == 25, "1005 frame is %zu bytes", f.size()); }

    const double fs = 250000;
    struct Case { const char* what; double baud, dev, bt, off; Coding c; bool fourLevel; };
    const Case cases[] = {
        {"GMSK 9600 NRZ", 9600, 2400, 0.5, 0, kNrz, false},
        {"GMSK 9600 G3RUH", 9600, 2400, 0.5, 0, kG3, false},
        {"GMSK 9600 NRZI, offset +1.5 kHz", 9600, 2400, 0.5, 1500, kNrzi, false},
        {"2-FSK 19200 NRZ", 19200, 4800, 0.5, 0, kNrz, false},
        {"4-FSK 19200 bit/s NRZ", 9600, 1200, 1.0, 0, kNrz, true},
        {"4-FSK 19200 bit/s G3RUH, offset -1 kHz", 9600, 1200, 1.0, -1000, kG3, true},
    };
    for (const Case& c : cases) {
        lcg = 12345;
        const int idle = (int)(c.baud * (c.fourLevel ? 2 : 1) * 0.35);
        std::vector<int> d = coded(stream(3, idle), c.c);
        std::vector<float> sym;
        if (c.fourLevel) { for (size_t i = 0; i + 1 < d.size(); i += 2) { const int v = d[i] * 2 + d[i + 1]; sym.push_back(v == 1 ? 3.f : v == 0 ? 1.f : v == 2 ? -1.f : -3.f); } }
        else for (int b : d) sym.push_back(b ? 1.f : -1.f);
        auto x = fm(sym, c.baud, fs, c.dev, c.bt, c.off);
        addNoise(x, 0.002, 7);
        const X40Telemetry t = run(dect2::x40::Rtk, x, fs);
        check(c.what, t);
        printf("  %s: %d frames, %s\n", c.what, factInt(t, "frames"), factStr(t, "link").c_str());
    }
    {   // noise only: no frames
        std::vector<cf32> x(250000 * 4, cf32(0, 0)); addNoise(x, 1.0, 11);
        const X40Telemetry t = run(dect2::x40::Rtk, x, fs);
        CHECK(countKind(t, "RTCM3") == 0 && factInt(t, "frames") == -1, "noise only: %d rows", countKind(t, "RTCM3"));
    }
    if (fails) printf("%d FAILED\n", fails); else printf("all RTK radio checks passed\n");
    return fails ? 1 : 0;
}
