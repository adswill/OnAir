// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Channels tab's listening set. Pure logic, no UI and no audio: times are seconds on any steady clock the caller picks.
//
// A channel is a frequency inside the current radio span that is listened to. The hunt proves voice on a frequency (proveVoice): the channel
// at that frequency opens, or a new one is added when the set has room. A channel stays open for its hang after the last proof (tick closes it).
// Only open channels are audible; the mix is then: when any channel is soloed, only the soloed ones play (solo wins over mute);
// otherwise every open channel that is not muted plays.
//
// The set has no fixed size. reportCost() feeds the measured CPU cost of one channel; softLimit() is the number of channels the budget
// allows (no limit until a cost has been measured).
#pragma once
#include <algorithm>
#include <cmath>
#include <climits>
#include <string>
#include <vector>

namespace dect2::scan {

struct ListenChannel {
    int id = 0;
    double freqHz = 0;
    std::string mode;             // mode id, as the Hunt tab names it
    double bandwidthHz = 12500;
    double squelchDb = -40;
    double hangSec = 1.5;
    double levelDb = -200;        // latest level, set by the caller
    bool muted = false;
    bool solo = false;
    bool recording = false;       // a flag only: the audio writer is not part of this header
    bool open = false;            // voice proven and still inside the hang
    double lastVoiceSec = -1;     // time of the last proof; < 0 = never heard
};

class ChannelSet {
public:
    static constexpr int kNoLimit = INT_MAX;

    // budgetMs: the CPU time per frame the channels may use together (0: no budget)
    explicit ChannelSet(double budgetMs = 0) : budgetMs_(budgetMs) {}

    void setSpan(double centreHz, double spanHz) { centreHz_ = centreHz; spanHz_ = spanHz; }
    // A channel of this width is inside the span when its whole width is (no edge cut).
    bool inSpan(double freqHz, double bandwidthHz) const {
        return spanHz_ > 0 && std::fabs(freqHz - centreHz_) + bandwidthHz / 2 <= spanHz_ / 2;
    }

    // Measured CPU cost of one channel per frame (exponential average; the caller reports each frame).
    void reportCost(double msPerChannel) {
        cost_ = cost_ <= 0 ? msPerChannel : cost_ * 0.8 + msPerChannel * 0.2;
    }
    int softLimit() const {
        if (budgetMs_ <= 0 || cost_ <= 0) return kNoLimit;
        return std::max(1, static_cast<int>(budgetMs_ / cost_));
    }

    // Adds a listening channel. Returns its id; an existing channel within its bandwidth of freqHz is returned instead (no duplicate).
    // -1: outside the span, or the set is at its soft limit.
    int add(double freqHz, const std::string& mode, double bandwidthHz) {
        if (ListenChannel* e = channelAt(freqHz)) return e->id;
        if (!inSpan(freqHz, bandwidthHz) || static_cast<int>(ch_.size()) >= softLimit()) return -1;
        ListenChannel c;
        c.id = nextId_++;
        c.freqHz = freqHz;
        c.mode = mode;
        c.bandwidthHz = bandwidthHz;
        ch_.push_back(c);
        return c.id;
    }

    bool remove(int id) {
        auto it = std::find_if(ch_.begin(), ch_.end(), [id](const ListenChannel& c) { return c.id == id; });
        if (it == ch_.end()) return false;
        ch_.erase(it);
        return true;
    }

    // The hunt proved voice on freqHz at nowSec: opens (or adds, with mode) the channel. Returns its id, -1 when it cannot be listened to.
    int proveVoice(double freqHz, const std::string& mode, double bandwidthHz, double nowSec, double levelDb) {
        const int id = add(freqHz, mode, bandwidthHz);
        ListenChannel* c = find(id);
        if (!c) return -1;
        c->open = true;
        c->lastVoiceSec = nowSec;
        c->levelDb = levelDb;
        return id;
    }

    // Closes the channels whose hang has run out (the last proof is hangSec or more in the past).
    void tick(double nowSec) {
        for (ListenChannel& c : ch_)
            if (c.open && (c.lastVoiceSec < 0 || nowSec - c.lastVoiceSec >= c.hangSec)) c.open = false;
    }

    // Seconds of hang left on an open channel (0 when closed).
    double hangLeft(const ListenChannel& c, double nowSec) const {
        if (!c.open || c.lastVoiceSec < 0) return 0;
        return std::max(0.0, c.hangSec - (nowSec - c.lastVoiceSec));
    }

    bool anySolo() const {
        return std::any_of(ch_.begin(), ch_.end(), [](const ListenChannel& c) { return c.solo; });
    }
    // Open and passing the mix (solo wins over mute: a soloed channel plays even when muted).
    bool audible(int id) const {
        const ListenChannel* c = find(id);
        if (!c || !c->open) return false;
        return anySolo() ? c->solo : !c->muted;
    }
    void muteAll(bool on) { for (ListenChannel& c : ch_) c.muted = on; }

    ListenChannel* find(int id) {
        for (ListenChannel& c : ch_) if (c.id == id) return &c;
        return nullptr;
    }
    const ListenChannel* find(int id) const {
        for (const ListenChannel& c : ch_) if (c.id == id) return &c;
        return nullptr;
    }
    const std::vector<ListenChannel>& channels() const { return ch_; }
    int openCount() const {
        return static_cast<int>(std::count_if(ch_.begin(), ch_.end(), [](const ListenChannel& c) { return c.open; }));
    }

private:
    ListenChannel* channelAt(double freqHz) {
        for (ListenChannel& c : ch_)
            if (std::fabs(c.freqHz - freqHz) <= c.bandwidthHz / 2) return &c;
        return nullptr;
    }

    std::vector<ListenChannel> ch_;
    int nextId_ = 1;
    double centreHz_ = 0, spanHz_ = 0;
    double budgetMs_ = 0, cost_ = 0;
};

}  // namespace dect2::scan
