// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mobitex frame hunter (dect2/mobitex/mobitex_rx.h): frames built with the same layout, 2 % random errors on the coded bits,
// the sync word learned from three frames, every block CRC checked.
#include "dect2/mobitex/mobitex_fec.h"
#include "dect2/mobitex/mobitex_rx.h"
#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>
#include "../common/test_util.h"

using namespace dect2::mobitex;

namespace {

constexpr uint16_t kSync = 0xA5C3;

void pushBits(std::vector<uint8_t>& out, uint32_t v, int n) {
    for (int k = n - 1; k >= 0; k--) out.push_back((uint8_t)((v >> k) & 1));
}

// one frame: 16 alternating preamble bits, sync, header (3 Hamming words), blocks (18 data bytes + CRC-16 each)
std::vector<uint8_t> encodeFrame(uint8_t base, uint8_t control, const std::vector<std::vector<uint8_t>>& blocks,
                                 std::mt19937& rng, double errRate) {
    std::vector<uint8_t> bits;
    for (int i = 0; i < 16; i++) bits.push_back((uint8_t)(i & 1));
    pushBits(bits, kSync, 16);

    std::bernoulli_distribution flip(errRate);
    std::vector<uint8_t> coded;
    pushBits(coded, (uint32_t)encode12(base), 12);
    pushBits(coded, (uint32_t)encode12(control), 12);
    pushBits(coded, (uint32_t)encode12((uint8_t)blocks.size()), 12);

    for (const auto& blk : blocks) {
        std::vector<uint8_t> d(blk);
        d.resize(18, 0);
        const uint16_t crc = crc16X25(d.data(), 18);
        d.push_back((uint8_t)(crc >> 8));
        d.push_back((uint8_t)crc);
        std::vector<uint8_t> y;                       // 30 bytes of Hamming words, MSB first
        for (size_t i = 0; i < 20; i += 2) {
            const int w0 = encode12(d[i]), w1 = encode12(d[i + 1]);
            pushBits(y, (uint32_t)(w0 >> 4), 8);
            pushBits(y, (uint32_t)(((w0 & 0xF) << 4) | (w1 >> 8)), 8);
            pushBits(y, (uint32_t)(w1 & 0xFF), 8);
        }
        std::vector<uint8_t> tx(240);
        for (int i = 0; i < 240; i++) tx[(size_t)interleaveIndex(i)] = y[(size_t)i];
        coded.insert(coded.end(), tx.begin(), tx.end());
    }
    for (uint8_t& b : coded) if (flip(rng)) b ^= 1;
    bits.insert(bits.end(), coded.begin(), coded.end());
    return bits;
}

} // namespace

int main() {
    std::mt19937 rng(4949);
    std::uniform_int_distribution<int> byteDist(0, 255);
    std::uniform_int_distribution<int> bitDist(0, 1);

    std::vector<uint8_t> stream;
    for (int i = 0; i < 300; i++) stream.push_back((uint8_t)bitDist(rng));

    const int kFrames = 3, kBlocks = 3;
    std::vector<std::vector<uint8_t>> sentData;   // per frame: 3 blocks x 18 bytes, concatenated
    for (int f = 0; f < kFrames; f++) {
        std::vector<std::vector<uint8_t>> blocks;
        std::vector<uint8_t> flat;
        for (int b = 0; b < kBlocks; b++) {
            std::vector<uint8_t> d(18);
            for (auto& x : d) x = (uint8_t)byteDist(rng);
            blocks.push_back(d);
            flat.insert(flat.end(), d.begin(), d.end());
        }
        sentData.push_back(flat);
        const auto fr = encodeFrame((uint8_t)(0x40 + f), (uint8_t)(0x20 + f), blocks, rng, 0.02);
        stream.insert(stream.end(), fr.begin(), fr.end());
        for (int i = 0; i < 100; i++) stream.push_back((uint8_t)bitDist(rng));
    }

    std::vector<MobitexFrame> got;
    MobitexRx rx([&](const MobitexFrame& fr) { got.push_back(fr); });
    for (uint8_t b : stream) rx.pushBit(b);

    const auto syncs = rx.syncs();
    CHECK(std::find(syncs.begin(), syncs.end(), kSync) != syncs.end(), "sync 0xA5C3 learned from %d frames (%zu syncs)", kFrames, syncs.size());
    CHECK(got.size() == (size_t)kFrames, "frames decoded %zu of %d", got.size(), kFrames);
    for (size_t i = 0; i < got.size() && i < (size_t)kFrames; i++) {
        const MobitexFrame& f = got[i];
        printf("    frame %zu: sync %04X base %02X control %02X blocks %d crc ok %d\n", i, f.sync, f.base, f.control, f.blocks, f.crcOk);
        CHECK(f.sync == kSync, "frame %zu sync %04X", i, f.sync);
        CHECK(f.base == (uint8_t)(0x40 + i) && f.control == (uint8_t)(0x20 + i) && f.blocks == kBlocks, "frame %zu header", i);
        CHECK(f.crcOk == kBlocks, "frame %zu: %d of %d blocks CRC ok", i, f.crcOk, kBlocks);
        CHECK(f.data == sentData[i], "frame %zu data equal", i);
    }
    return testSummary("mobitex_rx");
}
