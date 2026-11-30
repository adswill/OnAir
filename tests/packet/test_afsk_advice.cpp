// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// afskAdvice(): the level hints of the APRS / Packet panel, at their thresholds.
#include "dect2/packet/afsk_advice.h"
using namespace dect2;
#include "../common/test_util.h"

static bool has(const std::vector<AfskHint>& h, AfskHintKind k) {
    for (const auto& x : h) if (x.kind == k) return true;
    return false;
}

int main() {
    // too low: only in FM-audio mode, below -40 dBFS, and not before anything was measured (-200)
    CHECK(has(afskAdvice(-45.f, -200.f, 0.f, true), AfskHintKind::TooLow), "-45 dBFS in FM audio is too low");
    CHECK(!has(afskAdvice(-35.f, -200.f, 0.f, true), AfskHintKind::TooLow), "-35 dBFS is fine");
    CHECK(!has(afskAdvice(-40.f, -200.f, 0.f, true), AfskHintKind::TooLow), "exactly -40 dBFS is not below -40");
    CHECK(!has(afskAdvice(-45.f, -200.f, 0.f, false), AfskHintKind::TooLow), "radio IQ input: no audio-level hint");
    CHECK(!has(afskAdvice(-200.f, -200.f, 0.f, true), AfskHintKind::TooLow), "nothing measured yet: no hint");

    // clipping: peak above -1 dBFS, FM-audio mode only
    CHECK(has(afskAdvice(-20.f, -0.5f, 0.f, true), AfskHintKind::Clipping), "-0.5 dBFS peak clips");
    CHECK(!has(afskAdvice(-20.f, -1.f, 0.f, true), AfskHintKind::Clipping), "exactly -1 dBFS is not above -1");
    CHECK(!has(afskAdvice(-20.f, -3.f, 0.f, true), AfskHintKind::Clipping), "-3 dBFS peak is fine");
    CHECK(!has(afskAdvice(-20.f, -0.5f, 0.f, false), AfskHintKind::Clipping), "radio IQ input: no clipping hint");
    CHECK(!has(afskAdvice(-20.f, -200.f, 0.f, true), AfskHintKind::Clipping), "no peak measured yet: no hint");

    // twist: |balance| above 6 dB, either sign, in both modes
    auto tw = afskAdvice(-20.f, -200.f, -7.5f, false);
    CHECK(has(tw, AfskHintKind::Twist), "-7.5 dB balance is reported");
    if (has(tw, AfskHintKind::Twist)) CHECK(tw.back().twistDb == -7.5f, "the balance is passed through");
    CHECK(has(afskAdvice(-20.f, -200.f, 7.f, true), AfskHintKind::Twist), "+7 dB balance is reported");
    CHECK(!has(afskAdvice(-20.f, -200.f, 6.f, true), AfskHintKind::Twist), "exactly 6 dB is not above 6");
    CHECK(!has(afskAdvice(-20.f, -200.f, -5.f, true), AfskHintKind::Twist), "-5 dB (a pre-emphasised transmitter) is normal");

    // nothing wrong: no hints at all
    CHECK(afskAdvice(-20.f, -6.f, 0.f, true).empty(), "healthy input gives no hints");

    // several at once
    CHECK(afskAdvice(-20.f, -0.2f, 9.f, true).size() == 2, "clipping and twist together");
    CHECK(afskAdvice(-50.f, -200.f, 9.f, true).size() == 2, "too low and twist together");

    return testSummary("afsk_advice");
}
