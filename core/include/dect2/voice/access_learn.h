// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#pragma once

// Access code learning (4.9): the DMR colour code, the P25 NAC or the NXDN RAN of a channel is taken from its first valid frames, and frames
// of any other code are dropped once it is locked. Until a code is learned every code is accepted ("any"). A lock is given up after
// kDropFrames valid frames in a row carry another code, so a channel that changes system is followed again. Pure logic: no I/O.

namespace dect2 {
namespace voice {

class AccessLearner {
public:
    static constexpr int kLearnFrames = 3;   // agreeing valid frames before the code is locked
    static constexpr int kDropFrames = 8;    // valid frames of another code in a row before the lock is given up

    // One valid frame carrying `code`. Returns true when the frame may be used (not dropped by the lock).
    bool observe(int code) {
        if (code < 0) return true;           // no code in the frame: nothing to learn or filter on
        if (locked_ < 0) {
            if (code == cand_) { if (++agree_ >= kLearnFrames) locked_ = code; }
            else { cand_ = code; agree_ = 1; }
            return true;
        }
        if (code == locked_) { miss_ = 0; return true; }
        if (++miss_ >= kDropFrames) { locked_ = -1; cand_ = code; agree_ = 1; miss_ = 0; }
        return false;
    }
    // Whether a frame with `code` would pass the lock now, without learning from it.
    bool accept(int code) const { return locked_ < 0 || code < 0 || code == locked_; }
    int locked() const { return locked_; }   // -1 while nothing is learned ("any")
    void reset() { *this = AccessLearner(); }

private:
    int locked_ = -1, cand_ = -1, agree_ = 0, miss_ = 0;
};

} // namespace voice
} // namespace dect2
