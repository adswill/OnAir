// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What the hunt does with a proven hit when it has two radios. scannerIsMain: the radio that sweeps is the one the app listens with (one radio:
// it parks, as before). Otherwise the sweep radio never stops: a hit is taken by the main receiver, unless the main receiver is busy with a
// held hit, then the catch only goes to the log. Pure logic, no radio: tests/scan/test_scan_two_radio.cpp.
#pragma once

namespace dect2 {
namespace scan {

enum class TwoRadioAct { Park, TuneMain, LogOnly };

inline TwoRadioAct twoRadioAct(bool scannerIsMain, bool hitActive) {
    if (scannerIsMain) return TwoRadioAct::Park;
    return hitActive ? TwoRadioAct::LogOnly : TwoRadioAct::TuneMain;
}

}  // namespace scan
}  // namespace dect2
