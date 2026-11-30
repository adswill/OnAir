// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Draws a radar timeline inside the current ImGui window (see radar_timeline.h for the model).
#pragma once
#include "radar/radar_timeline.h"
#include <functional>
#include <string>

namespace dect2::radar {

// One row per emitter: its name (label), a bar from its first to its last hearing on a shared time axis, and its hit count.
void drawRadarTimeline(const RadarTimeline& tl, float rowH, const std::function<std::string(const RadarEmitter&)>& label);

} // namespace dect2::radar
