// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Encrypted BIS (Core spec vol 6 part E 1.1 and 2): the Group Session Key from the Broadcast Code and the BIGInfo's GSKD (h7, h6, h8 over AES-CMAC), and the
// AES-CCM decryption of one BIS Data PDU (4 octet MIC). Only ever used with a Broadcast Code the user typed in; nothing here searches for codes.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace auracast {

// The Broadcast Code as 16 octets, first octet first: the UTF-8 bytes of the text, zero padded (spec vol 3 part C 3.2.6.1). false when longer than 16 octets.
bool broadcastCodeOctets(const std::string& text, uint8_t out[16]);
// Key functions on 128-bit integers written most significant octet first (the sample data's order)
void h8(const uint8_t k[16], const uint8_t s[16], uint32_t keyId, uint8_t out[16]);
void h7(const uint8_t salt[16], const uint8_t w[16], uint8_t out[16]);
void h6(const uint8_t w[16], uint32_t keyId, uint8_t out[16]);
// codeOctets: first octet first. gskd: as in the BIGInfo (first octet = least significant). gsk: the Group Session Key as the AES key (most significant octet first).
void groupSessionKey(const uint8_t codeOctets[16], const uint8_t gskd[16], uint8_t gsk[16]);
// The 13 octet CCM nonce of a BIS PDU: payload counter (39 bits), direction bit 1, GIV (as in the BIGInfo) with its low 32 bits XOR the access address.
void bisNonce(uint64_t payloadCounter, const uint8_t giv[8], uint32_t accessAddress, uint8_t nonce[13]);
// payloadAndMic: the PDU payload followed by its 4 octet MIC; hdr0: the first header octet. false when the MIC does not match.
bool bisDecrypt(const uint8_t gsk[16], const uint8_t giv[8], uint32_t accessAddress, uint64_t payloadCounter, uint8_t hdr0, const uint8_t* payloadAndMic, size_t n, std::vector<uint8_t>& plain);
// The inverse (test signals)
std::vector<uint8_t> bisEncrypt(const uint8_t gsk[16], const uint8_t giv[8], uint32_t accessAddress, uint64_t payloadCounter, uint8_t hdr0, const std::vector<uint8_t>& plain);

} // namespace auracast
} // namespace dect2
