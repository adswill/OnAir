// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_crypto.h"
#include "dect2/voicekeys/net_crypto.h"
#include <cstring>

namespace dect2 {
namespace auracast {

namespace {
void be32(uint32_t v, uint8_t o[4]) { o[0] = (uint8_t)(v >> 24); o[1] = (uint8_t)(v >> 16); o[2] = (uint8_t)(v >> 8); o[3] = (uint8_t)v; }
void rev16(const uint8_t in[16], uint8_t out[16]) { for (int i = 0; i < 16; i++) out[i] = in[15 - i]; }
}

bool broadcastCodeOctets(const std::string& t, uint8_t out[16]) {
    if (t.size() > 16) return false;
    std::memset(out, 0, 16);
    std::memcpy(out, t.data(), t.size());
    return true;
}

void h6(const uint8_t w[16], uint32_t keyId, uint8_t out[16]) { uint8_t m[4]; be32(keyId, m); voicekeys::cmac128(w, m, 4, out); }
void h7(const uint8_t salt[16], const uint8_t w[16], uint8_t out[16]) { voicekeys::cmac128(salt, w, 16, out); }
void h8(const uint8_t k[16], const uint8_t s[16], uint32_t keyId, uint8_t out[16]) {
    uint8_t ik[16]; voicekeys::cmac128(s, k, 16, ik);
    uint8_t m[4]; be32(keyId, m);
    voicekeys::cmac128(ik, m, 4, out);
}

void groupSessionKey(const uint8_t code[16], const uint8_t gskd[16], uint8_t gsk[16]) {
    uint8_t w[16], gskdBe[16], salt[16] = {}, igltk[16], gltk[16];
    rev16(code, w); rev16(gskd, gskdBe);
    salt[12] = 'B'; salt[13] = 'I'; salt[14] = 'G'; salt[15] = '1';
    h7(salt, w, igltk);
    h6(igltk, 0x42494732u, gltk);
    h8(gltk, gskdBe, 0x42494733u, gsk);
}

void bisNonce(uint64_t pc, const uint8_t giv[8], uint32_t aa, uint8_t n[13]) {
    n[0] = (uint8_t)pc; n[1] = (uint8_t)(pc >> 8); n[2] = (uint8_t)(pc >> 16); n[3] = (uint8_t)(pc >> 24);
    n[4] = (uint8_t)(((pc >> 32) & 0x7F) | 0x80);
    for (int i = 0; i < 8; i++) n[5 + i] = giv[i] ^ (i < 4 ? (uint8_t)(aa >> (8 * i)) : 0);
}

bool bisDecrypt(const uint8_t gsk[16], const uint8_t giv[8], uint32_t aa, uint64_t pc, uint8_t hdr0, const uint8_t* d, size_t n, std::vector<uint8_t>& plain) {
    plain.clear();
    if (n < 4) return false;
    uint8_t nonce[13]; bisNonce(pc, giv, aa, nonce);
    const uint8_t aad = hdr0 & 0xC3;             // CSSN and CSTF are masked
    return voicekeys::ccmStarDecrypt(gsk, nonce, &aad, 1, d, n - 4, 4, plain);
}

std::vector<uint8_t> bisEncrypt(const uint8_t gsk[16], const uint8_t giv[8], uint32_t aa, uint64_t pc, uint8_t hdr0, const std::vector<uint8_t>& plain) {
    uint8_t nonce[13]; bisNonce(pc, giv, aa, nonce);
    const uint8_t aad = hdr0 & 0xC3;
    return voicekeys::ccmStarEncrypt(gsk, nonce, &aad, 1, plain.data(), plain.size(), 4);
}

} // namespace auracast
} // namespace dect2
