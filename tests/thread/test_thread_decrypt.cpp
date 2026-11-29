// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thread link-layer decryption with a user key: a frame encrypted here (CCM* level 5, key index 3, derived MAC key) is read back, a wrong key is refused.
#include "dect2/thread/thread_proto.h"
#include "dect2/zigbee/zigbee_proto.h"
#include "dect2/mesh/mesh_crypto.h"
#include "dect2/voicekeys/net_crypto.h"
#include <cstdio>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    uint8_t master[16]; for (int i = 0; i < 16; i++) master[i] = (uint8_t)(0x10 + i);
    const std::vector<uint8_t> plainPl = {0x7A, 0x33, 0x3A, 0xF0, 0xB1, 0xF0, 0xB3, 0x11, 0x22, 0x33};
    const uint8_t aux[6] = {0x0D, 0x78, 0x56, 0x34, 0x12, 0x03};   // level 5, key id mode 1, counter 0x12345678, key index 3
    auto build = [&](const std::vector<uint8_t>& body) {
        zigbee::MacBuild b; b.type = zigbee::Data; b.srcMode = 3; b.srcExt = 0x0011223344556677ULL; b.destPan = 0xFFFF; b.destShort = 0xFFFF; b.secured = true;
        b.payload.assign(aux, aux + 6); b.payload.insert(b.payload.end(), body.begin(), body.end());
        return zigbee::buildMac(b);
    };
    const auto probe = build(std::vector<uint8_t>(plainPl.size() + 4, 0));
    const zigbee::Frame z0 = zigbee::parse(probe.data(), probe.size());
    CHECK(z0.ok && z0.secLevel == 5 && z0.srcMode == 3 && z0.payloadLen == plainPl.size(), "probe parse: ok %d level %d src %d len %zu", z0.ok, z0.secLevel, z0.srcMode, z0.payloadLen);
    uint8_t nonce[13];
    for (int i = 0; i < 8; i++) nonce[i] = (uint8_t)(0x0011223344556677ULL >> (56 - 8 * i));
    nonce[8] = 0x12; nonce[9] = 0x34; nonce[10] = 0x56; nonce[11] = 0x78; nonce[12] = 5;
    const uint8_t msg[10] = {0, 0, 0, 2, 'T', 'h', 'r', 'e', 'a', 'd'};
    uint8_t h[32];
    meshcrypto::hmacSha256(master, 16, msg, 10, h);
    const auto ct = voicekeys::ccmStarEncrypt(h + 16, nonce, probe.data(), z0.payloadAt, plainPl.data(), plainPl.size(), 4);
    const auto frame = build(ct);
    const zigbee::Frame z = zigbee::parse(frame.data(), frame.size());
    std::vector<uint8_t> out;
    CHECK(thread::decryptMac(z, frame.data(), frame.size(), master, out) && out == plainPl, "decrypt with the right key");
    uint8_t wrong[16]; for (int i = 0; i < 16; i++) wrong[i] = (uint8_t)i;
    CHECK(!thread::decryptMac(z, frame.data(), frame.size(), wrong, out), "wrong key refused");
    auto bad = frame; bad[z.payloadAt + 1] ^= 1;
    CHECK(!thread::decryptMac(zigbee::parse(bad.data(), bad.size()), bad.data(), bad.size(), master, out), "tampered frame refused");
    return testSummary("thread_decrypt");
}
