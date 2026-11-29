// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Frame layout, whitening pattern, seed and payload layout: see p3i_proto.h (public SoftRF source, Linar Yusupov, GPL-3.0-or-later).
#include "dect2/p3i/p3i_proto.h"
#include <cmath>
#include <cstring>

namespace dect2::p3i {

namespace {
const uint8_t kWhite[58] = {0x05, 0xb4, 0x05, 0xae, 0x14, 0xda, 0xbf, 0x83, 0xc4, 0x04, 0xb2, 0x04, 0xd6, 0x4d, 0x87, 0xe2, 0x01, 0xa3, 0x26,
    0xac, 0xbb, 0x63, 0xf1, 0x01, 0xca, 0x07, 0xbd, 0xaf, 0x60, 0xc8, 0x12, 0xed, 0x04, 0xbc, 0xf6, 0x12, 0x2c, 0x01, 0xd9, 0x04, 0xb1,
    0xd5, 0x03, 0xab, 0x06, 0xcf, 0x08, 0xe6, 0xf2, 0x07, 0xd0, 0x12, 0xc2, 0x09, 0x34, 0x20};
}

uint8_t crc8(const uint8_t* d, size_t n, uint8_t c) {
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
    }
    return c;
}

bool parsePayload(const uint8_t* p, Packet& o) {
    uint8_t x = 0;
    for (int i = 0; i < kPayload; i++) x ^= p[i];
    if (x != 0 || p[0] != '$') return false;
    float lon, lat;
    std::memcpy(&lon, p + 4, 4); std::memcpy(&lat, p + 8, 4);
    if (!std::isfinite(lon) || !std::isfinite(lat) || std::fabs(lat) > 90.f || std::fabs(lon) > 180.f) return false;
    o.icao = p[1] | (p[2] << 8) | (p[3] << 16);
    o.lat = lat; o.lon = lon;
    o.altM = p[12] | (p[13] << 8);
    o.trackDeg = p[14] | (p[15] << 8);
    std::memcpy(o.msd, p + 16, 4);
    o.speedKt = p[20] | (p[21] << 8);
    o.acType = p[22];
    return true;
}

void buildPayload(const Packet& in, uint8_t* p) {
    std::memset(p, 0, kPayload);
    p[0] = '$';
    p[1] = in.icao & 0xff; p[2] = (in.icao >> 8) & 0xff; p[3] = (in.icao >> 16) & 0xff;
    const float lon = (float)in.lon, lat = (float)in.lat;
    std::memcpy(p + 4, &lon, 4); std::memcpy(p + 8, &lat, 4);
    p[12] = in.altM & 0xff; p[13] = (in.altM >> 8) & 0xff;
    p[14] = in.trackDeg & 0xff; p[15] = (in.trackDeg >> 8) & 0xff;
    std::memcpy(p + 16, in.msd, 4);
    p[20] = in.speedKt & 0xff; p[21] = (in.speedKt >> 8) & 0xff;
    p[22] = (uint8_t)in.acType;
    uint8_t x = 0;
    for (int i = 0; i < kPayload - 1; i++) x ^= p[i];
    p[23] = x;
}

bool parseFrame(const uint8_t* f, Packet& o) {
    if (f[0] || f[1] || f[2] || f[3] || f[4] != kLen || f[5] != kSeed) return false;
    if (crc8(f + 6, kPayload) != f[6 + kPayload]) return false;
    uint8_t p[kPayload];
    for (int i = 0; i < kPayload; i++) p[i] = f[6 + i] ^ kWhite[i];
    return parsePayload(p, o);
}

void buildFrame(const Packet& in, uint8_t* f) {
    std::memset(f, 0, 4); f[4] = kLen; f[5] = kSeed;
    uint8_t p[kPayload];
    buildPayload(in, p);
    for (int i = 0; i < kPayload; i++) f[6 + i] = p[i] ^ kWhite[i];
    f[6 + kPayload] = crc8(f + 6, kPayload);
}

} // namespace dect2::p3i
