// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "view_switch_ui.h"
#include "view_switch.h"
#include "theme.h"
#include "icons.h"
#include "kit/theme_tokens.h"
#include "../i18n/i18n.h"
#include "../platform/platform.h"
#include <algorithm>
#include <cmath>

float drawViewSwitch(bool transmitting, float totalW) {
    struct Seg { const char* label; Ic icon; };
    const Seg segs[4] = {{tr("RX"), Ic::Antenna}, {tr("TX"), Ic::Radio}, {tr("Ham"), Ic::Wave}, {tr("Scan"), Ic::Scan}};
    const kit::Tokens& t = kit::tokens();
    // Settings > Appearance > "RX / TX / Ham / Scan buttons size": 1 = the default big bar, 0.5 - 1.5
    const float sc = std::clamp((float)plat::prefs().getD("viewSwitchScale", 1.0), 0.5f, 1.5f);
    const float h = ImGui::GetFrameHeight() * 2.f * sc;
    const float pad = 12 * gUi * sc, gap = 2 * gUi, rad = 3 * gUi, isz = h * 0.42f;
    float seg = h * 1.9f;
    for (const Seg& s : segs) seg = std::max(seg, ImGui::CalcTextSize(s.label).x + isz + 3 * pad);
    if (totalW > 0) seg = std::max(1.f, (totalW - 3 * gap) / 4);
    const int cur = (int)currentView();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 4; i++) {
        ImGui::PushID(i);
        if (i) ImGui::SameLine(0, gap);
        const ImVec2 p = ImGui::GetCursorScreenPos(), p1(p.x + seg, p.y + h);
        const bool clicked = ImGui::InvisibleButton("##cell", ImVec2(seg, h));
        const bool hot = ImGui::IsItemHovered();
        if (hot) ImGui::SetTooltip("%s", tr("Receive (RX), transmit (TX), Ham (amateur operation with a rig: FT8 / FT4 / FT2 contacts, log) or Scan (find and follow channels). The transmitter has its own radio, so a receiver can keep receiving while you transmit."));
        if (clicked) setView((View)i);
        const bool sel = i == cur;
        dl->AddRectFilled(p, p1, kit::u32(sel ? t.accent : hot ? t.bg3 : t.bg2), rad);
        const ImU32 fg = kit::u32(sel ? t.bg0 : hot ? t.text : t.textDim);
        const ImVec2 ts = ImGui::CalcTextSize(segs[i].label);
        const float content = isz + pad * 0.5f + ts.x;
        const float x0 = p.x + std::floor((seg - content) * 0.5f);
        icons::draw(segs[i].icon, ImVec2(x0 + isz * 0.5f, p.y + h * 0.5f), isz, fg, dl);
        dl->AddText(ImVec2(x0 + isz + pad * 0.5f, p.y + std::floor((h - ts.y) * 0.5f)), fg, segs[i].label);
        if (i == 1 && transmitting) dl->AddRect(p, p1, kit::u32(t.error), rad, 0, 2 * gUi);
        if (ImGui::IsItemFocused()) dl->AddRect(ImVec2(p.x + 1, p.y + 1), ImVec2(p1.x - 1, p1.y - 1), kit::u32(t.text), rad);
        ImGui::PopID();
    }
    return seg * 4 + gap * 3;
}
