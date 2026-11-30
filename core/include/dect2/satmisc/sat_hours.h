// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hour-of-day activity of the satellite channels (app/satmisc/satdetect_ui.cpp): for each channel, the seconds it was seen active in each local
// hour, summed over the days kept. Pure: the screen adds the time and reads and writes the file; nothing here touches the disk.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>

namespace dect2::satmisc {

struct HourProfile {
    static constexpr int kHours = 24;
    static constexpr size_t kMaxChannels = 256;
    using Bins = std::array<double, kHours>;   // active seconds per local hour

    // Adds seconds of activity in one hour of day. Ignored: a bad hour, no seconds, an empty name, or a new name past the cap.
    void add(const std::string& channel, int hour, double seconds) {
        if (channel.empty() || hour < 0 || hour >= kHours || !(seconds > 0)) return;
        auto it = chans_.find(channel);
        if (it == chans_.end()) {
            if (chans_.size() >= kMaxChannels) return;
            it = chans_.emplace(channel, Bins{}).first;
        }
        it->second[(size_t)hour] += seconds;
        dirty_ = true;
    }

    const Bins* get(const std::string& channel) const {
        const auto it = chans_.find(channel);
        return it == chans_.end() ? nullptr : &it->second;
    }
    const std::map<std::string, Bins>& all() const { return chans_; }
    bool dirty() const { return dirty_; }
    void clearDirty() { dirty_ = false; }

    // Bar heights of one channel: each hour as a share of that channel's busiest hour, 0 to 1 (all 0 when it was never active).
    static std::array<double, kHours> bars(const Bins& b) {
        std::array<double, kHours> out{};
        double mx = 0;
        for (double v : b) mx = std::max(mx, v);
        if (mx > 0) for (int h = 0; h < kHours; h++) out[(size_t)h] = b[(size_t)h] / mx;
        return out;
    }

    // One line per channel: the name, a tab, then the 24 values in seconds. Tabs and line breaks in a name become spaces.
    std::string serialize() const {
        std::string s;
        char b[32];
        for (const auto& [name, bins] : chans_) {
            for (char c : name) s += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
            s += '\t';
            for (int h = 0; h < kHours; h++) { snprintf(b, sizeof b, h ? " %.3f" : "%.3f", bins[(size_t)h]); s += b; }
            s += '\n';
        }
        return s;
    }

    // Replaces the profile with what serialize wrote. A line without 24 finite, non-negative numbers is skipped.
    void parse(const std::string& text) {
        chans_.clear();
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line) && chans_.size() < kMaxChannels) {
            const size_t tab = line.find('\t');
            if (tab == std::string::npos || tab == 0) continue;
            std::istringstream v(line.substr(tab + 1));
            Bins b{};
            bool ok = true;
            for (int h = 0; h < kHours && ok; h++) {
                double x = 0;
                if (!(v >> x) || !(x >= 0) || !std::isfinite(x)) ok = false;
                else b[(size_t)h] = x;
            }
            if (ok) chans_[line.substr(0, tab)] = b;
        }
        dirty_ = false;
    }

private:
    std::map<std::string, Bins> chans_;
    bool dirty_ = false;
};

} // namespace dect2::satmisc
