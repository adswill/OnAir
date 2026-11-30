// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Direct messages (DMs) of Meshtastic 2.5+ (PKI) and MeshCore, decrypted ONLY with the user's own node private key imported in the Voice
// keys window (Protocol Meshtastic / MeshCore, Algorithm MeshPrivKey). There is no key search or recovery: a DM to any other node stays
// encrypted ("encrypted for <node>").
//
// Meshtastic PKI: meshtastic/firmware src/mesh/CryptoEngine.cpp (GPL-3.0-only, compatible): decryptCurve25519 / initNonce. The payload is
// ciphertext || 8 byte CCM tag || 4 byte extra nonce. Shared key = SHA-256(X25519(own private, sender public)). AES-256-CCM (RFC 3610, L = 2,
// M = 8, no associated data, 13 byte nonce) as in src/mesh/aes-ccm.cpp: nonce = packet id as 64 bit little endian, the sender node number at
// bytes 8..11, and the extra nonce (when not 0) over bytes 4..7.
// MeshCore: meshcore-dev/MeshCore src/Mesh.cpp onRecv (REQ / RESPONSE / TXT_MSG / PATH: dest hash, source hash, then MAC + data),
// src/helpers/BaseChatMesh.cpp, src/Identity.cpp calcSharedSecret = ed25519_key_exchange, src/Utils.cpp MACThenDecrypt (MIT).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dect2 {
namespace meshdm {

using Key32 = std::array<uint8_t, 32>;

// X25519 public key of a private key (base point 9)
Key32 x25519Public(const uint8_t priv[32]);

// Meshtastic PKI. in = ciphertext || tag(8) || extraNonce(4); false: too short or the tag does not match (wrong key).
bool meshtasticPkiDecrypt(const uint8_t priv[32], const uint8_t senderPub[32], uint32_t from, uint32_t packetId, const uint8_t* in, size_t n,
                          std::vector<uint8_t>& plain);
// the inverse, for the test signal and the tests (extraNonce 0 is allowed)
std::vector<uint8_t> meshtasticPkiEncrypt(const uint8_t priv[32], const uint8_t recipientPub[32], uint32_t from, uint32_t packetId,
                                          uint32_t extraNonce, const uint8_t* plain, size_t n);

// MeshCore: prv is the 64 byte private key (orlp layout); a 32 byte seed is expanded first by meshcoreExpandPrivate.
bool meshcoreExpandPrivate(const std::vector<uint8_t>& key, uint8_t prv[64]);   // 32 (seed) or 64 bytes; false: other length
// macAndData = 2 byte MAC + ciphertext (what follows the two hash bytes)
bool meshcoreDmDecrypt(const uint8_t prv[64], const uint8_t senderPub[32], const uint8_t* macAndData, size_t n, std::vector<uint8_t>& plain);
std::vector<uint8_t> meshcoreDmEncrypt(const uint8_t prv[64], const uint8_t recipientPub[32], const uint8_t* plain, size_t n);   // MAC + ciphertext

} // namespace meshdm
} // namespace dect2
