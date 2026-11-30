// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Opening detector for propagation beacons (Aurora, sporadic-E, TEP): turns one beacon's readings, one per check, into
// "opening started" and "opening ended" events. Pure logic, no GUI, no I/O. Tests: tests/propopen/test_propnotify.cpp
//
// A reading is "heard" when its SNR (dB) is at least marginDb; NaN means not heard. An opening starts after `checks`
// consecutive heard readings and ends after `checks` consecutive readings below marginDb - hysteresisDb. Readings between
// those two thresholds change nothing, so a beacon hovering at the margin does not flap on and off.
#pragma once
#include <cmath>

namespace dect2 {
namespace propopen {

enum class OpeningEvent { None, Started, Ended };

struct OpeningConfig {
    double marginDb = 6.0;      // SNR (dB) a beacon must reach to count as heard
    double hysteresisDb = 3.0;  // once open, it counts as gone only below marginDb - hysteresisDb
    int checks = 2;             // consecutive checks needed for a start or an end
};

class OpeningDetector {
public:
    explicit OpeningDetector(OpeningConfig c = {}) : cfg_(c) {
        if (cfg_.checks < 1) cfg_.checks = 1;
        if (cfg_.hysteresisDb < 0) cfg_.hysteresisDb = 0;
    }
    // One reading (one check of the beacon). Returns the event it causes; None on almost every reading.
    OpeningEvent update(double snrDb) {
        const bool nan = std::isnan(snrDb);
        if (!open_) {
            run_ = (!nan && snrDb >= cfg_.marginDb) ? run_ + 1 : 0;
            if (run_ >= cfg_.checks) { open_ = true; run_ = 0; return OpeningEvent::Started; }
        } else {
            run_ = (nan || snrDb < cfg_.marginDb - cfg_.hysteresisDb) ? run_ + 1 : 0;
            if (run_ >= cfg_.checks) { open_ = false; run_ = 0; return OpeningEvent::Ended; }
        }
        return OpeningEvent::None;
    }
    bool open() const { return open_; }
    void reset() { open_ = false; run_ = 0; }

private:
    OpeningConfig cfg_;
    bool open_ = false;
    int run_ = 0;   // consecutive readings toward the next transition
};

}  // namespace propopen
}  // namespace dect2
