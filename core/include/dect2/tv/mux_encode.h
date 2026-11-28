// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Per-programme encoding settings of the TV transmit multiplex (#458): picture size, video codec, video and audio bit rate.
// Pure helpers (no FFmpeg): the bit-rate split between the programmes and the overflow check.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <vector>

namespace dect2 {

constexpr int kMuxDefaultVideoKbps = 1200;   // what every programme used before the settings existed
constexpr int kMuxDefaultAudioKbps = 128;
constexpr double kMuxOverhead = 0.94;        // share of the channel the elementary streams may take (PAT / PMT / SDT, PCR, PES and TS headers)

struct MuxEncode {
    int res = 0;          // 0 default (640x360), 1 1920x1080, 2 1280x720, 3 720x576, 4 720x480
    int codec = 0;        // 0 MPEG-2, 1 H.264, 2 HEVC
    int videoKbps = 0;    // 0 default (1200), -1 auto: the rest of the channel shared by the auto programmes, >0 kbit/s
    int audioKbps = 0;    // 0 default (128); snapped to a valid MPEG-1 layer II rate
    bool isDefault() const { return res == 0 && codec == 0 && videoKbps == 0 && audioKbps == 0; }
};

inline void muxResolution(int res, int& w, int& h) {
    static const int wh[5][2] = {{640, 360}, {1920, 1080}, {1280, 720}, {720, 576}, {720, 480}};
    const int i = res >= 0 && res < 5 ? res : 0;
    w = wh[i][0]; h = wh[i][1];
}

inline int muxAudioKbps(int kbps) {
    static const int ok[] = {32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384};
    if (kbps <= 0) return kMuxDefaultAudioKbps;
    int best = ok[0];
    for (int v : ok) if (std::abs(v - kbps) < std::abs(best - kbps)) best = v;
    return best;
}

// The video bit rate each programme gets (kbit/s) for a channel of netBps. Fixed and default programmes keep their value; the auto ones share what is left (never below 200).
inline std::vector<int> muxResolveVideoKbps(double netBps, const std::vector<MuxEncode>& p) {
    std::vector<int> v(p.size());
    double fixedBps = 0;
    int nAuto = 0;
    for (size_t i = 0; i < p.size(); i++) {
        fixedBps += muxAudioKbps(p[i].audioKbps) * 1000.0;
        if (p[i].videoKbps < 0) { nAuto++; v[i] = -1; }
        else { v[i] = p[i].videoKbps > 0 ? p[i].videoKbps : kMuxDefaultVideoKbps; fixedBps += v[i] * 1000.0; }
    }
    const double perAuto = nAuto ? (netBps * kMuxOverhead - fixedBps) / nAuto / 1000.0 : 0;
    for (auto& k : v) if (k < 0) k = std::max(200, (int)perAuto);
    return v;
}

struct MuxBudget { double needBps = 0, capBps = 0; bool over = false; };

// What the streams ask for against what the channel carries: over = the sum exceeds the channel bit rate (the picture would lag or break up).
inline MuxBudget muxBudget(double netBps, const std::vector<MuxEncode>& p) {
    MuxBudget b;
    const auto v = muxResolveVideoKbps(netBps, p);
    for (size_t i = 0; i < p.size(); i++) b.needBps += (v[i] + muxAudioKbps(p[i].audioKbps)) * 1000.0;
    b.capBps = netBps * kMuxOverhead;
    b.over = netBps > 0 && b.needBps > b.capBps;
    return b;
}

// A video codec the standard cannot carry (#458): ATSC 1.0 (8-VSB) carries MPEG-2 video only. The UI warns; it never refuses or changes the choice.
inline bool muxCodecNotCarried(bool atsc1, int codec) { return atsc1 && codec != 0; }

} // namespace dect2
