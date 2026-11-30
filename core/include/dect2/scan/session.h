// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// A scan session: what was set up to scan and what it found.
#pragma once
#include "dect2/scan/radio_pool.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::scan {

struct ScanBand { double loHz = 0, hiHz = 0, stepHz = 0; std::string mode; };
struct ScanList { std::string name; std::vector<double> freqsHz; };
struct OpenChannel { double freqHz = 0; std::string mode; int radioId = -1; int64_t sinceMs = 0; };
struct Hit {
    int64_t atMs = 0;
    double freqHz = 0;
    std::string mode;
    int radioId = -1;
    std::string proof;          // why it counts as a real signal (what was decoded or measured)
    int64_t durationMs = 0;
};

struct ScanSession {
    std::vector<int> radios;            // ids of the radios taking part
    std::vector<ScanBand> bands;
    std::vector<ScanList> lists;
    std::vector<OpenChannel> channels;  // channels being listened to now
    std::vector<Hit> hits;

    void addBand(const ScanBand& b) { bands.push_back(b); }
    void addList(const ScanList& l) { lists.push_back(l); }
    void addRadio(int id) { if (std::find(radios.begin(), radios.end(), id) == radios.end()) radios.push_back(id); }
    void removeRadio(int id) { radios.erase(std::remove(radios.begin(), radios.end(), id), radios.end()); }
    void openChannel(const OpenChannel& c) { channels.push_back(c); }
    void closeChannel(double freqHz) {
        channels.erase(std::remove_if(channels.begin(), channels.end(), [&](const OpenChannel& c) { return c.freqHz == freqHz; }), channels.end());
    }
    void logHit(const Hit& h) { hits.push_back(h); }
    // the hits at one frequency, in time order
    std::vector<Hit> hitsAt(double freqHz) const {
        std::vector<Hit> out;
        for (const auto& h : hits) if (h.freqHz == freqHz) out.push_back(h);
        return out;
    }
};

}  // namespace dect2::scan
