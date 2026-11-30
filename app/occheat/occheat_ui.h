// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The occupancy monitor's grid: one filled rectangle per cell, the busy share as the accent's opacity (no data: the empty tone). The
// hover shows the time of day, the share and the sample count. Colours come from pal:: and kit::tokens() only.
#pragma once
#include "imgui.h"
#include "dect2/occheat/occheat.h"
#include "i18n/i18n.h"
#include "ui/kit/theme_tokens.h"
#include "ui/theme.h"

namespace occheat_ui {

// draws the grid at `origin`; each cell is `cell` pixels with `gap` between cells
inline void drawGrid(const dect2::occheat::Heat& h, ImVec2 origin, ImVec2 cell, float gap) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 empty = kit::u32(kit::tokens().bg1);
    const int rows = h.rows(), cols = h.cols();
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            const double p = h.percent(r, c);
            const ImU32 col = p < 0 ? empty : kit::u32(pal::accent(static_cast<float>(0.12 + 0.88 * p / 100.0)));
            const ImVec2 a(origin.x + c * (cell.x + gap), origin.y + r * (cell.y + gap));
            dl->AddRectFilled(a, ImVec2(a.x + cell.x, a.y + cell.y), col);
        }
    }
    const ImVec2 end(origin.x + cols * (cell.x + gap), origin.y + rows * (cell.y + gap));
    if (rows < 1 || cols < 1 || !ImGui::IsMouseHoveringRect(origin, end)) return;
    const int c = static_cast<int>((ImGui::GetIO().MousePos.x - origin.x) / (cell.x + gap));
    const int r = static_cast<int>((ImGui::GetIO().MousePos.y - origin.y) / (cell.y + gap));
    if (c < 0 || c >= cols || r < 0 || r >= rows) return;
    const int minutes = c * 1440 / cols;   // start of the column in local time
    const double p = h.percent(r, c);
    if (p < 0) ImGui::SetTooltip("%02d:%02d   %s", minutes / 60, minutes % 60, tr("no data"));
    else ImGui::SetTooltip("%02d:%02d   %.0f%%  %s   (%u)", minutes / 60, minutes % 60, p, tr("busy"), static_cast<unsigned>(h.samples(r, c)));
}

}  // namespace occheat_ui
