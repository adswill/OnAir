// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Autonomous airband scanning: see airband_auto.h.
#include "dect2/airband/airband_auto.h"
#include "dect2/airband/airband_store.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace dect2 {
namespace {
constexpr size_t kLearnMax = 512;
constexpr double kNeighbourHz = 9000, kNeighbourDb = 12;   // a carrier this much weaker, this close to an active one is its splatter
constexpr float kHotScore = 3.f;
bool same(double a, double b) { return std::fabs(a - b) < 600; }
}   // namespace

// ---------------------------------------------------------------- AirbandAuto

std::vector<double> AirbandAuto::guardList() { return {121.500e6, 243.000e6}; }
bool AirbandAuto::isGuard(double f) { for (double g : guardList()) if (std::fabs(f - g) < 600) return true; return false; }

AirbandLearned* AirbandAuto::find(double f) { for (auto& l : learn_) if (same(l.freqHz, f)) return &l; return nullptr; }
const AirbandLearned* AirbandAuto::find(double f) const { for (const auto& l : learn_) if (same(l.freqHz, f)) return &l; return nullptr; }
bool AirbandAuto::continuous(double f) const { const AirbandLearned* l = find(f); return l && l->continuous; }
float AirbandAuto::score(double f) const { const AirbandLearned* l = find(f); return l ? l->score : 0.f; }

void AirbandAuto::markContinuous(double f) {
    AirbandLearned* l = find(f);
    if (!l) { learn_.push_back({f, 0.f, 0, false}); l = &learn_.back(); }
    l->continuous = true;
}

void AirbandAuto::noteTransmission(double f, double dur) {
    if (!std::isfinite(f)) return;
    AirbandLearned* l = find(f);
    if (!l) {
        if (learn_.size() >= kLearnMax) {   // the least heard goes
            size_t w = 0;
            for (size_t i = 1; i < learn_.size(); i++) if (learn_[i].score < learn_[w].score) w = i;
            learn_.erase(learn_.begin() + (long)w);
        }
        learn_.push_back({f, 0.f, 0, false});
        l = &learn_.back();
    }
    l->opens++;
    l->score = std::min(100.f, l->score + 1.f + (float)std::min(dur, 10.0) * 0.5f);
    if (dur < 20) l->continuous = false;   // it was keyed after all
}

AirbandAutoStep AirbandAuto::step(double now, const std::vector<AirbandSeen>& seen, const std::vector<AirbandAutoView>& cur, double lo, double hi) {
    AirbandAutoStep out;
    for (auto& l : learn_) l.score *= 0.9995f;   // fades over about an hour of 0.25 s steps
    // 1. channels that go
    std::vector<AirbandAutoView> keep;
    for (const auto& v : cur) {
        const bool guard = isGuard(v.freqHz);
        const double lastSign = std::max(v.lastEndSec, v.madeSec);
        const double idle = now - lastSign;
        const double hold = v.pinned ? (v.lastEndSec >= 0 ? kKeepSec : 20.0) : (score(v.freqHz) >= 5.f ? kKeepHotSec : kKeepSec);
        if (!v.active && !(guard && on_) && idle > hold) out.drop.push_back(v.freqHz);
        else keep.push_back(v);
    }
    if (!on_) return out;
    // 2. carriers that key up
    auto have = [&](double f) { for (const auto& v : keep) if (same(v.freqHz, f)) return true; return false; };
    std::vector<const AirbandSeen*> cand;
    for (const auto& s : seen) {
        if (!s.activeNow || s.freqHz < lo || s.freqHz > hi || have(s.freqHz)) continue;
        const bool hot = score(s.freqHz) >= kHotScore || isGuard(s.freqHz);
        if (s.hits < (hot ? 1u : 2u)) continue;
        cand.push_back(&s);
    }
    std::sort(cand.begin(), cand.end(), [](const AirbandSeen* a, const AirbandSeen* b) { return a->excessDb > b->excessDb; });
    std::vector<const AirbandSeen*> taken;
    for (const AirbandSeen* c : cand) {
        // splatter or a heterodyne of a much stronger neighbour
        bool dup = false;
        for (const AirbandSeen* t : taken) if (std::fabs(t->freqHz - c->freqHz) < kNeighbourHz && t->excessDb >= c->excessDb + kNeighbourDb) dup = true;
        for (const auto& v : keep) if (v.active && std::fabs(v.freqHz - c->freqHz) < kNeighbourHz && v.peakExcessDb >= c->excessDb + kNeighbourDb) dup = true;
        if (dup) continue;
        taken.push_back(c);
    }
    size_t n = keep.size();
    auto room = [&]() {
        if (n < kAirbandAutoMax) return true;
        // the quietest idle one makes room
        int w = -1; double wt = 1e30;
        for (size_t i = 0; i < keep.size(); i++) {
            const auto& v = keep[i];
            if (v.active || v.pinned || isGuard(v.freqHz)) continue;
            bool dropped = false;
            for (double d : out.drop) dropped |= same(d, v.freqHz);
            if (dropped) continue;
            const double t = std::max(v.lastEndSec, v.madeSec);
            if (now - t < 5) continue;
            if (t < wt) { wt = t; w = (int)i; }
        }
        if (w < 0) return false;
        out.drop.push_back(keep[(size_t)w].freqHz);
        keep.erase(keep.begin() + w);
        n--;
        return true;
    };
    for (const AirbandSeen* c : taken) {
        if (!room()) break;
        AirbandChannel ch; ch.freqHz = c->freqHz; ch.is833 = c->is833; ch.label = "auto"; ch.priority = isGuard(c->freqHz);
        out.add.push_back(ch);
        AirbandAutoView v; v.freqHz = c->freqHz; v.madeSec = now; keep.push_back(v);
        n++;
    }
    // 3. the guard channels are always open
    for (double g : guardList()) {
        if (g < lo || g > hi || have(g)) continue;
        bool queued = false;
        for (const auto& a : out.add) queued |= same(a.freqHz, g);
        if (queued) continue;
        if (!room()) break;
        AirbandChannel ch; ch.freqHz = g; ch.is833 = false; ch.label = "guard"; ch.priority = true;
        out.add.push_back(ch);
        n++;
    }
    return out;
}

std::string AirbandAuto::save() const { return airbandLearnedEncode(learn_); }

bool AirbandAuto::load(const std::string& s) {
    if (s.compare(0, 3, "l1:") != 0) return false;
    learn_ = airbandLearnedDecode(s);
    return true;
}

// ---------------------------------------------------------------- capture windows

double airbandWindowSpanHz(double rate) { return rate > 0 ? 0.8 * rate : 0; }

namespace {
constexpr double kDcHalfHz = 12500;   // a channel closer than this to the capture centre sits in the DC spike
constexpr double kNudgeStepHz = 6250;
bool dcFree(double c, const std::vector<double>& f) { for (double x : f) if (std::fabs(x - c) < kDcHalfHz) return false; return true; }
bool within(double c, const std::vector<double>& f, double half) { for (double x : f) if (std::fabs(x - c) > half + 1e-3) return false; return true; }
}   // namespace

std::vector<AirbandWindow> planWindows(const std::vector<double>& chan, double rate, double bandLo, double bandHi, const std::vector<double>& prio, bool withGuard) {
    std::vector<AirbandWindow> out;
    const double span = airbandWindowSpanHz(rate);
    if (span < 4 * kDcHalfHz) return out;
    struct E { double f; size_t idx; };
    std::vector<E> e;
    for (size_t i = 0; i < chan.size(); i++) if (std::isfinite(chan[i]) && chan[i] >= bandLo && chan[i] <= bandHi) e.push_back({chan[i], i});
    const double g = 121.5e6;
    bool haveGuard = !withGuard || g < bandLo || g > bandHi;
    for (const auto& x : e) haveGuard |= std::fabs(x.f - g) < 600;
    const bool addGuard = !haveGuard;
    if (addGuard) e.push_back({g, (size_t)-1});
    std::sort(e.begin(), e.end(), [](const E& a, const E& b) { return a.f < b.f; });
    const double pack = span - 4 * kDcHalfHz;   // room to nudge the centre off a channel
    size_t i = 0;
    while (i < e.size()) {
        size_t j = i;
        while (j + 1 < e.size() && e[j + 1].f - e[i].f <= pack) j++;
        for (;; j--) {
            std::vector<double> f;
            for (size_t k = i; k <= j; k++) f.push_back(e[k].f);
            const double mid = 0.5 * (f.front() + f.back());
            bool ok = false; double c = mid;
            for (int n = 0; n <= 8 && !ok; n++) {
                for (int sgn : {1, -1}) {
                    const double t = mid + sgn * n * kNudgeStepHz;
                    if (within(t, f, span / 2) && dcFree(t, f)) { c = t; ok = true; break; }
                    if (n == 0) break;
                }
            }
            if (!ok && j > i) continue;   // too tight: leave the last channel to the next window
            AirbandWindow w;
            w.centerHz = c; w.loHz = c - span / 2; w.hiHz = c + span / 2; w.freqs = f;
            for (size_t k = i; k <= j; k++) {
                if (e[k].idx == (size_t)-1) { w.guard = true; w.priority = true; continue; }
                w.members.push_back(e[k].idx);
                for (double p : prio) if (std::fabs(p - e[k].f) < 600) w.priority = true;
            }
            out.push_back(w);
            i = j + 1;
            break;
        }
    }
    return out;
}

std::vector<AirbandWindow> planGapWindows(const std::vector<AirbandWindow>& listed, double rate, double bandLo, double bandHi) {
    std::vector<AirbandWindow> out;
    const double span = airbandWindowSpanHz(rate);
    if (span <= 0 || bandHi <= bandLo) return out;
    std::vector<std::pair<double, double>> cov;
    for (const auto& w : listed) cov.push_back({w.loHz, w.hiHz});
    std::sort(cov.begin(), cov.end());
    std::vector<std::pair<double, double>> gaps;
    double at = bandLo;
    for (const auto& c : cov) {
        if (c.second <= at) continue;
        if (c.first > at) gaps.push_back({at, std::min(c.first, bandHi)});
        at = std::max(at, c.second);
        if (at >= bandHi) break;
    }
    if (at < bandHi) gaps.push_back({at, bandHi});
    for (const auto& gp : gaps) {
        const double len = gp.second - gp.first;
        if (len < 0.1 * span) continue;   // a sliver next to a listed window is seen from there
        const int n = std::max(1, (int)std::ceil(len / span - 1e-9));
        for (int k = 0; k < n; k++) {
            AirbandWindow w;
            w.centerHz = gp.first + (k + 0.5) * len / n;
            w.loHz = w.centerHz - span / 2; w.hiHz = w.centerHz + span / 2;
            w.gap = true;
            out.push_back(w);
        }
    }
    return out;
}

// ---------------------------------------------------------------- AirbandHopper

void AirbandHopper::plan(double span) {
    if (list_) { list_ = false; grp_.clear(); spanKey_ = 0; }
    const double bw = kBandHiHz - kBandLoHz;
    const int n = span <= 0 ? 1 : std::max(1, (int)std::ceil(bw / span - 1e-9));
    const double key = n;
    if (key == spanKey_ && grp_.size() == (size_t)n) return;
    spanKey_ = key;
    grp_.assign((size_t)n, G());
    const double w = bw / n;
    for (int i = 0; i < n; i++) {
        G& g = grp_[(size_t)i];
        g.lo = kBandLoHz + i * w; g.hi = g.lo + w; g.center = 0.5 * (g.lo + g.hi);
    }
    cur_ = 0; arrive_ = 0; waiting_ = false;
}

void AirbandHopper::seed(const std::vector<AirbandLearned>& l) {
    for (auto& g : grp_) g.act = 0;
    for (const auto& x : l) {
        for (auto& g : grp_) if (x.freqHz >= g.lo && x.freqHz < g.hi) g.act += std::min(x.score, 10.f) * 0.2;
    }
}

void AirbandHopper::locate(double centerHz, double clock) {
    if (grp_.empty()) return;
    size_t best = 0;
    for (size_t i = 1; i < grp_.size(); i++) if (std::fabs(grp_[i].center - centerHz) < std::fabs(grp_[best].center - centerHz)) best = i;
    cur_ = best; arrive_ = clock; waiting_ = false; lastOpen_ = -1e9;
    grp_[cur_].heard = false;
}

void AirbandHopper::noteActivity(double f, double clock) {
    (void)clock;
    if (cur_ < grp_.size() && f >= grp_[cur_].lo - 1 && f < grp_[cur_].hi + 1) { grp_[cur_].act += 1; grp_[cur_].heard = true; return; }
    for (size_t i = 0; i < grp_.size(); i++) {
        if (f >= grp_[i].lo - 1 && f < grp_[i].hi + 1) { grp_[i].act += 1; break; }
    }
}

double AirbandHopper::dwellSec() const {
    if (cur_ >= grp_.size()) return kMinDwell;
    const G& g = grp_[cur_];
    if (list_ && !g.gap) return g.act > 0 ? std::min(kMaxDwell, kListDwell + 1.5 * std::min(g.act, 4.0)) : kListDwell;   // a dead listed window is judged fast
    return std::min(kMaxDwell, kMinDwell + 1.5 * std::min(g.act, 4.0));
}

double AirbandHopper::score(size_t i, double clock) const {
    const G& g = grp_[i];
    const double age = std::min(clock - g.lastVisit, 600.0);
    double p = age * (1.0 + g.act) / (1.0 + g.dead);
    if (g.gap) p *= kGapShare;
    if (age >= (g.gap ? 2 * kRevisitMax : kRevisitMax)) p *= 100;
    if (g.prio && hops_ - g.visitHop >= kPrioEvery) p *= 1000;   // a priority window is looked at every kPrioEvery hops at the latest
    return p;
}

int AirbandHopper::peekNext(double clock) const {
    if (grp_.size() < 2) return -1;
    int best = -1; double bp = -1;
    for (size_t i = 0; i < grp_.size(); i++) {
        if (i == cur_) continue;
        const double p = score(i, clock);
        if (p > bp) { bp = p; best = (int)i; }
    }
    return best;
}

void AirbandHopper::planList(const std::vector<AirbandWindow>& w) {
    bool same = list_ && w.size() == grp_.size();
    for (size_t i = 0; same && i < w.size(); i++) same = std::fabs(w[i].centerHz - grp_[i].center) < 1 && w[i].gap == grp_[i].gap && w[i].priority == grp_[i].prio;
    if (same) return;
    list_ = true; spanKey_ = -1;
    grp_.assign(w.size(), G());
    for (size_t i = 0; i < w.size(); i++) {
        G& g = grp_[i];
        g.lo = w[i].loHz; g.hi = w[i].hiHz; g.center = w[i].centerHz; g.gap = w[i].gap; g.prio = w[i].priority;
    }
    cur_ = 0; arrive_ = 0; waiting_ = false; hops_ = 0;
}

int AirbandHopper::tick(double clock, bool anyOpen, double centerHz) {
    if (grp_.size() < 2) return -1;
    if (waiting_) {
        if (clock - askedAt_ < 3.0) return -1;
        locate(centerHz, clock);   // the retune never came: where the radio really is
        return -1;
    }
    const double elapsed = clock - arrive_ - (list_ ? kSettleSec : 0.0);
    if (anyOpen) lastOpen_ = clock;
    if (elapsed < kOpenMax && (anyOpen || clock - lastOpen_ < kOpenGrace)) return -1;
    if (elapsed < dwellSec()) return -1;
    G& me = grp_[cur_];
    me.dead = me.heard ? 0 : std::min(me.dead + 1, 6);
    me.act *= 0.9;
    me.lastVisit = clock;
    me.visitHop = hops_;
    size_t best = cur_;
    double bp = -1;
    for (size_t i = 0; i < grp_.size(); i++) {
        if (i == cur_) continue;
        const double p = score(i, clock);
        if (p > bp) { bp = p; best = i; }
    }
    if (best == cur_) return -1;
    lastBusy_ = grp_[best].act >= 1.0;
    cur_ = best; waiting_ = true; askedAt_ = clock; hops_++;
    return (int)best;
}

} // namespace dect2
