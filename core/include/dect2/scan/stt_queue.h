// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Transcripts of the scan hits, pure logic (no threads, no ImGui): the clips waiting for the speech engine, the pre-roll that starts a clip
// before the hit was heard, and which hunt modes carry speech. Tests: tests/scan/test_scan_stt.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace dect2::scan {

// One held voice hit: mono 16 kHz audio, the pre-roll included. key identifies the hit's frequency.
struct SttClip {
    int64_t key = 0;
    std::vector<float> pcm16k;
};

// A bounded FIFO of clips. When full, the oldest waiting clip is dropped to make room. One clip is in flight at a time: take() hands out the
// next one only after done() was called for the previous one.
class SttQueue {
public:
    explicit SttQueue(size_t max = 4) : max_(max < 1 ? 1 : max) {}
    // true when an older waiting clip had to be dropped
    bool push(SttClip&& c) {
        bool dropped = false;
        if (q_.size() >= max_) { q_.pop_front(); dropped_++; dropped = true; }
        q_.push_back(std::move(c));
        return dropped;
    }
    // false while a clip is in flight or nothing waits
    bool take(SttClip& out) {
        if (busy_ || q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        busy_ = true;
        return true;
    }
    void done() { busy_ = false; }
    size_t waiting() const { return q_.size(); }
    bool busy() const { return busy_; }
    uint64_t dropped() const { return dropped_; }
    size_t capacity() const { return max_; }
private:
    size_t max_;
    std::deque<SttClip> q_;
    bool busy_ = false;
    uint64_t dropped_ = 0;
};

// The last `samples` of audio, kept so a clip can start before the squelch (or the hit) opened.
class PreRoll {
public:
    explicit PreRoll(size_t samples) : cap_(samples) {}
    void push(const float* x, size_t n) {
        if (n >= cap_) { buf_.assign(x + (n - cap_), x + n); return; }
        buf_.insert(buf_.end(), x, x + n);
        if (buf_.size() > cap_) buf_.erase(buf_.begin(), buf_.begin() + (buf_.size() - cap_));
    }
    const std::vector<float>& data() const { return buf_; }
    void clear() { buf_.clear(); }
private:
    size_t cap_;
    std::vector<float> buf_;
};

// The hunt modes whose hits carry speech (the others are data or carriers only, so nothing is transcribed for them).
inline bool voiceHunt(const std::string& mode) { return mode == "am" || mode == "dmr" || mode == "p25" || mode == "nxdn"; }

}  // namespace dect2::scan
