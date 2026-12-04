// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Network statistics from the signalling frames of Iridium: beam load (channel grants per minute), access classes, acquisition requests
// matched with grants, handoffs, link quality, sync corrections. Random ids are kept only for the matching window (5 s) and never listed.
#pragma once
#include "dect2/iridium/iridium_frame.h"
#include <cstdint>
#include <deque>
#include <map>

namespace dect2 {

struct IridiumBeamLoad {
    int sat = -1, beam = -1;
    uint32_t accessClasses = 0;      // 16 bits as the last broadcast sent them
    int maxUlPower = -1;
    int grantsPerMin = 0;            // channel assignments in the last 60 s
    double lastHeard = 0;
};
struct IridiumNetwork {
    std::vector<IridiumBeamLoad> beams;   // by sat then beam, at most 256
    int requestsPerMin = 0;               // uplink acquisition requests (good CRC) in the last 60 s
    int grantsPerMin = 0;                 // all channel assignments in the last 60 s
    float answeredPct = -1;               // share of the requests of the last minute that got a grant within 5 s; -1 = no requests
    int handoffsPerMin = 0;               // handoff responses in the last 60 s
    int syncCorrPerMin = 0;               // sync, switch and fine-correction words in the last 60 s
    uint64_t lqi[4] = {};                 // link quality histogram (maint words), totals
};

class IridiumNetStats {
public:
    void feed(const IridiumFrame& f, double t) {
        if (f.type == IridiumType::IBC && f.ok && f.hasBc) {
            Beam& b = beams_[{f.satId, f.beamId}];
            b.acc = f.acqClasses; b.pwr = f.maxUlPower >= 0 ? f.maxUlPower : b.pwr; b.last = t;
            for (const auto& a : f.assignments) {
                if (a.empty || a.type != 0) continue;
                b.grants.push_back(t); grants_.push_back({t, a.randomId});
            }
        } else if (f.type == IridiumType::IAQ && f.ok) {
            reqs_.push_back({t, f.aqRid});
        } else if (!f.lcwName.empty()) {
            if (f.lcwName == "handoff_resp") ho_.push_back(t);
            if (f.lcwSyncCorr) sync_.push_back(t);
            if (f.lcwLqi >= 0 && f.lcwLqi < 4) lqi_[f.lcwLqi]++;
        }
    }
    IridiumNetwork snapshot(double now) {
        auto trim = [&](std::deque<double>& q) { while (!q.empty() && q.front() < now - 60) q.pop_front(); };
        trim(ho_); trim(sync_);
        while (!grants_.empty() && grants_.front().t < now - 60) grants_.pop_front();
        while (!reqs_.empty() && reqs_.front().t < now - 60) reqs_.pop_front();
        IridiumNetwork n;
        n.handoffsPerMin = int(ho_.size()); n.syncCorrPerMin = int(sync_.size());
        n.grantsPerMin = int(grants_.size()); n.requestsPerMin = int(reqs_.size());
        int answered = 0;
        for (const auto& r : reqs_)
            for (const auto& g : grants_) if (g.rid == r.rid && g.t >= r.t && g.t <= r.t + 5.0) { answered++; break; }
        if (!reqs_.empty()) n.answeredPct = 100.f * answered / float(reqs_.size());
        for (int i = 0; i < 4; i++) n.lqi[i] = lqi_[i];
        for (auto& kv : beams_) {
            Beam& b = kv.second;
            trim(b.grants);
            if (n.beams.size() >= 256) break;
            IridiumBeamLoad l; l.sat = kv.first.first; l.beam = kv.first.second; l.accessClasses = b.acc; l.maxUlPower = b.pwr;
            l.grantsPerMin = int(b.grants.size()); l.lastHeard = b.last;
            n.beams.push_back(l);
        }
        return n;
    }
private:
    struct Beam { uint32_t acc = 0; int pwr = -1; double last = 0; std::deque<double> grants; };
    struct Ev { double t; int rid; };
    std::map<std::pair<int, int>, Beam> beams_;
    std::deque<Ev> grants_, reqs_;
    std::deque<double> ho_, sync_;
    uint64_t lqi_[4] = {};
};

} // namespace dect2
