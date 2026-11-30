// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Lists tab of the Scan view: scan lists from the memories (one per tag) and the band plan ranges of a country, "Hunt this list",
// the hunt's lockouts with Unlock, and a priority channel. The list logic is in core/include/dect2/scan/scan_lists.h
// (tests/scan/test_scan_lists.cpp); the hunt is hunt_run.cpp.
#include "hunt_run.h"
#include "../app.h"
#include "../memory/memory_options.h"
#include "../platform/platform.h"
#include "../ui/kit/kit.h"
#include "../ui/ui_common.h"
#include "dect2/bandplan/bandplan.h"
#include "dect2/scan/scan_lists.h"
#include "imgui.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace bp = dect2::bandplan;
using namespace dect2::scan;

namespace {
struct Ui {
    int sel = 0;                  // 0: every memory; else the tag at index sel - 1
    bool withBands = false;
    int countrySel = 0, serviceSel = 0;
    char prioMhz[24] = "", prioSec[12] = "5";
};
Ui U;

bp::Registry& plans() {
    static bp::Registry r = [] { bp::Registry x; x.setUserDir(plat::dataDir() + "/bandplans"); return x; }();
    return r;
}

std::vector<std::string> countries() {
    std::vector<std::string> out;
    for (const bp::Plan& p : plans().plans())
        for (const std::string& c : p.countries)
            if (std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    std::sort(out.begin(), out.end());
    return out;
}

const char* const kServices[] = {"", "tv", "fm", "dab", "air", "pmr", "marine", "ham", "ism"};

// one list's rows: a memory tag, or every memory, merged with the band ranges of the chosen country when asked
std::vector<ListItem> chosenItems(const std::vector<dect2::Memory>& mems, const std::vector<std::string>& tags, const std::vector<std::string>& cs) {
    const std::string tag = U.sel > 0 && U.sel <= (int)tags.size() ? tags[U.sel - 1] : std::string();
    std::vector<ListItem> bands;
    if (U.withBands && U.countrySel >= 0 && U.countrySel < (int)cs.size())
        bands = bandRanges(plans().plans(), cs[U.countrySel], kServices[std::clamp(U.serviceSel, 0, 8)]);
    return mergeLists(memoryItems(mems, tag), bands);
}

void tagList(const std::vector<dect2::Memory>& mems, const std::vector<std::string>& tags) {
    if (ImGui::Selectable(tr("All memories"), U.sel == 0)) U.sel = 0;
    ImGui::SameLine(); ImGui::TextDisabled("%d", (int)memoryItems(mems, "").size());
    for (int i = 0; i < (int)tags.size(); i++) {
        if (ImGui::Selectable(tags[i].c_str(), U.sel == i + 1)) U.sel = i + 1;
        ImGui::SameLine(); ImGui::TextDisabled("%d", (int)memoryItems(mems, tags[i]).size());
    }
    if (tags.empty()) kit::emptyState(tr("No tags yet. Add tags to memories."));
}

void itemTable(const std::vector<ListItem>& items) {
    if (items.empty()) { kit::emptyState(tr("Nothing in this list")); return; }
    const char* const heads[] = {tr("Frequency"), tr("Mode"), tr("Name")};
    if (!kit::beginTable("##lsitems", 3, heads)) return;
    for (const ListItem& it : items) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (it.range()) ImGui::Text("%.3f-%.3f MHz", it.loHz / 1e6, it.hiHz / 1e6);
        else ImGui::Text("%.4f MHz", it.freqHz / 1e6);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(it.mode.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(it.name.c_str());
    }
    kit::endTable();
}

void priorityRow() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Priority MHz"));
    ImGui::SameLine(); ImGui::SetNextItemWidth(110 * gUi);
    bool ch = ImGui::InputText("##prio", U.prioMhz, sizeof U.prioMhz);
    ImGui::SameLine(); ImGui::TextUnformatted(tr("every s"));
    ImGui::SameLine(); ImGui::SetNextItemWidth(70 * gUi);
    ch |= ImGui::InputText("##priosec", U.prioSec, sizeof U.prioSec);
    if (ch) {
        const double mhz = std::atof(U.prioMhz), sec = std::atof(U.prioSec);
        huntrun::setPriority(mhz > 0 ? mhz * 1e6 : 0, sec, 12.5);
    }
    kit::tooltip(tr("The hunt looks at this channel every N seconds, between two ranges. Empty: off."));
}

const char* kindWord(LockKind k) {
    switch (k) {
    case LockKind::Perm: return tr("Perm");
    case LockKind::Timed: return tr("Timed");
    case LockKind::Auto: return tr("Auto");
    default: return "";
    }
}

void lockoutTable(double now) {
    const std::vector<LockRow> rows = lockRows(huntrun::lockBook(), now);
    ImGui::TextUnformatted(tr("Lockouts"));
    ImGui::SameLine(); ImGui::TextDisabled("%d", (int)rows.size());
    if (rows.empty()) { kit::emptyState(tr("No lockouts")); return; }
    const char* const heads[] = {tr("Frequency"), tr("Kind"), tr("Time left"), ""};
    if (!kit::beginTable("##lockrows", 4, heads)) return;
    for (size_t i = 0; i < rows.size(); i++) {
        const LockRow& r = rows[i];
        ImGui::PushID((int)i);
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::Text("%.4f MHz", r.freqHz / 1e6);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(kindWord(r.kind));
        ImGui::TableNextColumn();
        if (std::isinf(r.secondsLeft)) ImGui::TextDisabled("-");
        else ImGui::Text("%d:%02d", (int)r.secondsLeft / 60, (int)r.secondsLeft % 60);
        ImGui::TableNextColumn();
        if (ImGui::SmallButton(tr("Unlock"))) huntrun::unlock((double)r.freqHz);
        ImGui::PopID();
    }
    kit::endTable();
}

void rightPane(App& a, const std::vector<dect2::Memory>& mems, const std::vector<std::string>& tags, const std::vector<std::string>& cs) {
    const double now = glfwGetTime();
    const std::vector<ListItem> items = chosenItems(mems, tags, cs);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s  %d", tr("Items"), (int)items.size());
    ImGui::SameLine();
    const std::vector<ListItem> hunted = items;
    if (kit::button(tr("Hunt this list"), true)) {
        const auto ranges = huntRanges(hunted, 12.5e3);
        if (!ranges.empty()) huntrun::start(a, ranges, 0, 12.5);
    }
    kit::tooltip(tr("Sends this list's frequencies to the hunt"));
    itemTable(items);
    ImGui::Spacing();
    priorityRow();
    ImGui::Spacing();
    lockoutTable(now);
}
}  // namespace

void listsTab(App& a) {
    const auto& mems = memoryBank().all();
    const std::vector<std::string> tags = memoryTags(mems);
    const std::vector<std::string> cs = countries();
    if (U.sel > (int)tags.size()) U.sel = 0;

    kit::toggleButton(tr("Band ranges"), &U.withBands);
    kit::tooltip(tr("Adds the band-plan ranges of the chosen country to the list"));
    if (U.withBands) {
        ImGui::SameLine();
        std::vector<const char*> cItems;
        for (const std::string& c : cs) cItems.push_back(c.c_str());
        if (!cItems.empty()) kit::combo(tr("Country"), &U.countrySel, cItems.data(), (int)cItems.size(), 110 * gUi);
        ImGui::SameLine();
        const char* const sItems[] = {tr("All services"), "TV", "FM", "DAB", "Airband", "PMR", "Marine", "Ham", "ISM"};
        kit::combo(tr("Service"), &U.serviceSel, sItems, 9, 130 * gUi);
    }

    ImGui::BeginChild("##lists-left", ImVec2(200 * gUi, 0), true);
    tagList(mems, tags);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##lists-right", ImVec2(0, 0), false);
    rightPane(a, mems, tags, cs);
    ImGui::EndChild();
}
