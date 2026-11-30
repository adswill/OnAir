// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Horus Binary v3, see horus_v3.h. UPER (X.691) rules used by the schema: constrained integers in ceil(log2(range)) bits,
// permitted-alphabet IA5String, SEQUENCE OF with a size constraint, an extension marker on Telemetry (the one addition, "via", is skipped).
#include "dect2/horus/horus_v3.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dect2::horus {
namespace {

struct Bits {
    const uint8_t* d; int n; int pos = 0; bool bad = false;
    Bits(const uint8_t* p, int bytes) : d(p), n(bytes * 8) {}
    uint32_t get(int k) {
        uint32_t v = 0;
        for (int i = 0; i < k; i++) {
            if (pos >= n) { bad = true; return 0; }
            v = (v << 1) | ((d[pos >> 3] >> (7 - (pos & 7))) & 1u);
            pos++;
        }
        return v;
    }
};
int bitsFor(int64_t range) { int b = 0; while (((int64_t)1 << b) < range) b++; return b; }
int64_t cint(Bits& r, int64_t lo, int64_t hi) { return lo + (int64_t)r.get(bitsFor(hi - lo + 1)); }
// unconstrained length determinant (< 16384)
int lenDet(Bits& r) {
    if (!r.get(1)) return (int)r.get(7);
    if (!r.get(1)) return (int)r.get(14);
    r.bad = true; return 0;
}
int64_t uncInt(Bits& r) {
    const int n = lenDet(r);
    if (n < 1 || n > 8) { r.bad = true; return 0; }
    int64_t v = (r.get(8) & 0x80) ? -1 : 0;
    r.pos -= 8;
    for (int i = 0; i < n; i++) v = (int64_t)((uint64_t)v << 8) | (int64_t)r.get(8);
    return v;
}
double real(Bits& r) {
    const int n = lenDet(r);
    if (n == 0) return 0.0;
    std::vector<uint8_t> c((size_t)n);
    for (auto& b : c) b = (uint8_t)r.get(8);
    if (r.bad) return 0.0;
    const uint8_t f = c[0];
    if (f & 0x80) {
        if ((f & 0x30) != 0) { r.bad = true; return 0.0; }   // only base 2
        int i = 1, e = 0;
        const int ef = f & 3;
        int el = ef == 3 ? (n > 1 ? c[i++] : 0) : ef + 1;
        if (i + el > n || el < 1) { r.bad = true; return 0.0; }
        e = (c[(size_t)i] & 0x80) ? -1 : 0;
        for (int k = 0; k < el; k++) e = (e << 8) | c[(size_t)i + (size_t)k];
        i += el;
        double m = 0;
        for (; i < n; i++) m = m * 256 + c[(size_t)i];
        return std::ldexp((f & 0x40) ? -m : m, e + ((f >> 2) & 3));
    }
    if (f == 0x40) return INFINITY;
    if (f == 0x41) return -INFINITY;
    if (f == 0x42) return NAN;
    std::string s(c.begin() + 1, c.end());
    return std::strtod(s.c_str(), nullptr);
}
// permitted-alphabet IA5String of size lo..hi. UPER: b = bits for the alphabet size; when every code fits in b bits the code itself is sent.
std::string ia5(Bits& r, const char* alpha, int lo, int hi) {
    const int na = (int)std::strlen(alpha);
    std::string sorted(alpha); std::sort(sorted.begin(), sorted.end());
    const int b = bitsFor(na);
    const bool direct = (unsigned char)sorted.back() < (1 << b);
    const int len = (int)cint(r, lo, hi);
    std::string s;
    for (int i = 0; i < len && !r.bad; i++) {
        const int v = (int)r.get(b);
        if (direct) { if (sorted.find((char)v) == std::string::npos) r.bad = true; else s += (char)v; }
        else { if (v >= na) r.bad = true; else s += sorted[(size_t)v]; }
    }
    return s;
}
constexpr const char* kCallAlpha = "-/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
constexpr const char* kNameAlpha = "abcdefghijklmnopqrstuvwxyz0123456789-";
constexpr const char* kStrAlpha = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_ +/=-.";

std::string num(double v) { char b[40]; snprintf(b, sizeof b, "%.10g", v); return b; }
std::string hexOf(const std::vector<uint8_t>& v) { std::string s; char b[3]; for (uint8_t x : v) { snprintf(b, sizeof b, "%02X", x); s += b; } return s; }

void sensors(Bits& r, Packet& k) {
    const int cnt = (int)cint(r, 1, 4);
    for (int i = 1; i <= cnt && !r.bad; i++) {
        const bool hasName = r.get(1), hasVal = r.get(1);
        const std::string name = hasName ? ia5(r, kNameAlpha, 1, 20) : "extra" + std::to_string(i);
        if (!hasVal) { if (hasName) k.custom.push_back({name, ""}); continue; }
        const int ch = (int)r.get(2);
        std::string v;
        if (ch == 0) v = ia5(r, kStrAlpha, 0, 255);
        else if (ch == 1 || ch == 2) {
            const int m = (int)cint(r, 1, 4);
            for (int j = 0; j < m && !r.bad; j++) v += (j ? " " : "") + (ch == 1 ? std::to_string(uncInt(r)) : num(real(r)));
        } else for (int j = 0; j < 8; j++) v += r.get(1) ? '1' : '0';
        k.custom.push_back({name, v});
    }
}
} // namespace

bool decodeV3Uper(const uint8_t* p, int n, Packet& out) {
    Bits r(p, n);
    Packet k;
    k.kind = 3; k.payloadId = -1;
    const bool ext = r.get(1);
    bool opt[11];
    for (bool& o : opt) o = r.get(1);
    k.callsign = ia5(r, kCallAlpha, 1, 15);
    k.seq = (uint32_t)cint(r, 0, 65535);
    const int tod = (int)cint(r, -1, 86400);
    k.lat = (double)cint(r, -9000000, 9000000) / 1e5;
    k.lon = (double)cint(r, -18000000, 18000000) / 1e5;
    const int alt = (int)cint(r, -1000, 50000);
    k.altM = alt;
    if (r.bad || k.callsign.empty()) return false;
    // the schema allows -1 (unknown) .. 86400; the reference record sends 86400
    if (tod >= 0 && tod < 86400) { k.hour = tod / 3600; k.minute = tod / 60 % 60; k.second = tod % 60; }
    if (opt[0]) sensors(r, k);
    if (opt[1]) k.speedKmh = (int)cint(r, 0, 512);
    if (opt[2]) k.sats = (int)cint(r, 0, 31);
    if (opt[3]) k.custom.push_back({"ascent_rate", num((double)cint(r, -32767, 32767) / 100.0)});
    if (opt[4]) k.custom.push_back({"pressure_hPa", num((double)cint(r, 0, 12000) / 10.0)});
    if (opt[5]) {
        static const char* nm[4] = {"temp_internal", "temp_external", "temp_custom1", "temp_custom2"};
        bool has[4]; for (bool& h : has) h = r.get(1);
        for (int i = 0; i < 4; i++) if (has[i]) {
            const int v = (int)cint(r, -1023, 1023);
            if (i == 0) k.tempC = (int)std::lround(v / 10.0); else k.custom.push_back({nm[i], num(v / 10.0)});
        }
    }
    if (opt[6]) k.custom.push_back({"humidity", std::to_string(cint(r, 0, 100))});
    if (opt[7]) {
        static const char* nm[4] = {"battery_mV", "solar_mV", "custom1_mV", "custom2_mV"};
        bool has[4]; for (bool& h : has) h = r.get(1);
        for (int i = 0; i < 4; i++) if (has[i]) {
            const int v = (int)cint(r, 0, 16383);
            if (i == 0) k.battV = v / 1000.0; else k.custom.push_back({nm[i], std::to_string(v)});
        }
    }
    if (opt[8]) {
        const int m = (int)cint(r, 1, 8);
        std::string v;
        for (int j = 0; j < m && !r.bad; j++) v += (j ? " " : "") + std::to_string(uncInt(r));
        k.custom.push_back({"counts", v});
    }
    if (opt[9]) {
        static const char* st[6] = {"psmNotActive", "enabled", "acquisition", "tracking", "optimised", "inactive"};
        const int v = (int)r.get(3);
        if (v > 5) r.bad = true; else k.custom.push_back({"gnss_power_save", st[v]});
    }
    if (opt[10]) {
        const int m = (int)cint(r, 0, 255);
        std::vector<uint8_t> d((size_t)m);
        for (auto& b : d) b = (uint8_t)r.get(8);
        k.custom.push_back({"custom_data", hexOf(d)});
    }
    if (ext && !r.bad) {   // extension additions: only "via" is defined; read its value, skip the rest
        if (r.get(1)) r.bad = true;
        else {
            const int na = (int)r.get(6) + 1;
            std::vector<bool> has;
            for (int i = 0; i < na; i++) has.push_back(r.get(1));
            for (int i = 0; i < na && !r.bad; i++) if (has[(size_t)i]) {
                const int m = lenDet(r), at = r.pos;
                if (i == 0 && m >= 1) k.custom.push_back({"via", std::to_string(r.get(3))});
                r.pos = at + m * 8;
            }
        }
    }
    if (r.bad) return false;
    out = std::move(k);
    return true;
}

bool parseV3(const uint8_t* p, int n, Packet& out) {
    if (n < 3 || n > kV3MaxBytes) return false;
    if (crc16(p + 2, (size_t)n - 2) != (uint16_t)(p[0] | (p[1] << 8))) return false;
    if (!decodeV3Uper(p + 2, n - 2, out)) return false;
    out.raw.assign(p, p + n);
    out.sentence = buildSentence(out);
    return true;
}

bool parseFrame(const uint8_t* p, int n, const Tables& t, Packet& out) {
    if (n == kV1Bytes) return parseBinary(p, n, t, out);
    if (n == kV2Bytes && parseBinary(p, n, t, out)) return true;
    for (int s : kV3Sizes) if (s == n) return parseV3(p, n, out);
    return false;
}

namespace {
struct Writer {
    std::vector<uint8_t> d; int pos = 0;
    void put(uint32_t v, int k) {
        for (int i = k - 1; i >= 0; i--, pos++) {
            if ((pos & 7) == 0) d.push_back(0);
            if ((v >> i) & 1) d.back() |= uint8_t(0x80 >> (pos & 7));
        }
    }
    void cint(int64_t v, int64_t lo, int64_t hi) { put((uint32_t)(v - lo), bitsFor(hi - lo + 1)); }
    void ia5(const std::string& s, const char* alpha, int lo, int hi) {
        std::string sorted(alpha); std::sort(sorted.begin(), sorted.end());
        const int b = bitsFor((int)sorted.size());
        const bool direct = (unsigned char)sorted.back() < (1 << b);
        cint((int)s.size(), lo, hi);
        for (char c : s) put(direct ? (uint32_t)(unsigned char)c : (uint32_t)sorted.find(c), b);
    }
};
} // namespace

std::vector<uint8_t> encodeV3Uper(const Packet& p) {
    for (char c : p.callsign) if (!std::strchr(kCallAlpha, c)) return {};
    if (p.callsign.empty() || p.callsign.size() > 15) return {};
    Writer w;
    const bool temp = p.tempC > -128, batt = p.battV >= 0;
    w.put(0, 1);   // no extension additions
    const bool opt[11] = {false, p.speedKmh >= 0, p.sats >= 0, false, false, temp, false, batt, false, false, false};
    for (bool o : opt) w.put(o, 1);
    w.ia5(p.callsign, kCallAlpha, 1, 15);
    w.cint(p.seq & 0xFFFF, 0, 65535);
    w.cint(p.hour * 3600 + p.minute * 60 + p.second, -1, 86400);
    w.cint(std::llround(p.lat * 1e5), -9000000, 9000000);
    w.cint(std::llround(p.lon * 1e5), -18000000, 18000000);
    w.cint(std::llround(p.altM), -1000, 50000);
    if (opt[1]) w.cint(p.speedKmh, 0, 512);
    if (opt[2]) w.cint(p.sats, 0, 31);
    if (opt[5]) { w.put(0x8, 4); w.cint(p.tempC * 10, -1023, 1023); }
    if (opt[7]) { w.put(0x8, 4); w.cint(std::llround(p.battV * 1000), 0, 16383); }
    return w.d;
}

std::vector<uint8_t> buildV3(const Packet& p, int frameLen) {
    const auto u = encodeV3Uper(p);
    if (u.empty() || (int)u.size() > frameLen - 2) return {};
    std::vector<uint8_t> f((size_t)frameLen, 0);
    std::memcpy(f.data() + 2, u.data(), u.size());
    const uint16_t c = crc16(f.data() + 2, (size_t)frameLen - 2);
    f[0] = uint8_t(c); f[1] = uint8_t(c >> 8);
    return f;
}

} // namespace dect2::horus
