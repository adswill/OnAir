// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/fastscan/plan.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace dect2 {
namespace fastscan {

RadioProfile profileFromCaps(const SweepCaps& c) {
    RadioProfile r;
    r.id = c.id; r.name = c.name; r.rateHz = c.maxRateHz; r.usableFrac = c.usableFrac; r.retuneSec = c.settleSec; r.minDwellSec = c.minDwellSec;
    r.nativeSweep = c.hwSweep; r.nativeRetuneSec = c.hwHopLatencySec; r.dcFrac = c.dc == DcMode::None ? 0.0 : c.dcFrac;
    r.edgeOverlapFrac = c.edgeOverlapFrac; r.discardSamples = discardSamplesFor(c, c.maxRateHz); r.dcMode = c.dc; r.minHz = c.minHz; r.maxHz = c.maxHz;
    r.directMaxHz = c.directMaxHz; r.ifBwHz = c.maxIfBwHz;
    return r;
}

const std::vector<RadioProfile>& radioProfiles() {
    static const std::vector<RadioProfile> v = [] {
        std::vector<RadioProfile> p;
        for (const SweepCaps& c : allSweepCaps()) p.push_back(profileFromCaps(c));
        return p;
    }();
    return v;
}

const RadioProfile& radioProfile(const std::string& id) {
    for (const auto& r : radioProfiles()) if (r.id == id) return r;
    return radioProfiles().front();
}

RadioProfile profileForBoard(const std::string& board, double maxRate) {
    return profileFromCaps(sweepCapsForBoard(board, maxRate));
}

long FastPlan::binOf(double hz) const {
    const double f = std::floor((hz - startHz) / binHz + 0.5);
    return (f < 0 || f >= (double)totalBins) ? -1 : (long)f;
}

double ceilingMhzPerSec(const RadioProfile& r, double dwellSec) {
    const int l = (int)std::lround(std::log2(std::max(16.0, r.rateHz / 12500.0)));
    const double fftSec = (double)(1 << std::min(18, std::max(4, l))) / r.rateHz;
    const double hop = (r.nativeSweep ? r.nativeRetuneSec : r.retuneSec) + std::max(dwellSec, fftSec);
    return r.rateHz * r.usableFrac / 1e6 / hop;
}

FastPlan planFast(const FastPlanConfig& c, const RadioProfile& r) {
    FastPlan p;
    p.rateHz = r.rateHz;
    int l = (int)std::lround(std::log2(std::max(16.0, r.rateHz / std::max(1.0, c.binHz))));
    l = std::min(18, std::max(4, l));
    p.fftSize = 1 << l;
    p.binHz = r.rateHz / p.fftSize;
    const double usable = c.cropFrac >= 0 ? 1.0 - 2.0 * std::min(0.45, c.cropFrac) : r.usableFrac;
    p.binsPerHop = std::max<size_t>(2, (size_t)std::floor(p.fftSize * usable) & ~(size_t)1);
    p.overlapBins = (size_t)std::floor(std::min(0.5, std::max(0.0, r.edgeOverlapFrac)) * (double)p.binsPerHop);
    p.settleSec = c.settleSec >= 0 ? c.settleSec : (r.nativeSweep ? r.nativeRetuneSec : r.retuneSec);
    p.dwellSec = std::max(c.dwellSec, r.minDwellSec);
    const double step = p.fftSize * 0.5;
    p.averages = std::max(1, (int)std::floor((p.dwellSec * r.rateHz - p.fftSize) / step) + 1);
    p.samplesPerHop = (size_t)(p.fftSize + (p.averages - 1) * step);
    std::vector<FreqRange> bands;
    for (const auto& b : c.bands) if (b.hiHz > b.loHz) bands.push_back(b);
    if (bands.empty()) return p;
    double lo = bands[0].loHz, hi = bands[0].hiHz;
    for (const auto& b : bands) { lo = std::min(lo, b.loHz); hi = std::max(hi, b.hiHz); }
    // HF direct sampling (RX-888): a band wholly below directMaxHz is one capture, so its hop is the whole band (no seams, no retune between
    // parts). Anything above it runs on the VHF tuner, whose IF passes ifBwHz at most, so the hops are that wide.
    if (r.directMaxHz > 0 && hi <= r.directMaxHz) {
        p.binsPerHop = std::min<size_t>(p.fftSize, std::max(p.binsPerHop, (size_t)std::floor((hi - lo) / p.binHz) + 1));
        p.overlapBins = 0;
    } else if (r.directMaxHz > 0 && r.ifBwHz > 0 && r.ifBwHz / p.binHz < (double)p.binsPerHop) {
        p.binsPerHop = std::max<size_t>(2, (size_t)(r.ifBwHz / p.binHz) & ~(size_t)1);
        p.overlapBins = (size_t)std::floor(std::min(0.5, std::max(0.0, r.edgeOverlapFrac)) * (double)p.binsPerHop);
    }
    p.startHz = lo;
    p.totalBins = std::min<size_t>((size_t)std::floor((hi - lo) / p.binHz) + 1, (size_t)8 << 20);
    p.mask.assign(p.totalBins, 0);
    for (const auto& e : c.exclusions) {
        const long a = std::max(0L, (long)std::ceil((e.loHz - lo) / p.binHz)), b = std::min((long)p.totalBins - 1, (long)std::floor((e.hiHz - lo) / p.binHz));
        for (long i = a; i <= b; i++) p.mask[i] = 1;
    }
    for (const auto& b : bands) {
        const size_t b0 = (size_t)std::max(0.0, std::floor((b.loHz - lo) / p.binHz + 0.5));
        const size_t b1 = std::min(p.totalBins, (size_t)std::floor((b.hiHz - lo) / p.binHz) + 1);
        auto emit = [&](size_t first, size_t nb) {
            Hop h;
            h.firstBin = first; h.nBins = nb;
            h.centerHz = lo + (first + p.binsPerHop / 2) * p.binHz;
            h.loHz = lo + first * p.binHz; h.hiHz = lo + (first + h.nBins - 1) * p.binHz;
            h.dcBin = r.dcMode == DcMode::None ? -1 : (int)(p.binsPerHop / 2);
            bool whole = false;
            for (const auto& e : c.exclusions) if (h.loHz >= e.loHz && h.hiHz <= e.hiHz) whole = true;
            if (whole) return;
            for (const auto& q : c.priority) if (h.hiHz >= q.loHz && h.loHz <= q.hiHz) h.priority = true;
            p.hops.push_back(h);
        };
        const size_t adv = std::max<size_t>(1, p.binsPerHop - p.overlapBins);
        if (p.overlapBins == 0 || b1 - b0 <= p.binsPerHop) {
            for (size_t first = b0; first < b1; first += p.binsPerHop) emit(first, std::min(p.binsPerHop, b1 - first));
        } else {   // overlapping hops; the last one is shifted back so it is a whole hop that ends at the end of the range
            for (size_t first = b0;; first += adv) {
                if (first + p.binsPerHop >= b1) { emit(b1 - p.binsPerHop, p.binsPerHop); break; }
                emit(first, p.binsPerHop);
            }
        }
    }
    std::sort(p.hops.begin(), p.hops.end(), [](const Hop& a, const Hop& b) { return a.firstBin < b.firstBin; });
    std::vector<int> prio;
    for (size_t i = 0; i < p.hops.size(); i++) if (p.hops[i].priority) prio.push_back((int)i);
    size_t pi = 0;
    int sinceP = 0;
    for (size_t i = 0; i < p.hops.size(); i++) {
        p.order.push_back((int)i);
        if (!prio.empty() && c.priorityEvery > 0 && ++sinceP >= c.priorityEvery) { p.order.push_back(prio[pi++ % prio.size()]); sinceP = 0; }
    }
    const double per = p.settleSec + (double)p.samplesPerHop / r.rateHz;
    p.passSec = per * (double)p.order.size();
    for (const Hop& h : p.hops) {
        size_t good = 0;
        for (size_t i = 0; i < h.nBins; i++) good += !p.mask[h.firstBin + i];
        p.coveredHz += (double)good * p.binHz;
    }
    p.mhzPerSec = p.passSec > 0 ? p.coveredHz / 1e6 / p.passSec : 0;
    return p;
}

std::vector<ChannelPower> channelise(const float* db, const float* fl, size_t n, double first, double binHz, double origin, double width, double lo, double hi) {
    std::vector<ChannelPower> out;
    if (!(width > 0) || !n) return out;
    long cur = 0;
    bool have = false;
    double sum = 0;
    ChannelPower cp;
    auto flush = [&] {
        if (!have || cp.bins <= 0) return;
        cp.meanDb = (float)(10.0 * std::log10(std::max(1e-30, sum / cp.bins)));
        out.push_back(cp);
    };
    for (size_t i = 0; i < n; i++) {
        const double f = first + i * binHz;
        if (f < lo || f > hi) continue;
        const long ch = (long)std::floor((f - origin) / width + 0.5);
        if (!have || ch != cur) {
            flush();
            have = true; cur = ch; sum = 0; cp = ChannelPower(); cp.centerHz = origin + ch * width; cp.snrDb = -1e9f;
        }
        sum += std::pow(10.0, db[i] / 10.0);
        cp.bins++;
        cp.peakDb = std::max(cp.peakDb, db[i]);
        cp.snrDb = std::max(cp.snrDb, db[i] - fl[i]);
    }
    flush();
    return out;
}

std::string guessMode(double hz, double bwHz) {
    (void)bwHz;
    if (hz >= 118e6 && hz <= 137e6) return "am";
    if (hz >= 225e6 && hz <= 400e6) return "am";   // the military UHF air band (AM; the 328.6 - 335.4 MHz glide slopes are AM too)
    return "fm";
}

}  // namespace fastscan
}  // namespace dect2

namespace dect2 {
namespace fastscan {

std::vector<int> revisitOrder(const std::vector<int>& weight) {
    struct K { double key; int hop; };
    std::vector<K> ks;
    for (size_t i = 0; i < weight.size(); i++) {
        const int w = std::max(1, weight[i]);
        for (int k = 0; k < w; k++) ks.push_back({((double)k + ((double)i + 0.5) / (double)weight.size()) / (double)w, (int)i});
    }
    std::stable_sort(ks.begin(), ks.end(), [](const K& a, const K& b) { return a.key < b.key; });
    std::vector<int> o;
    o.reserve(ks.size());
    for (const K& k : ks) o.push_back(k.hop);
    return o;
}

std::vector<int> hopWeights(const FastPlan& p, const std::vector<Hit>& hits, double nowSec, double recentSec, int factor) {
    std::vector<int> w(p.hops.size(), 1);
    if (factor < 2) return w;
    for (const Hit& h : hits) {
        if (!h.active && !(h.lastSeen > 0 && nowSec - h.lastSeen <= recentSec)) continue;
        for (size_t i = 0; i < p.hops.size(); i++)
            if (h.freqHz >= p.hops[i].loHz && h.freqHz <= p.hops[i].hiHz) w[i] = factor;
    }
    return w;
}

}  // namespace fastscan
}  // namespace dect2
