// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/learn.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <istream>
#include <ostream>
#include <sstream>

namespace dect2 {
namespace scan {

static const int kBuckets = 168;
static const int kVersion = 1;

// ---------------------------------------------------------------- noise model

void Learn::observe(const std::vector<float>& x, double) {
    const NoiseParams& np = p_.noise;
    if (x.empty()) return;
    if (x.size() != med_.size()) {
        med_ = x;
        mad_.assign(x.size(), 1.0f);
        n_.assign(x.size(), 1);
        sweeps_ = 1;
        burstRun_ = 0;
        return;
    }
    if (sweeps_ >= np.warmSweeps) {   // wideband burst: the middle bin of the sweep is far above the model
        std::vector<float> d(x.size());
        for (size_t i = 0; i < x.size(); i++) d[i] = x[i] - med_[i];
        std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
        if (d[d.size() / 2] > np.burstDb) {
            if (++burstRun_ <= np.burstMaxSweeps) return;
            std::fill(n_.begin(), n_.end(), 0u);    // the floor really moved: relearn fast
        } else {
            burstRun_ = 0;
        }
    }
    for (size_t i = 0; i < x.size(); i++) {
        const float step = std::max(np.stepMinDb, np.stepStartDb / (1.0f + 0.3f * (float)n_[i]));
        const float r = x[i] - med_[i];
        med_[i] += r > 0 ? step : (r < 0 ? -step : 0.0f);
        const float rel = std::max(0.02f, 0.5f / (1.0f + 0.3f * (float)n_[i]));
        mad_[i] *= std::fabs(r) > mad_[i] ? 1.0f + rel : 1.0f - rel;
        mad_[i] = std::max(mad_[i], 0.05f);
        if (n_[i] < 100000u) n_[i]++;
    }
    sweeps_++;
}

float Learn::thresholdDb(size_t bin) const {
    if (bin >= med_.size()) return p_.noise.fallbackDb;
    const float sigma = 1.4826f * mad_[bin];
    return med_[bin] + std::max(p_.noise.kSigma * sigma, p_.noise.minMarginDb);
}

// ---------------------------------------------------------------- activity

int64_t Learn::keyOf(double f) const { return (int64_t)std::llround(f / p_.keyHz); }

int Learn::bucketOf(double now) const {
    const double t = now + p_.tzOffsetS;
    const double day = std::floor(t / 86400.0);
    const int hour = (int)std::floor((t - day * 86400.0) / 3600.0);
    const int dow = (int)(((int64_t)day + 4) % 7 + 7) % 7;   // Unix day 0 was a Thursday
    return dow * 24 + std::min(23, std::max(0, hour));
}

void Learn::decayTo(ChannelStat& c, double t) const {
    if (c.hist.size() != (size_t)kBuckets) c.hist.assign(kBuckets, 0.0f);
    if (t > c.histT) {
        const float f = (float)std::pow(0.5, (t - c.histT) / p_.halfLifeS);
        for (auto& h : c.hist) h *= f;
        for (auto& v : c.votes) v.second *= f;
        c.histT = t;
    }
}

static void setTop(ChannelStat& c, const std::string& proofOfLast, const std::string& lastMode) {
    if (c.votes.empty()) return;
    auto top = std::max_element(c.votes.begin(), c.votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    if (c.mode != top->first) c.proof.clear();
    c.mode = top->first;
    if (lastMode == c.mode && !proofOfLast.empty()) c.proof = proofOfLast;
}

static void addVote(ChannelStat& c, const std::string& mode, float v, size_t maxVotes) {
    if (mode.empty()) return;
    for (auto& e : c.votes) if (e.first == mode) { e.second += v; return; }
    c.votes.push_back({mode, v});
    if (c.votes.size() > maxVotes) {
        auto lo = std::min_element(c.votes.begin(), c.votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        c.votes.erase(lo);
    }
}

void Learn::recordHit(double f, double now, double durS, const std::string& mode, const std::string& proof) {
    const int64_t k = keyOf(f);
    auto it = ch_.find(k);
    if (it == ch_.end()) {
        ChannelStat c;
        c.freqHz = f;
        c.histT = now;
        c.hist.assign(kBuckets, 0.0f);
        it = ch_.emplace(k, c).first;
    }
    ChannelStat& c = it->second;
    decayTo(c, now);
    c.hist[bucketOf(now)] += 1.0f;
    addVote(c, mode, 1.0f, p_.maxVotes);
    c.typicalDurS = c.hits == 0 ? durS : c.typicalDurS + (durS - c.typicalDurS) / std::min<uint32_t>(c.hits + 1, 20);
    c.hits++;
    c.airtimeS += durS;
    c.lastSeen = std::max(c.lastSeen, now);
    setTop(c, proof, mode);

    // pairs: other channels hit in the last few seconds
    while (!recent_.empty() && now - recent_.front().second > p_.pairWindowS) recent_.pop_front();
    for (const auto& r : recent_) {
        if (r.first == k) continue;
        auto key = std::make_pair(std::min(r.first, k), std::max(r.first, k));
        pairs_[key] += 1.0f;
    }
    recent_.push_back({k, now});
    if (ch_.size() > p_.maxChannels * 5 / 4 || pairs_.size() > p_.maxPairs * 5 / 4) trim();
}

const ChannelStat* Learn::channel(double f) const {
    auto it = ch_.find(keyOf(f));
    return it == ch_.end() ? nullptr : &it->second;
}

std::vector<ChannelStat> Learn::channels() const {
    std::vector<ChannelStat> v;
    for (const auto& e : ch_) v.push_back(e.second);
    return v;
}

double Learn::pNow(double f, double now) const {
    const ChannelStat* c = channel(f);
    if (!c || c->hist.size() != (size_t)kBuckets) return 0;
    const double fade = now > c->histT ? std::pow(0.5, (now - c->histT) / p_.halfLifeS) : 1.0;
    const int i = bucketOf(now);
    auto smooth = [&](int d) {   // the bucket and its two neighbouring hours of day d
        const int h = i % 24;
        return c->hist[d * 24 + h] + 0.5 * (c->hist[d * 24 + (h + 23) % 24] + c->hist[d * 24 + (h + 1) % 24]);
    };
    double avgDays = 0;   // the same hour on every day of the week: a daily habit shows even when each weekday bucket holds little
    for (int d = 0; d < 7; d++) avgDays += smooth(d) / 7.0;
    const double rate = fade * std::max(smooth(i / 24), 1.5 * avgDays);
    double p = 1.0 - std::exp(-rate);
    const double rec = now >= c->lastSeen ? std::exp(-(now - c->lastSeen) / 900.0) : 1.0;
    p += (1.0 - p) * 0.5 * rec;
    return std::min(1.0, std::max(0.0, p));
}

std::vector<double> Learn::weights(const std::vector<double>& fs, double now) const {
    std::vector<double> w;
    w.reserve(fs.size());
    for (double f : fs) w.push_back(p_.floorWeight + pNow(f, now));
    return w;
}

std::vector<std::string> Learn::proofOrder(double f) const {
    std::vector<std::string> out;
    const ChannelStat* c = channel(f);
    if (!c) return out;
    auto v = c->votes;
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& e : v) out.push_back(e.first);
    return out;
}

std::vector<Partner> Learn::partners(double f) const {
    std::vector<Partner> out;
    const int64_t k = keyOf(f);
    for (const auto& e : pairs_) {
        if (e.first.first != k && e.first.second != k) continue;
        const int64_t o = e.first.first == k ? e.first.second : e.first.first;
        auto a = ch_.find(k), b = ch_.find(o);
        if (a == ch_.end() || b == ch_.end()) continue;
        const float share = e.second / (float)std::max<uint32_t>(1, std::min(a->second.hits, b->second.hits));
        if (e.second < (float)p_.minPairCount || share < p_.minPairShare) continue;
        out.push_back({b->second.freqHz, share});
    }
    std::sort(out.begin(), out.end(), [](const Partner& a, const Partner& b) { return a.score > b.score; });
    return out;
}

// ---------------------------------------------------------------- size cap

double Learn::usefulness(const ChannelStat& c) const {
    double sum = 0;
    for (float h : c.hist) sum += h;
    return sum + 0.1 * c.hits + 1e-9 * c.lastSeen;   // decayed activity first, then total hits, then newest
}

void Learn::trim() {
    if (ch_.size() > p_.maxChannels) {
        std::vector<std::pair<double, int64_t>> s;
        for (const auto& e : ch_) s.push_back({usefulness(e.second), e.first});
        std::sort(s.begin(), s.end());
        for (size_t i = 0; i < ch_.size() - p_.maxChannels && i < s.size(); i++) ch_.erase(s[i].second);
    }
    for (auto it = pairs_.begin(); it != pairs_.end();) {   // pairs of dropped channels go
        if (!ch_.count(it->first.first) || !ch_.count(it->first.second)) it = pairs_.erase(it);
        else ++it;
    }
    if (pairs_.size() > p_.maxPairs) {
        std::vector<std::pair<float, std::pair<int64_t, int64_t>>> s;
        for (const auto& e : pairs_) s.push_back({e.second, e.first});
        std::sort(s.begin(), s.end());
        for (size_t i = 0; i < pairs_.size() - p_.maxPairs && i < s.size(); i++) pairs_.erase(s[i].second);
    }
}

// ---------------------------------------------------------------- persistence

std::string Learn::fileName(const std::string& location, const std::string& serial) {
    auto clean = [](std::string s) {
        for (auto& ch : s) if (!std::isalnum((unsigned char)ch) && ch != '-') ch = '_';
        return s;
    };
    return "learn_" + clean(location) + "_" + clean(serial) + ".txt";
}

static std::string token(std::string s) {
    if (s.empty()) return "-";
    for (auto& ch : s) if (ch == ' ' || ch == '\t' || ch == '\n' || ch == ':') ch = '_';
    return s;
}
static std::string untoken(const std::string& s) { return s == "-" ? std::string() : s; }

void Learn::save(std::ostream& os, const std::string& location, const std::string& serial) const {
    Learn t(p_);
    t.mergeFrom(*this);
    t.trim();
    os.precision(12);
    os << "scanlearn " << kVersion << " " << token(location) << " " << token(serial) << "\n";
    if (!t.med_.empty()) {
        os.precision(5);
        os << "n " << t.med_.size() << " " << t.sweeps_ << "\n";
        for (size_t i = 0; i < t.med_.size(); i++) os << t.med_[i] << " " << t.mad_[i] << "\n";
        os.precision(12);
    }
    for (const auto& e : t.ch_) {
        const ChannelStat& c = e.second;
        os << "c " << e.first << " " << c.freqHz << " " << c.hits << " " << c.airtimeS << " " << c.typicalDurS << " " << c.lastSeen << " "
           << c.histT << " " << token(c.mode) << " " << token(c.proof) << " " << c.votes.size();
        for (const auto& v : c.votes) os << " " << token(v.first) << ":" << v.second;
        int nz = 0;
        for (float h : c.hist) if (h >= 0.01f) nz++;
        os << " " << nz;
        for (int i = 0; i < (int)c.hist.size(); i++) if (c.hist[i] >= 0.01f) os << " " << i << ":" << c.hist[i];
        os << "\n";
    }
    for (const auto& e : t.pairs_) os << "p " << e.first.first << " " << e.first.second << " " << e.second << "\n";
}

bool Learn::load(std::istream& is, const std::string& location, const std::string& serial) {
    std::string line;
    if (!std::getline(is, line)) return false;
    {
        std::istringstream h(line);
        std::string magic, loc, ser;
        int ver = 0;
        if (!(h >> magic >> ver >> loc >> ser) || magic != "scanlearn" || ver != kVersion || loc != token(location) || ser != token(serial)) return false;
    }
    Learn in(p_);
    size_t want = 0;
    while (std::getline(is, line)) {
        std::istringstream l(line);
        std::string tag;
        l >> tag;
        if (tag == "n") {
            l >> want >> in.sweeps_;
            if (want > 10000000) return false;
            in.med_.assign(want, 0.0f);
            in.mad_.assign(want, 1.0f);
            in.n_.assign(want, 1000u);
            for (size_t i = 0; i < want; i++) {
                if (!std::getline(is, line)) return false;
                std::istringstream b(line);
                b >> in.med_[i] >> in.mad_[i];
            }
        } else if (tag == "c") {
            int64_t k;
            ChannelStat c;
            std::string mode, proof;
            size_t nv = 0, nz = 0;
            l >> k >> c.freqHz >> c.hits >> c.airtimeS >> c.typicalDurS >> c.lastSeen >> c.histT >> mode >> proof >> nv;
            if (!l) return false;
            c.mode = untoken(mode);
            c.proof = untoken(proof);
            for (size_t i = 0; i < nv; i++) {
                std::string vt;
                l >> vt;
                const size_t colon = vt.rfind(':');
                if (colon == std::string::npos) return false;
                c.votes.push_back({untoken(vt.substr(0, colon)), (float)std::atof(vt.c_str() + colon + 1)});
            }
            c.hist.assign(kBuckets, 0.0f);
            l >> nz;
            for (size_t i = 0; i < nz; i++) {
                std::string ht;
                l >> ht;
                const size_t colon = ht.find(':');
                if (colon == std::string::npos) return false;
                const int idx = std::atoi(ht.c_str());
                if (idx < 0 || idx >= kBuckets) return false;
                c.hist[idx] = (float)std::atof(ht.c_str() + colon + 1);
            }
            in.ch_[k] = c;
        } else if (tag == "p") {
            int64_t a, b;
            float v;
            if (l >> a >> b >> v) in.pairs_[{a, b}] = v;
        }
    }
    mergeFrom(in);
    trim();
    return true;
}

void Learn::mergeFrom(const Learn& o) {
    if (med_.empty() && !o.med_.empty()) { med_ = o.med_; mad_ = o.mad_; n_ = o.n_; sweeps_ = o.sweeps_; }
    for (const auto& e : o.ch_) {
        auto it = ch_.find(e.first);
        if (it == ch_.end()) { ch_[e.first] = e.second; continue; }
        ChannelStat& a = it->second;
        ChannelStat b = e.second;
        const double t = std::max(a.histT, b.histT);
        decayTo(a, t);
        decayTo(b, t);
        for (int i = 0; i < kBuckets; i++) a.hist[i] += b.hist[i];
        for (const auto& v : b.votes) addVote(a, v.first, v.second, p_.maxVotes);
        const uint32_t n = a.hits + b.hits;
        if (n) a.typicalDurS = (a.typicalDurS * a.hits + b.typicalDurS * b.hits) / n;
        a.hits = n;
        a.airtimeS += b.airtimeS;
        a.lastSeen = std::max(a.lastSeen, b.lastSeen);
        setTop(a, b.proof, b.mode);
    }
    for (const auto& e : o.pairs_) pairs_[e.first] += e.second;
}

void Learn::clear() {
    med_.clear(); mad_.clear(); n_.clear();
    sweeps_ = burstRun_ = 0;
    ch_.clear(); pairs_.clear(); recent_.clear();
}

}  // namespace scan
}  // namespace dect2
