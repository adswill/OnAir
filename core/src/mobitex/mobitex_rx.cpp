// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/mobitex/mobitex_rx.h"
#include "dect2/mobitex/mobitex_fec.h"
#include <algorithm>
#include <utility>

namespace dect2::mobitex {

namespace {

constexpr uint64_t kHeaderBits = 36;
constexpr uint64_t kBlockBits = 240;
constexpr int kMaxBlocks = 32;
constexpr size_t kTrimAt = 16384;

// the 16 bits p (newest in bit 0) alternate
bool alternating16(uint64_t p) { p &= 0xFFFF; return ((p ^ (p >> 1)) & 0x7FFF) == 0x7FFF; }

} // namespace

MobitexRx::MobitexRx(Callback cb, std::vector<uint16_t> knownSyncs) : cb_(std::move(cb)), syncs_(std::move(knownSyncs)) {}

void MobitexRx::addSync(uint16_t sync) {
    if (std::find(syncs_.begin(), syncs_.end(), sync) == syncs_.end()) syncs_.push_back(sync);
}

std::vector<uint16_t> MobitexRx::syncs() const { return syncs_; }

void MobitexRx::pushBit(uint8_t bit) {
    bit &= 1;
    buf_.push_back(bit);
    hist_ = (hist_ << 1) | bit;
    total_++;
    // the 16 bits before the newest 16 alternate (preamble); the newest 16 are the candidate sync.
    // A window that itself alternates is still preamble, not a sync.
    if (total_ >= 32 && alternating16(hist_ >> 16) && !alternating16(hist_))
        cands_.push_back(Cand{total_, (uint16_t)(hist_ & 0xFFFF)});

    for (size_t i = 0; i < cands_.size();) {
        if (advance(cands_[i])) cands_.erase(cands_.begin() + (std::ptrdiff_t)i);
        else i++;
    }

    if (buf_.size() > kTrimAt) {
        uint64_t keep = total_;
        for (const Cand& c : cands_) keep = std::min(keep, c.start);
        const size_t n = (size_t)(keep - base_);
        buf_.erase(buf_.begin(), buf_.begin() + (std::ptrdiff_t)n);
        base_ = keep;
    }
}

bool MobitexRx::advance(Cand& c) {
    if (c.blocks < 0) {
        if (total_ < c.start + kHeaderBits) return false;
        uint8_t v[3] = {0, 0, 0};
        for (int k = 0; k < 3; k++) {
            int cw = 0;
            for (int j = 0; j < 12; j++) cw = (cw << 1) | bitAt(c.start + (uint64_t)(12 * k + j));
            if (decode12(cw, v[k]) == 2) return true;
        }
        if (v[2] < 1 || v[2] > kMaxBlocks) return true;
        c.base = v[0];
        c.control = v[1];
        c.blocks = v[2];
        return false;
    }
    const uint64_t first = c.start + kHeaderBits;
    if (total_ < first + (uint64_t)c.blocks * kBlockBits) return false;

    MobitexFrame f;
    f.sync = c.sync;
    f.base = c.base;
    f.control = c.control;
    f.blocks = c.blocks;
    for (int b = 0; b < c.blocks; b++) {
        uint8_t d[18];
        const bool ok = decodeBlock(first + (uint64_t)b * kBlockBits, d);
        f.data.insert(f.data.end(), d, d + 18);
        f.crcOk += ok ? 1 : 0;
    }
    if (f.crcOk == 0) return true;

    if (++votes_[c.sync] >= kLearnFrames) addSync(c.sync);
    if (cb_) cb_(f);
    return true;
}

bool MobitexRx::decodeBlock(uint64_t first, uint8_t* out18) const {
    // de-interleave into the 240 coded bits, pack them to 30 bytes
    uint8_t by[30] = {};
    for (int i = 0; i < 240; i++) {
        const uint8_t bit = bitAt(first + (uint64_t)interleaveIndex(i));
        by[i >> 3] = (uint8_t)(by[i >> 3] | (bit << (7 - (i & 7))));
    }
    // 3 bytes = two 12-bit Hamming words = two data bytes
    uint8_t d[20];
    for (size_t i = 0, k = 0; i < 30; i += 3, k += 2) {
        const int w0 = (by[i] << 4) | (by[i + 1] >> 4);
        const int w1 = ((by[i + 1] & 0xF) << 8) | by[i + 2];
        decode12(w0, d[k]);
        decode12(w1, d[k + 1]);
    }
    for (int i = 0; i < 18; i++) out18[i] = d[i];
    return crc16X25(d, 18) == (((uint16_t)d[18] << 8) | d[19]);
}

} // namespace dect2::mobitex
