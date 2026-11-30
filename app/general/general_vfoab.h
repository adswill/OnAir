// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// General receiver: two stored frequencies, A and B, for store, recall and swap. Plain logic (no ImGui, no App): the screen calls these and
// tests them in tests/app/test_general_vfoab.cpp. A slot holds 0 when it is empty.
#pragma once

namespace genvfoab {

enum class Slot { A, B };

class VfoAB {
public:
    // keep mhz in the slot (0 empties it)
    void store(Slot s, double mhz) { mhz_[index(s)] = mhz; }
    // the frequency in the slot in MHz, or -1 when the slot is empty
    double recall(Slot s) const { return mhz_[index(s)] > 0.0 ? mhz_[index(s)] : -1.0; }
    // exchange A and B (empty slots swap too)
    void swap() {
        const double t = mhz_[0];
        mhz_[0] = mhz_[1];
        mhz_[1] = t;
    }
private:
    static int index(Slot s) { return s == Slot::A ? 0 : 1; }
    double mhz_[2] = {0.0, 0.0};
};

}  // namespace genvfoab
