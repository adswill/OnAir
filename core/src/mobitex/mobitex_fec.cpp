// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/mobitex/mobitex_fec.h"

namespace dect2::mobitex {

namespace {

inline int par(uint32_t v) { v ^= v >> 16; v ^= v >> 8; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return (int)(v & 1u); }

const uint8_t kFec8[4] = {0xEC, 0xD3, 0xBA, 0x75};
const uint16_t kFec12[4] = {0xEC8, 0xD34, 0xBA2, 0x751};

uint16_t crcRefl(const uint8_t* d, size_t n, uint16_t init) {
    uint16_t c = init;
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
    }
    return c;
}

} // namespace

int encode12(uint8_t m) {
    int fec = 0;
    for (int i = 0; i < 4; i++) fec |= par(m & kFec8[i]) << (3 - i);
    return (m << 4) | fec;
}

int decode12(int cw, uint8_t& m) {
    int syn = 0;
    for (int i = 0; i < 4; i++) syn |= par((uint32_t)(cw & kFec12[i])) << (3 - i);
    if (syn == 0) { m = (uint8_t)(cw >> 4); return 0; }
    for (int pos = 0; pos < 12; pos++) {
        int s = 0;
        for (int i = 0; i < 4; i++) s |= par((uint32_t)((1 << pos) & kFec12[i])) << (3 - i);
        if (s == syn) { m = (uint8_t)((cw ^ (1 << pos)) >> 4); return 1; }
    }
    m = (uint8_t)(cw >> 4);
    return 2;
}

int interleaveIndex(int i) { return (i % 12) * 20 + i / 12; }   // np.arange(240).reshape(12, 20).T.ravel()

uint16_t crc16X25(const uint8_t* d, size_t n) { return (uint16_t)(crcRefl(d, n, 0xFFFF) ^ 0xFFFF); }

uint16_t crc16Xmodem(const uint8_t* d, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint16_t)(d[i] << 8);
        for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

} // namespace dect2::mobitex
