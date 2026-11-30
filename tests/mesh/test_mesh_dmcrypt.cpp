// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Direct messages: a Meshtastic PKI DM and a MeshCore DM encrypted here with known key pairs decrypt with the right user key and are
// refused with a wrong key. Display fields come from hand-built packets.
#include "dect2/mesh/mesh_crypto.h"
#include "dect2/mesh/mesh_dm.h"
#include "dect2/mesh/mesh_proto.h"
#include "dect2/voicekeys/voice_keys.h"
#include <cstdio>
#include <cstring>
using namespace dect2;
using namespace dect2::voicekeys;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void setKey(Protocol p, const std::vector<uint8_t>& key, const char* name) {
    VoiceKey k;
    k.name = name; k.protocol = p; k.algorithm = Algorithm::MeshPrivKey; k.key = key;
    store().setAll({k});
    store().setLegalAccepted(true);
}

int main() {
    // RFC 7748 section 6.1 pins x25519
    std::vector<uint8_t> ap, bp, want, ex;
    meshcrypto::hexDecode("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", ap);
    meshcrypto::hexDecode("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bp);
    meshcrypto::hexDecode("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", want);
    meshcrypto::hexDecode("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", ex);
    const meshdm::Key32 pa = meshdm::x25519Public(ap.data());
    CHECK(std::memcmp(pa.data(), want.data(), 32) == 0, "RFC 7748 alice public");
    uint8_t sh[32];
    meshcrypto::x25519(sh, ap.data(), meshdm::x25519Public(bp.data()).data());
    CHECK(std::memcmp(sh, ex.data(), 32) == 0, "RFC 7748 shared secret");

    // ---- Meshtastic PKI ----
    const uint32_t A = 0x11223344, B = 0x55667788, id = 0x0A0B0C0D;
    std::vector<uint8_t> privA(32, 0x41), privB(32, 0x42), privC(32, 0x43);
    const meshdm::Key32 pubA = meshdm::x25519Public(privA.data());
    const meshdm::Key32 pubB = meshdm::x25519Public(privB.data());
    const std::vector<uint8_t> data = meshtasticData(1, std::vector<uint8_t>{'h', 'i', ' ', 'b'});
    for (uint32_t extra : {0u, 0xCAFEF00Du}) {
        const std::vector<uint8_t> c = meshdm::meshtasticPkiEncrypt(privA.data(), pubB.data(), A, id, extra, data.data(), data.size());
        std::vector<uint8_t> out;
        CHECK(meshdm::meshtasticPkiDecrypt(privB.data(), pubA.data(), A, id, c.data(), c.size(), out) && out == data, "pki round trip %x", extra);
        CHECK(!meshdm::meshtasticPkiDecrypt(privC.data(), pubA.data(), A, id, c.data(), c.size(), out), "pki wrong key refused");
    }
    std::vector<uint8_t> pkt;
    auto le = [&](uint32_t v) { for (int i = 0; i < 4; i++) pkt.push_back((uint8_t)(v >> (8 * i))); };
    le(B); le(A); le(id);
    pkt.push_back((uint8_t)(3 | 8 | (3 << 5)));        // hop limit 3, want ack, hop start 3
    pkt.push_back(0); pkt.push_back(0); pkt.push_back(0x44);   // channel byte 0 (PKI), next hop, relay
    const std::vector<uint8_t> ct = meshdm::meshtasticPkiEncrypt(privA.data(), pubB.data(), A, id, 0x1234, data.data(), data.size());
    pkt.insert(pkt.end(), ct.begin(), ct.end());

    MeshProto proto;
    proto.addMeshtasticNodeKey(A, pubA.data());
    setKey(Protocol::Meshtastic, privB, "node B");
    MeshDecodeResult r = proto.decodeMeshtastic(pkt.data(), pkt.size(), MeshRadioInfo{});
    CHECK(r.ok && r.packet.decrypted && r.packet.pki && r.packet.dm, "pki dm decrypted");
    CHECK(r.messages.size() == 1 && r.messages[0].text == "hi b", "pki text");
    CHECK(r.packet.from == "!11223344" && r.packet.to == "!55667788" && r.packet.packetId == id, "pki ids");
    CHECK(r.packet.hopLimit == 3 && r.packet.hopStart == 3 && r.packet.wantAck && r.packet.relayNode == 0x44, "pki hops and flags");
    CHECK(r.packet.payloadLen == ct.size() && r.packet.dmKey == "node B", "pki payload length and key name");
    setKey(Protocol::Meshtastic, privC, "node C");      // G3: the wrong key must not decrypt
    r = proto.decodeMeshtastic(pkt.data(), pkt.size(), MeshRadioInfo{});
    CHECK(!r.packet.decrypted && r.messages.empty(), "G3 meshtastic wrong key does not decrypt");
    CHECK(r.packet.dmFor == "encrypted for !55667788", "label: %s", r.packet.dmFor.c_str());
    store().clear();
    r = proto.decodeMeshtastic(pkt.data(), pkt.size(), MeshRadioInfo{});
    CHECK(!r.packet.decrypted, "no key: stays encrypted");

    // ---- MeshCore ----
    uint8_t seedA[32], pubAmc[32], seedB[32], pubBmc[32], seedC[32], pubCmc[32];
    meshcoreNodeKeys(MeshCoreNode{1, "A"}, seedA, pubAmc);
    meshcoreNodeKeys(MeshCoreNode{2, "B"}, seedB, pubBmc);
    meshcoreNodeKeys(MeshCoreNode{3, "C"}, seedC, pubCmc);
    uint8_t prvA[64], prvC[64];
    meshcrypto::ed25519ExpandSeed(seedA, prvA);
    meshcrypto::ed25519ExpandSeed(seedC, prvC);
    uint8_t prvB[64];
    meshcrypto::ed25519ExpandSeed(seedB, prvB);
    const std::vector<uint8_t> plain{1, 2, 3, 4, 0, 'y', 'o', 0, 0, 0, 0, 0, 0, 0, 0, 0};   // time, flags, "yo", zero padded
    const std::vector<uint8_t> enc = meshdm::meshcoreDmEncrypt(prvA, pubBmc, plain.data(), plain.size());
    std::vector<uint8_t> back;
    CHECK(meshdm::meshcoreDmDecrypt(prvB, pubAmc, enc.data(), enc.size(), back) && back == plain, "meshcore round trip");
    CHECK(!meshdm::meshcoreDmDecrypt(prvC, pubAmc, enc.data(), enc.size(), back), "meshcore wrong key refused");
    std::vector<uint8_t> mc{(uint8_t)((2 << 2) | 1), 2, 0xAA, 0xBB, pubBmc[0], pubAmc[0]};   // TXT_MSG, flood, two path hashes
    mc.insert(mc.end(), enc.begin(), enc.end());
    proto.addMeshCoreNodeKey(pubAmc);
    setKey(Protocol::MeshCore, std::vector<uint8_t>(seedB, seedB + 32), "mc B");
    r = proto.decodeMeshCore(mc.data(), mc.size(), MeshRadioInfo{});
    CHECK(r.packet.decrypted && r.packet.dm && r.messages.size() == 1 && r.messages[0].text == "yo", "meshcore dm decrypted");
    CHECK(r.packet.routeType == 1 && r.packet.pathHashCount == 2 && r.packet.srcHash.size() == 2 && r.packet.dstHash.size() == 2, "meshcore fields");
    setKey(Protocol::MeshCore, std::vector<uint8_t>(seedC, seedC + 32), "mc C");
    r = proto.decodeMeshCore(mc.data(), mc.size(), MeshRadioInfo{});
    CHECK(!r.packet.decrypted && r.messages.empty(), "G3 meshcore wrong key does not decrypt");
    store().clear();
    printf(fails ? "mesh_dm: %d FAILED\n" : "mesh_dm: ok\n", fails);
    return fails ? 1 : 0;
}
