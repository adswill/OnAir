// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/spur_db.h"
#include <algorithm>
#include <cmath>
#include <istream>
#include <ostream>
#include <sstream>

namespace dect2 {
namespace scan {

void SpurDb::observe(const std::vector<SweepPeak>& peaks, double now) {
    for (auto& c : cand_) c.seen = false;
    std::vector<char> spurSeen(spurs_.size(), 0);
    for (const auto& pk : peaks) {
        const bool narrow = pk.widthBins <= p_.maxBins;
        // a known spur: still steady keeps it, modulation removes it
        bool wasSpur = false;
        for (size_t i = 0; i < spurs_.size(); i++) {
            if (std::fabs(spurs_[i].freqHz - pk.freqHz) > p_.binHz) continue;
            wasSpur = true;
            if (!narrow || std::fabs(pk.levelDb - spurs_[i].level) > p_.modLevelDb) {
                spurs_[i].hasModulation = true;
            } else {
                spurs_[i].seenInSweeps++;
                spurs_[i].lastSeen = now;
                spurSeen[i] = 1;
            }
        }
        if (wasSpur) continue;
        if (!narrow) continue;   // wide peaks never become candidates; their old track simply dies below
        Cand* c = nullptr;
        for (auto& x : cand_) if (std::fabs(x.freqHz - pk.freqHz) <= p_.binHz) { c = &x; break; }
        if (!c) { cand_.push_back({pk.freqHz, 0, 0, 0, true}); c = &cand_.back(); }
        // running mean / spread of the level over the consecutive sweeps (Welford)
        c->count++;
        const double dlt = pk.levelDb - c->mean;
        c->mean += dlt / c->count;
        c->m2 += dlt * (pk.levelDb - c->mean);
        c->seen = true;
        if (c->count >= p_.learnSweeps) {
            const double sd = std::sqrt(c->m2 / c->count);
            if (sd <= p_.maxLevelStdDb) {
                SpurEntry e; e.freqHz = c->freqHz; e.level = (float)c->mean; e.seenInSweeps = c->count; e.lastSeen = now;
                spurs_.push_back(e);
                c->count = -1;   // erased below
            } else {
                c->count = 1; c->mean = pk.levelDb; c->m2 = 0;   // not steady: start the run again from this sweep
            }
        }
    }
    spurs_.erase(std::remove_if(spurs_.begin(), spurs_.end(), [](const SpurEntry& e) { return e.hasModulation; }), spurs_.end());
    cand_.erase(std::remove_if(cand_.begin(), cand_.end(), [](const Cand& c) { return !c.seen || c.count < 0; }), cand_.end());   // a gap breaks "consecutive"
}

bool SpurDb::isSpur(double freqHz) const {
    for (const auto& s : spurs_) if (std::fabs(s.freqHz - freqHz) <= p_.binHz) return true;
    return false;
}

std::vector<SweepPeak> SpurDb::filter(const std::vector<SweepPeak>& peaks) const {
    std::vector<SweepPeak> out;
    for (const auto& p : peaks) if (!isSpur(p.freqHz)) out.push_back(p);
    return out;
}

void SpurDb::age(double now) {
    spurs_.erase(std::remove_if(spurs_.begin(), spurs_.end(), [&](const SpurEntry& e) { return now - e.lastSeen > p_.ageSeconds; }), spurs_.end());
}

void SpurDb::save(std::ostream& os, const std::string& serial) const {
    os << "spurdb 1 " << serial << "\n";
    os.precision(17);
    for (const auto& s : spurs_) os << s.freqHz << ' ' << s.level << ' ' << s.seenInSweeps << ' ' << s.lastSeen << "\n";
}

bool SpurDb::load(std::istream& is, const std::string& serial) {
    std::string line;
    if (!std::getline(is, line)) return false;
    std::istringstream h(line);
    std::string tag, ver, ser;
    h >> tag >> ver >> ser;
    if (tag != "spurdb" || ver != "1" || ser != serial) return false;
    std::vector<SpurEntry> in;
    while (std::getline(is, line)) {
        std::istringstream l(line);
        SpurEntry e;
        if (l >> e.freqHz >> e.level >> e.seenInSweeps >> e.lastSeen) in.push_back(e);
    }
    spurs_ = in;
    cand_.clear();
    return true;
}

}  // namespace scan
}  // namespace dect2
