// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The bookmarks list in the General screen's sidebar (beside the waterfall): group chips, a click tunes with the stored mode, a double click
// opens the Memory tab for the full record, a right click edits, deletes or locks the bookmark out of the scan. The logic is bookmarks_logic.h.
#include "memory_ui.h"
#include "bookmarks_logic.h"
#include "../ui/ui_common.h"
#include <string>

void bookmarksList(App& a) {
    static std::string group;
    dect2::MemoryBank& b = memoryBank();
    if (b.empty()) { ImGui::TextDisabled("%s", tr("No bookmarks yet. Press the star by the frequency to keep this one.")); return; }
    group = bookmarks::validGroup(b, group);
    const std::vector<std::string> chips = bookmarks::chips(b);
    if (chips.size() > 2) {   // one group is nothing to choose between
        for (size_t i = 0; i < chips.size(); i++) {
            const bool on = chips[i] == group;
            if (i) ImGui::SameLine();
            ImGui::PushID((int)i);
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, pal::accent(0.45f));
            if (ImGui::SmallButton(chips[i].empty() ? tr("All") : chips[i].c_str())) group = chips[i];
            if (on) ImGui::PopStyleColor();
            ImGui::PopID();
        }
    }
    const std::vector<size_t> rows = bookmarks::list(b, group);
    ImGui::BeginChild("##bmlist", ImVec2(0, std::min(220.f * gUi, (rows.size() + 1) * ImGui::GetTextLineHeightWithSpacing())), ImGuiChildFlags_Borders);
    uint64_t del = 0;
    for (size_t idx : rows) {
        const dect2::Memory& m = b.all()[idx];
        ImGui::PushID((int)m.id);
        char l[200];
        snprintf(l, sizeof l, "%s  %s###r", m.name.empty() ? tr("(no name)") : m.name.c_str(), memui::freqReadout(m.freqHz).c_str());
        ImGui::Selectable(l, false, ImGuiSelectableFlags_AllowDoubleClick);
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(0)) {
            std::string note;
            const dect2::Memory copy = m;
            if (memoryRecallApp(a, copy, true, note)) { b.touch(m.id, 0); memoryChanged(); }
            if (ImGui::IsMouseDoubleClicked(0)) gForceTab = "Memory";
        }
        if (ImGui::BeginPopupContextItem("##bmctx")) {
            if (ImGui::MenuItem(tr("Edit..."))) memui::openEdit(m, false);
            if (ImGui::MenuItem(tr(m.scan ? "Lock out of the scan" : "Include in the scan"))) { if (bookmarks::setScan(b, m.id, !m.scan)) memoryChanged(); }
            if (ImGui::MenuItem(tr("Delete"))) del = m.id;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (del && b.remove(del)) memoryChanged();
    ImGui::EndChild();
    memui::editDialogs();
}
