// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "mode_export_ui.h"
#include "../../app.h"
#include "../../state/results_export.h"
#include "dect2/common/u8file.h"
#include <fstream>

namespace kit {

int exportSave(const char* base, const char* ext, const std::string& text, std::string& note) {
    const std::string nm = std::string(base) + "-" + resexp::stamp() + ext;
    const std::string path = saveFileDialog(nm.c_str());
    if (path.empty()) return 0;
    std::ofstream o(dect2::u8file(path), std::ios::binary);
    o << text;
    o.flush();
    if (!o) { note = std::string(tr("could not write")) + " " + path; return -1; }
    note = std::string(tr("saved")) + " " + path;
    return 1;
}

int exportButton(const char* label, const char* tip, const char* base, const char* ext, const std::function<std::string()>& build, std::string& note) {
    const bool hit = ImGui::SmallButton(label);
    if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    return hit ? exportSave(base, ext, build(), note) : 0;
}

void exportNote(const std::string& note) {
    if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
}

}  // namespace kit
