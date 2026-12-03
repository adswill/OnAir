// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Radios tab of the Scan view: one card per connected radio (name, serial, range, usable bandwidth, planned sweep speed), its role
// picker (Scan / Listen / Decode / Off), the task it is doing now, and the Auto roles switch. What is shown is decided in radios_vm.h
// (tests/scan/test_scan_radios_vm.cpp); the pool that holds the roles is radiosvm::Board.
#include "radios_vm.h"
#include "../app.h"
#include "../ui/kit/kit.h"
#include "../ui/ui_common.h"
#ifdef __EMSCRIPTEN__
#include "../web/usb_web.h"
#endif
#include "imgui.h"

namespace {
radiosvm::Board gBoard;

const dect2::scan::RadioRole kRoles[] = {dect2::scan::RadioRole::Scan, dect2::scan::RadioRole::Listen, dect2::scan::RadioRole::Decode,
                                         dect2::scan::RadioRole::Off};

const char* roleName(dect2::scan::RadioRole r) {
    switch (r) {
        case dect2::scan::RadioRole::Scan: return tr("Scan");
        case dect2::scan::RadioRole::Listen: return tr("Listen");
        case dect2::scan::RadioRole::Decode: return tr("Decode");
        case dect2::scan::RadioRole::Off: return tr("Off");
    }
    return tr("Off");
}

const char* taskWord(radiosvm::Card::Task t) {
    switch (t) {
        case radiosvm::Card::Task::Off: return tr("Off");
        case radiosvm::Card::Task::Sweeping: return tr("Sweeping");
        case radiosvm::Card::Task::Idle: return tr("Idle");
        case radiosvm::Card::Task::Parked: return tr("Parked on");
        case radiosvm::Card::Task::Decoding: return tr("Decoding");
        case radiosvm::Card::Task::Listening: return tr("Listening");
    }
    return tr("Idle");
}

// one segment per role: the chosen one has the selection fill and a 2 px accent underline
void roleSelector(const radiosvm::Card& c, float width) {
    const kit::Tokens& k = kit::tokens();
    for (int i = 0; i < 4; i++) {
        const dect2::scan::RadioRole r = kRoles[i];
        const bool on = c.role == r;
        if (i > 0) ImGui::SameLine(0, 0);
        ImGui::PushID(i);
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, k.selection);
        const bool hit = ImGui::Button(roleName(r), ImVec2(width / 4, kit::px(k.controlH)));
        if (on) ImGui::PopStyleColor();
        if (on) {
            const ImVec2 p0 = ImGui::GetItemRectMin(), p1 = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p0.x, p1.y - kit::px(2)), p1, kit::u32(k.accent));
        }
        ImGui::PopID();
        if (hit) gBoard.setRole(c.id, r);
    }
}

void radioColumn(const radiosvm::Card& c) {
    const kit::Tokens& k = kit::tokens();
    ImGui::PushID(c.id);
    ImGui::TextUnformatted(c.name.c_str());
    if (!c.serial.empty()) ImGui::TextDisabled("%s", c.serial.c_str());
    kit::statusText(kit::Status::Ok, tr("connected"));
    ImGui::Spacing();
    roleSelector(c, ImGui::GetContentRegionAvail().x);
    ImGui::Spacing();
    // now: the task in one line
    if (c.task == radiosvm::Card::Task::Parked || c.task == radiosvm::Card::Task::Decoding || c.task == radiosvm::Card::Task::Listening) {
        ImGui::TextUnformatted(taskWord(c.task));
        ImGui::Text("%s", c.freq.c_str());
        if (!c.mode.empty()) { ImGui::SameLine(0, kit::px(k.s6)); ImGui::TextDisabled("%s", c.mode.c_str()); }
    } else {
        ImGui::TextDisabled("%s", taskWord(c.task));
    }
    ImGui::Spacing();
    if (!c.range.empty()) kit::labelValue(tr("Span"), "%s", c.range.c_str());
    kit::labelValue(tr("Usable"), "%s", c.usable.c_str());
    kit::labelValue(tr("Sweep"), "%s", c.sweep.c_str());
    ImGui::PopID();
}
}  // namespace

void radiosTab(App& a) {
    std::vector<radiosvm::RadioIn> in;
    for (int i = 0; i < (int)a.devices.size(); i++) {
        const auto& d = a.devices[i];
        if (!d.isRadio()) continue;
        in.push_back({i, d.name, d.serial, d.board, d.maxRateHz, d.minFreqHz, d.maxFreqHz});
    }
    gBoard.sync(in);

    // setup line: Auto roles with (?) at the left, Find radios at the right
    bool autoOn = gBoard.autoRoles();
    const bool before = autoOn;
    kit::sw(tr("Auto roles"), &autoOn);
    if (autoOn != before) gBoard.setAuto(autoOn);
    ImGui::SameLine(0, kit::px(4));
    ImGui::TextDisabled("(?)");
    kit::tooltip(tr("The fastest radio scans. The others listen or decode what it finds. Pick a role yourself to turn this off."));
    const char* find = tr("Find radios");
    const float w = ImGui::CalcTextSize(find).x + ImGui::GetStyle().FramePadding.x * 2 + kit::px(16);
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - w);
    if (kit::button(find)) refreshDevices(a);
#ifdef __EMSCRIPTEN__
    webusb::picker(a);   // browser build: "Add USB radio..." through WebUSB (app/web/usb_web.h)
#endif

    ImGui::Separator();
    const std::vector<radiosvm::Card> cards = gBoard.cards();
    if (cards.empty()) { kit::emptyState(tr("No radio")); return; }

    const int n = (int)cards.size();
    if (ImGui::BeginTable("##radiocols", n, ImGuiTableFlags_BordersInnerV)) {
        for (int i = 0; i < n; i++) {
            ImGui::TableNextColumn();
            radioColumn(cards[i]);
        }
        ImGui::EndTable();
    }
}
