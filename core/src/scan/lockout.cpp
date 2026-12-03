// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/lockout.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace dect2::scan {

double lockRecheckDelayS(int step) {
    static const double kSched[kLockScheduleSteps] = {3, 6, 12, 30, 60, 120, 300};
    return kSched[std::clamp(step, 0, kLockScheduleSteps - 1)];
}

bool LockoutBook::reportOpen(int64_t f, bool proven, double now) {
    LockRecord& r = rec_[f];
    if (proven) {
        ++r.provenHits;
        r.emptyOpens = 0;
        r.agingStep = 0;
        if (r.kind == LockKind::Auto) { r.kind = LockKind::None; r.lockedUntil = 0.0; }
        return false;
    }
    if (r.kind == LockKind::Perm) return false;
    ++r.emptyOpens;
    if (r.emptyOpens >= kLockEmptyLimit && !(r.kind == LockKind::Timed && now < r.lockedUntil)) {
        r.lockedUntil = now + lockRecheckDelayS(r.agingStep);
        if (r.agingStep < kLockScheduleSteps - 1) ++r.agingStep;
        r.kind = LockKind::Auto;
        return true;
    }
    return false;
}

void LockoutBook::lockPerm(int64_t f) {
    LockRecord& r = rec_[f];
    r.kind = LockKind::Perm;
    r.lockedUntil = std::numeric_limits<double>::infinity();
}

void LockoutBook::lockTimed(int64_t f, double now, double durationS) {
    LockRecord& r = rec_[f];
    r.kind = LockKind::Timed;
    r.lockedUntil = now + std::max(0.0, durationS);
}

void LockoutBook::unlock(int64_t f) { rec_.erase(f); }

bool LockoutBook::isLocked(int64_t f, double now) const {
    auto it = rec_.find(f);
    return it != rec_.end() && it->second.kind != LockKind::None && now < it->second.lockedUntil;
}

bool LockoutBook::isLockedNear(int64_t f, double tolHz, double now) const {
    if (isLocked(f, now)) return true;
    const int64_t tol = (int64_t)std::llround(std::max(0.0, tolHz));
    for (auto it = rec_.lower_bound(f - tol); it != rec_.end() && it->first <= f + tol; ++it)
        if (it->second.kind != LockKind::None && now < it->second.lockedUntil) return true;
    return false;
}

double LockoutBook::nextRecheck(int64_t f, double now) const {
    return isLocked(f, now) ? rec_.at(f).lockedUntil : -1.0;
}

LockKind LockoutBook::kind(int64_t f, double now) const {
    return isLocked(f, now) ? rec_.at(f).kind : LockKind::None;
}

const LockRecord* LockoutBook::record(int64_t f) const {
    auto it = rec_.find(f);
    return it == rec_.end() ? nullptr : &it->second;
}

void NoiseGuard::update(int band, double floorDb, double now) {
    auto& q = samples_[band];
    q.emplace_back(now, floorDb);
    while (!q.empty() && q.front().first < now - windowS_) q.pop_front();
}

double NoiseGuard::raiseDb(int band) const {
    auto it = samples_.find(band);
    if (it == samples_.end() || it->second.empty()) return 0.0;
    double lo = it->second.front().second;
    for (const auto& s : it->second) lo = std::min(lo, s.second);
    return std::clamp(it->second.back().second - lo, 0.0, capDb_);
}

}  // namespace dect2::scan
