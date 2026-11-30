// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The small trend plot of the RC link screens (ExpressLRS, MAVLink, Crossfire), one implementation for all of them.
#pragma once
#include "app.h"
#include "i18n/i18n.h"
#include <vector>

namespace rcui {

inline void chart(const char* title, const std::vector<float>& v, float lo, float hi) {
    ImGui::TextDisabled("%s", title);
    if (v.size() < 2) { ImGui::TextDisabled("%s", tr("no data yet")); return; }
    ImGui::PushID(title);
    ImGui::PushStyleColor(ImGuiCol_PlotLines, pal::accent());
    ImGui::PlotLines("##plot", v.data(), (int)v.size(), 0, nullptr, lo, hi, ImVec2(-1, 80 * gUi));
    ImGui::PopStyleColor();
    ImGui::PopID();
}

} // namespace rcui
