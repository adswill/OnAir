// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Pure state behind kit::advancedSection: a click on the arrow or the label flips the section open or closed.
// No ImGui here, so the rule is testable.
#pragma once

namespace kit::advanced {
inline bool toggled(bool open) { return !open; }
}
