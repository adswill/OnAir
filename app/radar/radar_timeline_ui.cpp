// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "radar/radar_timeline_ui.h"
#include "i18n/i18n.h"
#include "imgui.h"
#include "ui/kit/theme_tokens.h"
#include "ui/scale.h"
#include <algorithm>
#include <cstdio>

namespace dect2::radar {

void drawRadarTimeline(const RadarTimeline& tl, float rowH, const std::function<std::string(const RadarEmitter&)>& label) {
    if (tl.size() == 0) { ImGui::TextDisabled("%s", tr("no radar heard yet")); return; }
    double t0 = tl.emitters().front().firstHeard, t1 = t0;
    for (const RadarEmitter& e : tl.emitters()) { t0 = std::min(t0, e.firstHeard); t1 = std::max(t1, e.lastHeard); }
    const double span = std::max(1.0, t1 - t0);
    const ImU32 bar = kit::u32(kit::tokens().ok);
    const float pad = 3 * gUi;

    if (!ImGui::BeginTable("##radartl", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV)) return;
    ImGui::TableSetupColumn(tr("Radar"), ImGuiTableColumnFlags_WidthFixed, 160 * gUi);
    ImGui::TableSetupColumn(tr("Heard"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Hits"), ImGuiTableColumnFlags_WidthFixed, 56 * gUi);
    ImGui::TableHeadersRow();
    for (const RadarEmitter& e : tl.emitters()) {
        ImGui::TableNextRow(0, rowH);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(label(e).c_str());
        ImGui::TableNextColumn();
        const ImVec2 c = ImGui::GetCursorScreenPos();
        const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const float x0 = c.x + (float)((e.firstHeard - t0) / span) * w;
        const float x1 = std::max(x0 + 2 * gUi, c.x + (float)((e.lastHeard - t0) / span) * w);
        const ImVec2 r0(x0, c.y + pad), r1(x1, c.y + rowH - pad);
        ImGui::GetWindowDrawList()->AddRectFilled(r0, r1, bar);
        if (ImGui::IsMouseHoveringRect(ImVec2(c.x, c.y), ImVec2(c.x + w, c.y + rowH))) {
            ImGui::SetTooltip("%s %.1f s, %s %.1f s", tr("first"), e.firstHeard, tr("last"), e.lastHeard);
        }
        ImGui::Dummy(ImVec2(w, rowH));
        ImGui::TableNextColumn(); ImGui::Text("%d", e.hits);
    }
    ImGui::EndTable();
}

} // namespace dect2::radar
