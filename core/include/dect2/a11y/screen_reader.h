// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screen reader support (#667): whether it is on. Until the user sets the Settings switch, a screen reader that is running turns it on
// (VoiceOver on macOS, the Windows screen reader flag; Linux has no check). Once the user has set the switch, the switch decides.
#pragma once

namespace dect2 {
namespace screen_reader {

inline bool screenReaderOn(bool userSet, bool userOn, bool systemRunning) { return userSet ? userOn : systemRunning; }

}  // namespace screen_reader
}  // namespace dect2
