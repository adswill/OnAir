// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Brake pipe pressure trend per train: a fixed ring of the last readings of each train, rebuilt from the message
// history (pure, no ImGui; tests/railway/test_klwtrend.cpp covers it).
#pragma once
#include "railway_proto.h"
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace dect2 {

// The last kCapacity pressure readings of one train. Once full, the oldest reading is overwritten.
class PressureRing {
public:
    static constexpr size_t kCapacity = 60;
    struct Sample { double timeSec = 0; int kpa = 0; };
    void push(double timeSec, int kpa) {
        buf_[head_] = {timeSec, kpa};
        head_ = (head_ + 1) % kCapacity;
        if (count_ < kCapacity) count_++;
    }
    size_t size() const { return count_; }
    Sample at(size_t i) const { return buf_[(head_ + kCapacity - count_ + i) % kCapacity]; }   // i = 0 is the oldest
private:
    Sample buf_[kCapacity] = {};
    size_t head_ = 0, count_ = 0;
};

// The pressure trend of every train in a message list. A train is keyed by its train number when the frame has one,
// otherwise by its locomotive (KLW frames carry no train number). Frames without a pressure reading are skipped.
class PressureTrends {
public:
    static constexpr size_t kMaxTrains = 64;
    static std::string key(const railway::Message& m) { return m.train.empty() ? m.locomotive : m.train; }
    // newestFirst is the order the receiver keeps its messages in; the rings are filled oldest first
    void rebuild(const std::vector<railway::Message>& newestFirst) {
        rings_.clear();
        for (auto it = newestFirst.rbegin(); it != newestFirst.rend(); ++it) {
            if (it->pressureKpa < 0) continue;
            const auto k = key(*it);
            if (k.empty()) continue;
            if (!rings_.count(k) && rings_.size() >= kMaxTrains) continue;
            rings_[k].push(it->timeSec, it->pressureKpa);
        }
    }
    const PressureRing* find(const railway::Message& m) const {
        const auto it = rings_.find(key(m));
        return it == rings_.end() ? nullptr : &it->second;
    }
    size_t trains() const { return rings_.size(); }
private:
    std::map<std::string, PressureRing> rings_;
};

} // namespace dect2
