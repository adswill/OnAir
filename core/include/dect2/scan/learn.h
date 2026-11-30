// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Self-learning engine of the scanner (4.9): the longer it runs at one place, the faster and more accurate the scan gets. Pure logic, no radio.
//  - Noise model: robust running median and MAD per frequency bin, so the detection threshold follows the local noise. A burst across the whole
//    sweep (wideband interference) is held out of the statistics.
//  - Channel activity: for every channel ever proven: hits, airtime, typical duration, typical mode and proof name, last seen, and a 24-hour x 7-day
//    histogram that fades with a half-life (default 7 days).
//  - pNow()/weights(): chance that a channel is active now; the planner uses the weights to order revisits.
//  - proofOrder(): modes seen on a channel, most often proven first (stage-2 proof tries that mode's sync first).
//  - partners(): channels that are often active within seconds of each other (tower and ground, repeater input and output).
//  - save()/load(): compact text file per location and radio serial, versioned; load merges into what is already known; size-capped.
// Times are seconds on the caller's clock; for the 24x7 histogram that clock must be Unix time (plus tzOffsetS for local time).
#pragma once
#include <cstdint>
#include <deque>
#include <iosfwd>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dect2 {
namespace scan {

struct NoiseParams {
    float kSigma = 4.0f;           // threshold = median + max(kSigma * robust sigma, minMarginDb)
    float minMarginDb = 3.0f;
    float fallbackDb = -70.0f;     // threshold of a bin that has seen no sweep
    float stepStartDb = 1.0f;      // median step of a young bin, shrinking to stepMinDb
    float stepMinDb = 0.05f;
    float burstDb = 6.0f;          // a sweep whose median bin is this far above the model is a wideband burst: not learned
    int burstMaxSweeps = 5;        // ... unless it lasts this many sweeps in a row (then the floor really moved)
    int warmSweeps = 10;           // bursts are only detected after this many sweeps
};

struct LearnParams {
    NoiseParams noise;
    double keyHz = 1000;           // frequencies closer than this are one channel
    double halfLifeS = 7.0 * 86400.0;
    double tzOffsetS = 0;          // added to the clock before the hour of day / day of week are taken
    double pairWindowS = 5.0;      // hits of two channels this close in time count as a pair
    int minPairCount = 3;
    float minPairShare = 0.3f;     // pair count / hits of the less active channel
    size_t maxChannels = 2000;
    size_t maxPairs = 4000;
    size_t maxVotes = 8;
    float floorWeight = 0.05f;     // revisit weight of a channel nothing is known about
};

struct ChannelStat {
    double freqHz = 0;
    uint32_t hits = 0;
    double airtimeS = 0;
    double typicalDurS = 0;
    double lastSeen = 0;
    std::string mode;              // most often proven mode
    std::string proof;             // proof name last seen with that mode
    double histT = 0;              // time the histogram and votes values are valid for
    std::vector<float> hist;       // 7 x 24 buckets, index = day * 24 + hour
    std::vector<std::pair<std::string, float>> votes;   // mode -> decayed count
};

struct Partner { double freqHz = 0; float score = 0; };

class Learn {
public:
    explicit Learn(LearnParams p = LearnParams()) : p_(p) {}

    // ---- noise model ----
    // One sweep of power levels in dB, bin by bin. A different bin count starts the model again.
    void observe(const std::vector<float>& binsDb, double now);
    float thresholdDb(size_t bin) const;
    float medianDb(size_t bin) const { return bin < med_.size() ? med_[bin] : p_.noise.fallbackDb; }
    size_t bins() const { return med_.size(); }
    int sweeps() const { return sweeps_; }

    // ---- channel activity ----
    // A channel was proven active (open for durS seconds, proven as `mode` by `proof`).
    void recordHit(double freqHz, double now, double durS, const std::string& mode, const std::string& proof);
    const ChannelStat* channel(double freqHz) const;
    size_t channelCount() const { return ch_.size(); }
    std::vector<ChannelStat> channels() const;
    double pNow(double freqHz, double now) const;                                           // 0..1; unknown channel: 0
    std::vector<double> weights(const std::vector<double>& freqsHz, double now) const;      // floorWeight + pNow, same order
    std::vector<std::string> proofOrder(double freqHz) const;                               // modes, most often proven first
    std::vector<Partner> partners(double freqHz) const;                                     // best first

    // ---- persistence ----
    void save(std::ostream& os, const std::string& location, const std::string& serial) const;   // trims to the size caps first
    bool load(std::istream& is, const std::string& location, const std::string& serial);         // merges; false on another place/radio/version
    static std::string fileName(const std::string& location, const std::string& serial);
    void clear();

    const LearnParams& params() const { return p_; }

private:
    int64_t keyOf(double f) const;
    int bucketOf(double now) const;
    void decayTo(ChannelStat& c, double t) const;
    double usefulness(const ChannelStat& c) const;
    void trim();
    void mergeFrom(const Learn& o);

    LearnParams p_;
    std::vector<float> med_, mad_;
    std::vector<uint32_t> n_;
    int sweeps_ = 0, burstRun_ = 0;
    std::map<int64_t, ChannelStat> ch_;
    std::map<std::pair<int64_t, int64_t>, float> pairs_;
    std::deque<std::pair<int64_t, double>> recent_;
};

}  // namespace scan
}  // namespace dect2
