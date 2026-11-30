// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The gain slider below 0 dB: how far each radio can attenuate in hardware (software attenuation after the ADC cannot fix an overload),
// and what a slider value below 0 asks of the radio. Pure functions, no hardware. 0 dB is the radio's old slider floor: where a radio's
// floor is already its lowest hardware gain (LNA state and IF reduction at their maximum, HackRF stages at 0, Perseus / HF+ attenuator
// fully in), minDb stays 0 and there is nothing below it to give.
#pragma once
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace atten {

enum class Radio { SdrPlay, HackRf, Perseus, AirspyR2, AirspyHfPlus, Rx888, Pluto, BladeRf, LimeSdr, Usrp, RtlSdr };

// The lowest slider value (<= 0): the hardware attenuation below the old floor.
inline double minDb(Radio r) {
    switch (r) {
    case Radio::Rx888: return -31.5;    // the DAT-31 attenuator in front of the HF input (0 to 31.5 dB, 0.5 dB steps)
    case Radio::Pluto: return -1;       // the AD9361's manual gain starts at -1 dB
    case Radio::BladeRf: return -15;    // the LMS6002 / AD9361 range the driver already reports
    default: return 0;                  // already the hardware minimum (or no attenuator at all)
    }
}
inline bool hasAttenuator(Radio r) { return r != Radio::RtlSdr; }
inline const char* note(Radio r) {
    return r == Radio::RtlSdr ? "No attenuator: use an external one" : "";
}

// How far a slider value sits below the radio's top gain (<= 0 dB); never more gain for a lower slider value, outside the range it is clamped.
inline double belowTopDb(Radio r, double sliderDb, double maxDb) {
    return std::clamp(sliderDb, minDb(r), maxDb) - maxDb;
}

// RX888 MkII HF input: the attenuator the slider asks for, 0 to 31.5 dB in 0.5 dB steps; the Attenuator setting is the floor of it
inline double rx888AttDb(double sliderDb, double settingDb) {
    const double want = std::max(settingDb, sliderDb < 0 ? -sliderDb : 0.0);
    return std::clamp(std::round(want * 2) / 2, 0.0, 31.5);
}
// RX888 slider value that reaches the IF amplifier (never below its lowest step)
inline double rx888IfSliderDb(double sliderDb) { return std::max(sliderDb, 0.0); }

// PlutoSDR / AD9361: the manual gain written, within what the radio reports for this frequency (gmin, gmax)
inline double plutoGainDb(double sliderDb, double gmin, double gmax) { return std::min(gmax, std::max(gmin, sliderDb)); }

} // namespace atten
} // namespace dect2
