// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Direct message crypto of Meshtastic (PKI) and MeshCore; sources and rules in dect2/mesh/mesh_dm.h.
#include "dect2/mesh/mesh_dm.h"
#include "dect2/mesh/mesh_crypto.h"
#include <cstring>

namespace dect2 {
namespace meshdm {

using namespace meshcrypto;

namespace {

// AES-CCM, RFC 3610 with L = 2 (13 byte nonce) and M = 8, no associated data (aes_ccm_ae / aes_ccm_ad of the firmware).
void ccmCtrBlock(uint8_t a[16], const uint8_t nonce[13], uint16_t i) {
    a[0] = 1;                                           // L - 1
    std::memcpy(a + 1, nonce, 13);
    a[14] = (uint8_t)(i >> 8);
    a[15] = (uint8_t)i;
}

void ccmTag(const Aes& aes, const uint8_t nonce[13], const uint8_t* msg, size_t n, uint8_t tag[8]) {
    uint8_t x[16] = {}, b[16];
    b[0] = (uint8_t)(((8 - 2) / 2) << 3 | 1);           // no AAD, M = 8, L = 2
    std::memcpy(b + 1, nonce, 13);
    b[14] = (uint8_t)(n >> 8);
    b[15] = (uint8_t)n;
    aes.encryptBlock(b, x);
    for (size_t off = 0; off < n; off += 16) {
        uint8_t blk[16] = {};
        std::memcpy(blk, msg + off, n - off < 16 ? n - off : 16);
        for (int i = 0; i < 16; i++) x[i] ^= blk[i];
        aes.encryptBlock(x, x);
    }
    uint8_t a[16], s[16];
    ccmCtrBlock(a, nonce, 0);
    aes.encryptBlock(a, s);
    for (int i = 0; i < 8; i++) tag[i] = x[i] ^ s[i];
}

void ccmCtr(const Aes& aes, const uint8_t nonce[13], uint8_t* data, size_t n) {
    for (size_t off = 0, i = 1; off < n; off += 16, i++) {
        uint8_t a[16], s[16];
        ccmCtrBlock(a, nonce, (uint16_t)i);
        aes.encryptBlock(a, s);
        for (size_t k = 0; k < 16 && off + k < n; k++) data[off + k] ^= s[k];
    }
}

void meshtasticNonce(uint8_t nonce[13], uint32_t from, uint32_t id, uint32_t extra) {   // CryptoEngine::initNonce
    std::memset(nonce, 0, 13);
    for (int i = 0; i < 4; i++) { nonce[i] = (uint8_t)(id >> (8 * i)); nonce[8 + i] = (uint8_t)(from >> (8 * i)); }
    if (extra) for (int i = 0; i < 4; i++) nonce[4 + i] = (uint8_t)(extra >> (8 * i));
}

bool sharedKey(const uint8_t priv[32], const uint8_t pub[32], Aes& aes) {
    uint8_t dh[32], key[32];
    x25519(dh, priv, pub);
    sha256(dh, 32, key);
    return aes.setKey(key, 32);
}

} // namespace

Key32 x25519Public(const uint8_t priv[32]) {
    uint8_t base[32] = {9};
    Key32 out;
    x25519(out.data(), priv, base);
    return out;
}

bool meshtasticPkiDecrypt(const uint8_t priv[32], const uint8_t senderPub[32], uint32_t from, uint32_t id, const uint8_t* in, size_t n,
                          std::vector<uint8_t>& plain) {
    if (n <= 12) return false;                          // MESHTASTIC_PKC_OVERHEAD
    const size_t m = n - 12;
    uint32_t extra = 0;
    for (int i = 0; i < 4; i++) extra |= (uint32_t)in[m + 8 + i] << (8 * i);
    Aes aes;
    if (!sharedKey(priv, senderPub, aes)) return false;
    uint8_t nonce[13];
    meshtasticNonce(nonce, from, id, extra);
    plain.assign(in, in + m);
    ccmCtr(aes, nonce, plain.data(), m);
    uint8_t tag[8];
    ccmTag(aes, nonce, plain.data(), m, tag);
    if (std::memcmp(tag, in + m, 8) != 0) { plain.clear(); return false; }
    return true;
}

std::vector<uint8_t> meshtasticPkiEncrypt(const uint8_t priv[32], const uint8_t recipientPub[32], uint32_t from, uint32_t id, uint32_t extra,
                                          const uint8_t* plain, size_t n) {
    std::vector<uint8_t> out;
    Aes aes;
    if (!sharedKey(priv, recipientPub, aes)) return out;
    uint8_t nonce[13], tag[8];
    meshtasticNonce(nonce, from, id, extra);
    ccmTag(aes, nonce, plain, n, tag);
    out.assign(plain, plain + n);
    ccmCtr(aes, nonce, out.data(), n);
    out.insert(out.end(), tag, tag + 8);
    for (int i = 0; i < 4; i++) out.push_back((uint8_t)(extra >> (8 * i)));
    return out;
}

bool meshcoreExpandPrivate(const std::vector<uint8_t>& key, uint8_t prv[64]) {
    if (key.size() == 64) { std::memcpy(prv, key.data(), 64); return true; }
    if (key.size() == 32) { ed25519ExpandSeed(key.data(), prv); return true; }
    return false;
}

bool meshcoreDmDecrypt(const uint8_t prv[64], const uint8_t senderPub[32], const uint8_t* src, size_t n, std::vector<uint8_t>& plain) {
    if (n <= 2 || (n - 2) % 16 != 0) return false;      // Utils::MACThenDecrypt
    uint8_t secret[32];
    ed25519KeyExchange(secret, senderPub, prv);
    uint8_t mac[32];
    hmacSha256(secret, 32, src + 2, n - 2, mac);
    if (std::memcmp(mac, src, 2) != 0) return false;
    plain = aesEcbDecrypt(secret, 16, src + 2, n - 2);
    return !plain.empty();
}

std::vector<uint8_t> meshcoreDmEncrypt(const uint8_t prv[64], const uint8_t recipientPub[32], const uint8_t* plain, size_t n) {
    uint8_t secret[32];
    ed25519KeyExchange(secret, recipientPub, prv);
    const std::vector<uint8_t> ct = aesEcbEncrypt(secret, 16, plain, n);
    uint8_t mac[32];
    hmacSha256(secret, 32, ct.data(), ct.size(), mac);
    std::vector<uint8_t> out(mac, mac + 2);
    out.insert(out.end(), ct.begin(), ct.end());
    return out;
}

} // namespace meshdm
} // namespace dect2
