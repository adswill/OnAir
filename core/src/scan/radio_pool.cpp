// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/radio_pool.h"
#include "dect2/sweep/sweep.h"
#include <algorithm>

namespace dect2::scan {

bool RadioPool::covers(const Radio& r, const Catch& c) const {
    double half = c.bandwidthHz / 2;
    return r.enabled && c.freqHz - half >= r.caps.loHz && c.freqHz + half <= r.caps.hiHz;
}

const Radio* RadioPool::find(int id) const {
    for (const auto& r : radios_) if (r.id == id) return &r;
    return nullptr;
}

int RadioPool::scannerId() const {
    for (const auto& r : radios_) if (r.role == RadioRole::Scan) return r.id;
    return -1;
}

bool RadioPool::scannerParked() const {
    for (const auto& r : radios_) if (r.role == RadioRole::Scan) return r.hasTask;
    return false;
}

// Scan: lowest hop latency, then widest bandwidth, then lowest id. The rest alternate Listen, Decode, Listen, ...
// A radio that is busy keeps its role until it is released (a parked scanner stays the scanner).
void RadioPool::recomputeRoles() {
    std::vector<Radio*> en;
    for (auto& r : radios_) {
        if (!r.enabled) { r.role = RadioRole::Off; continue; }
        en.push_back(&r);
    }
    if (!autoRoles_) return;   // the roles the user picked stay as they are
    Radio* scan = nullptr;
    for (auto* r : en) if (r->hasTask && r->role == RadioRole::Scan) scan = r;   // parked scanner stays
    if (!scan) {
        for (auto* r : en) {
            if (r->hasTask) continue;   // a radio holding a listen task is not pulled away from it
            if (!scan || r->caps.hopLatencyMs < scan->caps.hopLatencyMs ||
                (r->caps.hopLatencyMs == scan->caps.hopLatencyMs &&
                 (r->caps.bandwidthHz > scan->caps.bandwidthHz ||
                  (r->caps.bandwidthHz == scan->caps.bandwidthHz && r->id < scan->id)))) scan = r;
        }
    }
    int n = 0;
    for (auto* r : en) {
        if (r == scan) { r->role = RadioRole::Scan; continue; }
        if (r->hasTask) continue;       // keeps its current role while working
        r->role = (n++ % 2 == 0) ? RadioRole::Listen : RadioRole::Decode;
    }
    // a working radio that never got a non-scan role (only possible when it was the scanner) becomes a listener
    for (auto* r : en) if (r != scan && r->role == RadioRole::Scan) r->role = RadioRole::Listen;
}

Radio* RadioPool::pickFree(const Catch& c) {
    RadioRole first = c.dataMode ? RadioRole::Decode : RadioRole::Listen;
    RadioRole second = c.dataMode ? RadioRole::Listen : RadioRole::Decode;
    for (RadioRole want : {first, second})
        for (auto& r : radios_)
            if (r.role == want && !r.busy && covers(r, c)) return &r;
    return nullptr;
}

void RadioPool::enqueue(const Catch& c) {
    auto it = std::find_if(queue_.begin(), queue_.end(), [&](const Catch& q) {
        return q.priority < c.priority || (q.priority == c.priority && q.atMs > c.atMs);
    });
    queue_.insert(it, c);
}

// Hands a catch to a radio: the task is recorded and the radio's real source (if any) is retuned to the catch frequency.
// Capture stays with the consumer (the listener or decoder), the pool only moves the tuner.
void RadioPool::start(Radio& r, const Catch& c) {
    r.busy = r.hasTask = true;
    r.task = c;
    r.lastRetuneOk = false;
    if (!r.source) return;
    std::string err;
    r.lastRetuneOk = r.source->retune(c.freqHz, err);
}

void RadioPool::setSource(int id, sweep::SweepSource* src) {
    for (auto& r : radios_) if (r.id == id) r.source = src;
}

Dispatch RadioPool::onCatch(const Catch& c) {
    bool anyCovers = false;
    for (const auto& r : radios_) anyCovers = anyCovers || covers(r, c);
    if (!anyCovers) return {Dispatch::Kind::Skipped, -1};
    if (queue_.empty()) {
        if (Radio* r = pickFree(c)) {
            start(*r, c);
            return {Dispatch::Kind::Assigned, r->id};
        }
        // no free listener: the scanner itself stops on the catch (single-radio behaviour)
        for (auto& r : radios_)
            if (r.role == RadioRole::Scan && !r.busy && covers(r, c)) {
                start(r, c);
                return {Dispatch::Kind::Parked, r.id};
            }
    }
    enqueue(c);
    return {Dispatch::Kind::Queued, -1};
}

void RadioPool::drainQueue() {
    for (size_t i = 0; i < queue_.size();) {
        Radio* r = pickFree(queue_[i]);
        if (!r) {
            // a free scanner may take it when nothing else can
            for (auto& s : radios_)
                if (s.role == RadioRole::Scan && !s.busy && covers(s, queue_[i])) { r = &s; break; }
        }
        if (!r) { ++i; continue; }
        start(*r, queue_[i]);
        queue_.erase(queue_.begin() + i);
    }
}

void RadioPool::release(int radioId) {
    for (auto& r : radios_)
        if (r.id == radioId) { r.busy = r.hasTask = false; r.task = Catch{}; }
    recomputeRoles();
    drainQueue();
}

void RadioPool::addRadio(int id, const RadioCaps& caps) {
    if (find(id)) return;
    Radio r;
    r.id = id;
    r.caps = caps;
    radios_.push_back(r);
    recomputeRoles();
    drainQueue();
}

void RadioPool::setEnabled(int id, bool enabled) {
    for (auto& r : radios_) {
        if (r.id != id) continue;
        r.enabled = enabled;
        if (enabled && r.role == RadioRole::Off) r.role = RadioRole::Listen;
        if (!enabled && r.hasTask) { enqueue(r.task); r.busy = r.hasTask = false; r.task = Catch{}; }
    }
    recomputeRoles();
    drainQueue();
}

void RadioPool::setAutoRoles(bool on) {
    autoRoles_ = on;
    recomputeRoles();
    drainQueue();
}

void RadioPool::setRole(int id, RadioRole role) {
    Radio* target = nullptr;
    for (auto& r : radios_) if (r.id == id) target = &r;
    if (!target) return;
    autoRoles_ = false;
    if (role == RadioRole::Off) { setEnabled(id, false); return; }
    if (role == RadioRole::Scan)
        for (auto& r : radios_) if (r.id != id && r.role == RadioRole::Scan) r.role = RadioRole::Listen;
    target->enabled = true;
    target->role = role;
    drainQueue();
}

bool RadioPool::removeRadio(int id) {
    auto it = std::find_if(radios_.begin(), radios_.end(), [&](const Radio& r) { return r.id == id; });
    if (it == radios_.end()) return false;
    if (it->hasTask) enqueue(it->task);
    radios_.erase(it);
    recomputeRoles();
    drainQueue();
    return true;
}

}  // namespace dect2::scan
