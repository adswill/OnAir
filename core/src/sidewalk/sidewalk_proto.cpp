// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Amazon Sidewalk sub-GHz FSK: frame coding, Link Layer headers, hopping sequence (see sidewalk.h).
#include "dect2/sidewalk/sidewalk.h"
#include <algorithm>
#include <cstdio>

namespace dect2 {
namespace sidewalk {

uint16_t crc16(const uint8_t* d, size_t n, int v) {
    uint16_t c = v == 1 ? 0xFFFF : v == 3 ? 0x1D0F : 0;
    for (size_t i = 0; i < n; i++) {
        if (v == 0) { c ^= d[i]; for (int k = 0; k < 8; k++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1); }
        else { c ^= (uint16_t)(d[i] << 8); for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1); }
    }
    return c;
}

void whiten(std::vector<uint8_t>& b, uint16_t seed) {
    uint16_t s = seed & 0x1FF;
    for (auto& x : b) {
        uint8_t w = 0;
        for (int i = 0; i < 8; i++) { w |= (uint8_t)((s & 1) << i); const uint16_t fb = (uint16_t)(((s >> 0) ^ (s >> 5)) & 1); s = (uint16_t)((s >> 1) | (fb << 8)); }
        x ^= w;
    }
}

static void putFcs(std::vector<uint8_t>& b, int v) {
    const uint16_t c = crc16(b.data(), b.size(), v);
    if (v == 0) { b.push_back(c & 0xFF); b.push_back(c >> 8); } else { b.push_back(c >> 8); b.push_back(c & 0xFF); }
}

std::vector<uint8_t> encodePhy(const PhyFrame& f) {
    std::vector<uint8_t> body = f.psdu;
    putFcs(body, f.crcVariant);
    const uint16_t phr = (uint16_t)((1u << 12) | ((f.whitened ? 1u : 0u) << 11) | (body.size() & 0x7FF));
    if (f.whitened) whiten(body, f.seed);
    std::vector<uint8_t> o(kPreambleBytes, 0x55);
    o.push_back(kSync >> 8); o.push_back(kSync & 0xFF);
    o.push_back(phr >> 8); o.push_back(phr & 0xFF);
    o.insert(o.end(), body.begin(), body.end());
    return o;
}

static uint64_t getBE(const std::vector<uint8_t>& d, size_t p, int n) { uint64_t v = 0; for (int i = 0; i < n && p + i < d.size(); i++) v = (v << 8) | d[p + i]; return v; }

// address field: 3 top bits of the first byte = size in bytes (1..5); the value is the low 5 bits of the first byte followed by the other bytes
static bool getAddr(const std::vector<uint8_t>& d, size_t& p, uint64_t& v) {
    if (p >= d.size()) return false;
    int n = d[p] >> 5; if (n < 1 || n > 5 || p + n > d.size()) return false;
    v = d[p] & 0x1F; for (int i = 1; i < n; i++) v = (v << 8) | d[p + i];
    p += n; return true;
}
static void putAddr(std::vector<uint8_t>& o, uint64_t v) {
    int n = 1; while (n < 5 && (v >> (5 + 8 * (n - 1)))) n++;
    o.push_back((uint8_t)((n << 5) | ((v >> (8 * (n - 1))) & 0x1F)));
    for (int i = n - 2; i >= 0; i--) o.push_back((uint8_t)(v >> (8 * i)));
}

MacInfo parseMac(const std::vector<uint8_t>& d) {
    MacInfo m;
    if (d.size() < 3) return m;
    m.type = d[0] >> 5; m.protVer = d[0] & 0xF;
    if (m.protVer != 4) return m;   // 0100 = Halo 2.0, the only version the spec names
    if (m.type == kBeacon) {   // hdr_ver(1) src(5) dst(5) status(1) power(1) seed(4) seq(2) auth/data(1+)
        if (d.size() < 1 + 1 + 5 + 5 + 1 + 1 + 4 + 2 + 1) return m;
        m.isBeacon = true; m.gwId = getBE(d, 2, 5); m.panId = getBE(d, 7, 5);
        m.cloudConn = (d[12] >> 5) & 3; m.loadInd = (d[12] >> 3) & 3; m.syncOnly = (d[12] >> 2) & 1;
        m.hopSeed = (uint32_t)getBE(d, 14, 4); m.hopSeq = (uint16_t)getBE(d, 18, 2);
        m.authTagLen = 4 * (1 + ((d[20] >> 5) & 3));
        m.ok = true; return m;
    }
    if (m.type < kData || m.type > kAck) return m;
    m.srcFmt = (d[1] >> 6) & 3; m.dstFmt = (d[1] >> 4) & 3; m.ackReq = (d[1] >> 2) & 1;
    size_t p = 2;
    if (m.srcFmt != 0 && !getAddr(d, p, m.src)) return m;
    if (m.dstFmt != 0 && !getAddr(d, p, m.dst)) return m;
    if (p >= d.size()) return m;
    int sn = 1 + (d[p] >> 6); if (sn > 3 || p + sn > d.size()) return m;
    m.seqNum = d[p] & 0x3F; for (int i = 1; i < sn; i++) m.seqNum = (m.seqNum << 8) | d[p + i];
    p += sn;
    m.payloadLen = d.size() - p; m.ok = true;
    return m;
}

std::vector<uint8_t> buildBeacon(uint64_t gw, uint64_t pan, uint32_t seed, uint16_t seq, int cloud, int load) {
    std::vector<uint8_t> o{(uint8_t)((kBeacon << 5) | 4), 0};
    for (int i = 4; i >= 0; i--) o.push_back((uint8_t)(gw >> (8 * i)));
    for (int i = 4; i >= 0; i--) o.push_back((uint8_t)(pan >> (8 * i)));
    o.push_back((uint8_t)((cloud << 5) | (load << 3)));
    o.push_back(0x44);   // power control
    for (int i = 3; i >= 0; i--) o.push_back((uint8_t)(seed >> (8 * i)));
    o.push_back(seq >> 8); o.push_back(seq & 0xFF);
    o.push_back(0); o.insert(o.end(), 4, 0xA5);   // no optional data, 4-byte authentication tag (opaque)
    return o;
}

std::vector<uint8_t> buildMessage(int type, uint64_t src, uint64_t dst, uint32_t seq, const std::vector<uint8_t>& nwk, bool ackReq) {
    std::vector<uint8_t> o{(uint8_t)((type << 5) | 4), (uint8_t)((1 << 6) | (1 << 4) | ((type != kAck) << 3) | ((ackReq ? 1 : 0) << 2))};
    // nwk_frame_ctrl sits in bit 3, ack_req in bit 2 (assumed packing)
    putAddr(o, src); putAddr(o, dst);
    int sn = seq < 64 ? 1 : seq < 16384 ? 2 : 3;
    o.push_back((uint8_t)(((sn - 1) << 6) | ((seq >> (8 * (sn - 1))) & 0x3F)));
    for (int i = sn - 2; i >= 0; i--) o.push_back((uint8_t)(seq >> (8 * i)));
    o.insert(o.end(), nwk.begin(), nwk.end());
    return o;
}

std::string describe(const MacInfo& m) {
    char b[160];
    if (!m.ok) return "unparsed";
    if (m.isBeacon) snprintf(b, sizeof b, "beacon gateway %010llX PAN %010llX hop seq %u", (unsigned long long)m.gwId, (unsigned long long)m.panId, m.hopSeq);
    else snprintf(b, sizeof b, "%s %s%llX -> %s%llX seq %u, %zu bytes (encrypted)", m.type == kAck ? "ack" : m.type == kNetData ? "network data" : "data",
                  m.srcFmt ? "" : "cloud ", (unsigned long long)m.src, m.dstFmt ? "" : "cloud ", (unsigned long long)m.dst, m.seqNum, m.payloadLen);
    return b;
}

std::vector<int> shuffledChannels(uint32_t seed, uint32_t seqId, int n) {
    uint16_t v = (uint16_t)(((seed >> 16) ^ (seed & 0xFFFF) ^ seqId) & 0xFFFF);
    if (!v) v = 0xACE1;
    std::vector<int> l(n);
    for (int i = 0; i < n; i++) l[i] = i;
    for (int i = 0; i < n; i++) {
        std::swap(l[v % n], l[i]);
        const uint16_t msb = (uint16_t)((v ^ (v >> 2) ^ (v >> 3) ^ (v >> 5)) & 1);
        v = (uint16_t)((v >> 1) | (msb << 15));
    }
    return l;
}
int beaconChannel(uint32_t seed, uint32_t hs, int n) { return shuffledChannels(seed, hs / n, n)[hs % n]; }

}  // namespace sidewalk
}  // namespace dect2
