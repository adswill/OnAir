// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Pure rules of the analogue dial (Settings > Appearance > Meters): value -> needle angle, and the needle's moving-coil ballistics.
// No ImGui, so tests/app/test_dial_logic.cpp covers them. The drawing is kit::levelMeter (kit.cpp).
#pragma once
#include <algorithm>
#include <cmath>

namespace dial {

constexpr float kPi = 3.14159265f;
constexpr float kArcStart = 0.75f * kPi, kArcEnd = 2.25f * kPi;   // 135 deg .. 405 deg in ImGui's y-down angles: a 270 degree sweep, open at the bottom

// the position along the scale, 0 .. 1 (clamped). log: lo and hi must be > 0, a value at or below lo is 0
inline float fraction(float v, float lo, float hi, bool logScale = false) {
    if (!(hi > lo) || std::isnan(v)) return 0.f;
    float f;
    if (logScale && lo > 0.f) f = v <= lo ? 0.f : std::log(v / lo) / std::log(hi / lo);
    else f = (v - lo) / (hi - lo);
    return std::min(1.f, std::max(0.f, f));
}
inline float angle(float frac, float a0 = kArcStart, float a1 = kArcEnd) { return a0 + (a1 - a0) * std::min(1.f, std::max(0.f, frac)); }

// a moving-coil needle: a damped spring. Rising it is quick and a little under-damped (it overshoots by a few percent), falling it is slower
// and critically damped (no overshoot). The peak marker jumps up, stays kHold seconds, then sinks.
struct Needle {
    static constexpr float kUpOmega = 16.f, kUpZeta = 0.62f;   // rad/s, damping ratio: ~9% overshoot, ~0.15 s to reach the value
    static constexpr float kDownOmega = 5.f, kDownZeta = 1.0f; // ~1 s to fall
    static constexpr float kHold = 1.5f, kSink = 0.3f;         // peak marker: hold seconds, then fraction per second
    static constexpr float kMaxOvershoot = 1.12f;              // the needle never swings further than this over the full scale
    float pos = 0.f, vel = 0.f, peak = 0.f, peakAge = 0.f;
    bool primed = false, up = true;   // up: which ballistics apply; it flips only when the value is more than kFlip away, so the overshoot does not flip it
    static constexpr float kFlip = 0.1f;

    void step(float target, float dt) {
        target = std::min(1.f, std::max(0.f, std::isnan(target) ? 0.f : target));
        if (!primed) { pos = target; peak = target; primed = true; return; }   // the first frame lands on the value, no swing from zero
        dt = std::min(std::max(dt, 0.f), 0.25f);
        const int n = std::max(1, (int)std::ceil(dt / 0.004f));   // semi-implicit Euler at <= 4 ms: stable at any frame rate
        const float h = dt / (float)n;
        for (int i = 0; i < n; i++) {
            if (target - pos > kFlip) up = true; else if (pos - target > kFlip) up = false;
            const float w = up ? kUpOmega : kDownOmega, z = up ? kUpZeta : kDownZeta;
            vel += (w * w * (target - pos) - 2.f * z * w * vel) * h;
            pos += vel * h;
            if (pos > kMaxOvershoot) { pos = kMaxOvershoot; vel = std::min(vel, 0.f); }
            if (pos < 0.f) { pos = 0.f; vel = std::max(vel, 0.f); }
        }
        if (pos > peak) { peak = std::min(1.f, pos); peakAge = 0.f; }
        else { peakAge += dt; if (peakAge > kHold) peak = std::max(std::min(1.f, pos), peak - kSink * dt); }
    }
    float shown() const { return std::min(1.f, pos); }   // the needle as drawn (the case stops it at full scale)
};

}  // namespace dial
