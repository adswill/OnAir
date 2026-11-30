// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Hunt tab of the Scan view: setup bar, the spectrum of every range, the Found list, the Catch card, the radios and the numbers of this hunt.
// The hunt itself (sweep, proof, hand-off) is app/scan/hunt_run.cpp; what is shown is decided in hunt_vm.h (tests/scan/test_scan_hunt_vm.cpp).
#include "scan_view.h"
#include "hunt_run.h"
#include "hunt_vm.h"
#include "../app.h"
#include "../platform/platform.h"
#include "../ui/kit/kit.h"
#include "../ui/typography.h"
#include "../ui/ui_common.h"
#include "../ui/view_switch.h"
#include "dect2/fastscan/hunt_ui.h"
#include "dect2/scan/pseudo_spectrum.h"
#include "dect2/scan/radio_pool.h"
#include "imgui.h"
#include <GLFW/glfw3.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
using namespace dect2::fastscan;

struct Ui {
    std::vector<FreqRange> ranges{{118e6, 137e6}};
    int target = 0, widthSel = 0;
    char rangeBuf[48] = "";
    huntvm::Filter filter = huntvm::Filter::All;
    int sortSel = 0;
    double selected = 0, lastCatch = 0, catchAt = 0;
} U;

const float kWidthKhz[] = {0, 6.25f, 12.5f, 25.f};
ImU32 col(const ImVec4& c, float a = 1.f) { ImVec4 x = c; x.w *= a; return kit::u32(x); }

std::string modeName(const std::string& id) {
    for (const HuntChoice& c : huntChoices()) if (id == c.id) return c.label;
    return id;
}
std::string rangeText(const FreqRange& r) { char b[48]; snprintf(b, sizeof b, "%.0f \xE2\x80\x93 %.0f MHz", r.loHz / 1e6, r.hiHz / 1e6); return b; }

void openInRx(App& a, double hz) {
    if (hz > 0) { a.freqMhz = hz / 1e6; a.tune.centerHz = hz; }
    huntrun::stop();
    setView(View::Rx);
}

// ---- setup bar
void setupBar(App& a, const huntrun::HuntView& v, const huntvm::CatchCard& cc) {
    const kit::Tokens& k = kit::tokens();
    const float gap = kit::px(k.s8);
    kit::FlowAuto fa(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - kit::px(190), gap);
    const bool canStart = v.hasRadio && !U.ranges.empty();
    fa.item("##hstart", [&] {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(kit::px(16), std::max(0.f, (kit::px(32) - ImGui::GetTextLineHeight()) * 0.5f)));
        ImGui::BeginDisabled(!canStart && !v.active);
        if (kit::button(v.active ? tr("Stop") : tr("Start"), true)) {
            if (v.active) huntrun::stop(); else huntrun::start(a, U.ranges, U.target, kWidthKhz[U.widthSel]);
        }
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        kit::tooltip(v.active ? tr("Stop the hunt") : tr("Start the hunt"), "Space");
    });
    fa.item("##hranges", [&] {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", tr("Ranges"));
        int del = -1;
        ImGui::BeginDisabled(v.active);
        for (int i = 0; i < (int)U.ranges.size(); i++) {
            ImGui::SameLine(0, kit::px(k.s4));
            char l[64]; snprintf(l, sizeof l, "%s##rg%d", rangeText(U.ranges[i]).c_str(), i);
            ImGui::PushStyleColor(ImGuiCol_Button, k.bg2);
            ImGui::Button(l);
            ImGui::SameLine(0, 0);
            snprintf(l, sizeof l, "\xC3\x97##rx%d", i);
            if (ImGui::Button(l)) del = i;
            ImGui::PopStyleColor();
        }
        ImGui::SameLine(0, kit::px(k.s4));
        if (ImGui::Button(tr("+ Range"))) { U.rangeBuf[0] = 0; ImGui::OpenPopup("##addrange"); }
        ImGui::EndDisabled();
        if (del >= 0) U.ranges.erase(U.ranges.begin() + del);
        if (ImGui::BeginPopup("##addrange")) {
            ImGui::SetNextItemWidth(kit::px(150));
            const bool go = ImGui::InputTextWithHint("##rangein", tr("118-137 (MHz)"), U.rangeBuf, sizeof U.rangeBuf, ImGuiInputTextFlags_EnterReturnsTrue);
            FreqRange r;
            const bool ok = huntRangeText(U.rangeBuf, r);
            ImGui::BeginDisabled(!ok);
            if (ImGui::Button(tr("Add")) || (go && ok)) { U.ranges.push_back(r); ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
            ImGui::EndPopup();
        }
    });
    fa.item("##hlook", [&] {
        ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", tr("Look for")); ImGui::SameLine(0, kit::px(k.s4));
        static std::vector<std::string> names; static std::vector<const char*> items;
        if (names.empty()) { for (const HuntChoice& c : huntChoices()) names.push_back(tr(c.label)); for (auto& n : names) items.push_back(n.c_str()); }
        ImGui::BeginDisabled(v.active);
        kit::combo("##hlookc", &U.target, items.data(), (int)items.size(), kit::px(140));
        ImGui::EndDisabled();
    });
    fa.item("##hwidth", [&] {
        ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", tr("Width")); ImGui::SameLine(0, kit::px(k.s4));
        const char* items[] = {tr("Auto"), "6.25 kHz", "12.5 kHz", "25 kHz"};
        ImGui::BeginDisabled(v.active);
        kit::combo("##hwidthc", &U.widthSel, items, 4, kit::px(100));
        ImGui::EndDisabled();
    });
    fa.item("##hsweep", [&] {   // which radio sweeps; the main receiver (the one the app listens with) plays what it catches
        ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", tr("Sweep with")); ImGui::SameLine(0, kit::px(k.s4));
        const std::string pick = plat::prefs().getS("huntSweepDev", "");
        std::string shown = tr("This radio");
        for (const DeviceInfo& d : a.devices) if (d.isRadio() && !pick.empty() && huntrun::sweepKey(d) == pick) shown = d.name;
        ImGui::BeginDisabled(v.active);
        ImGui::SetNextItemWidth(kit::px(160));
        if (ImGui::BeginCombo("##hsweepc", shown.c_str())) {
            if (ImGui::Selectable(tr("This radio"), pick.empty())) plat::prefs().setS("huntSweepDev", "");
            for (const DeviceInfo& d : a.devices) {
                if (!d.isRadio()) continue;
                const std::string key = huntrun::sweepKey(d);
                if (ImGui::Selectable(d.name.c_str(), key == pick)) plat::prefs().setS("huntSweepDev", key);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    });
    fa.item("##hrec", [&] {
        bool rec = plat::prefs().getB("scanRecordHits", false);
        if (ImGui::Checkbox(tr("Record hits"), &rec)) plat::prefs().setB("scanRecordHits", rec);
        ImGui::SameLine(0, kit::px(k.s8));
        ImGui::TextDisabled("(?)");
        kit::tooltip(tr("Save the audio of each hit to a WAV file in the recordings folder. Applies from the next hit."));
    });
    // the state at the right: dot, word, rate
    char st[48];
    if (v.active && v.hopsPerSec > 0 && cc.kind == huntvm::CatchKind::Sweeping) snprintf(st, sizeof st, "%s  %.0f / s", tr(cc.word), v.hopsPerSec);
    else snprintf(st, sizeof st, "%s", tr(cc.word));
    const float w = ImGui::CalcTextSize(st).x + kit::px(40);
    ImGui::SameLine(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - w));
    const ImVec4 dot = cc.kind == huntvm::CatchKind::Caught || cc.kind == huntvm::CatchKind::Holding ? k.ok : cc.kind == huntvm::CatchKind::Sweeping ? k.accent : k.textDim;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + kit::px(5), p.y + ImGui::GetFrameHeight() * 0.5f), kit::px(4), col(dot));
    ImGui::Dummy(ImVec2(kit::px(14), ImGui::GetFrameHeight()));
    ImGui::SameLine(0, 0);
    ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(st);
    ImGui::SameLine(0, kit::px(k.s8));
    ImGui::TextDisabled("(?)");
    kit::tooltip(tr("The radio hops over the ranges. A signal that proves its mode is caught: the radio parks on it and decodes, then the hunt goes on."));
    if (!v.note.empty()) { ImGui::PushStyleColor(ImGuiCol_Text, k.warn); ImGui::TextUnformatted(v.note.c_str()); ImGui::PopStyleColor(); }
}

// ---- spectrum: every range side by side, scaled by span
void spectrum(App& a, const huntrun::HuntView& v, const huntvm::CatchCard& cc, ImVec2 size) {
    const kit::Tokens& k = kit::tokens();
    if (!v.hasRadio) { ImGui::BeginChild("##hspecnone", size, 0, ImGuiWindowFlags_NoScrollbar); kit::emptyState(tr("No radio"), tr("Find radios")); ImGui::EndChild(); return; }
    ImGui::BeginChild("##hspec", size, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    const double now = glfwGetTime();
    const std::vector<FreqRange>& rg = v.active && !v.ranges.empty() ? v.ranges : U.ranges;
    double total = 0; for (const FreqRange& r : rg) total += r.hiHz - r.loHz;
    const float brk = kit::px(14), axisY = o.y + sz.y - kit::px(22), topY = o.y + kit::px(4);
    const float usable = sz.x - brk * std::max<int>(0, (int)rg.size() - 1);
    float x0 = o.x;
    ImGui::InvisibleButton("##hspecbtn", sz);
    const ImVec2 mouse = ImGui::GetMousePos(); const bool hov = ImGui::IsItemHovered();
    for (int i = 0; i < (int)rg.size(); i++) {
        const FreqRange& r = rg[i];
        const float w = total > 0 ? usable * (float)((r.hiHz - r.loHz) / total) : usable;
        auto X = [&](double hz) { return x0 + w * (float)((hz - r.loHz) / (r.hiHz - r.loHz)); };
        dl->AddText(ImVec2(x0 + kit::px(4), topY), col(k.textDim), rangeText(r).c_str());
        dl->AddLine(ImVec2(x0, axisY), ImVec2(x0 + w, axisY), col(k.border));
        // axis ticks at a round step
        const double span = r.hiHz - r.loHz;
        double step = std::pow(10.0, std::floor(std::log10(span / 6)));
        if (span / step > 12) step *= 2; if (span / step > 12) step *= 2.5;
        for (double f = std::ceil(r.loHz / step) * step; f <= r.hiHz; f += step) {
            dl->AddLine(ImVec2(X(f), axisY), ImVec2(X(f), axisY + kit::px(3)), col(k.border));
            char t[16]; snprintf(t, sizeof t, "%g", f / 1e6);
            dl->AddText(ImVec2(X(f) - ImGui::CalcTextSize(t).x * 0.5f, axisY + kit::px(4)), col(k.textDim), t);
        }
        // the sweep of this range: the latest power of every point, and the sweep head as a line
        // every range is scaled the same way: dB above its own floor on one shared scale, with one threshold line across all of them
        const dect2::scan::SpectrumTrace* tr = nullptr;
        for (size_t j = 0; j < v.ranges.size() && j < v.traces.size(); j++)
            if (v.ranges[j].loHz == r.loHz && v.ranges[j].hiHz == r.hiHz) { tr = v.traces[j].get(); break; }
        double hoverDb = std::nan("");
        if (tr) {
            const dect2::scan::TraceSnapshot sn = tr->snapshot();
            const dect2::scan::PseudoScale scale;
            const float yTop = topY + kit::px(40), yBot = axisY - kit::px(2);
            const float yThr = yBot - (yBot - yTop) * (float)dect2::scan::pseudoThresholdFraction(scale);
            for (float x = x0 + kit::px(2); x < x0 + w; x += kit::px(8)) dl->AddLine(ImVec2(x, yThr), ImVec2(std::min(x + kit::px(4), x0 + w), yThr), col(k.warn, 0.7f));
            if (hov && mouse.x >= x0 && mouse.x <= x0 + w) hoverDb = dect2::scan::pseudoLevelAt(sn, r.loHz + (mouse.x - x0) / w * span);
            std::vector<ImVec2> line;
            for (size_t j = 0; j <= sn.db.size(); j++) {
                if (j == sn.db.size() || std::isnan(sn.db[j])) {
                    if (line.size() > 1) dl->AddPolyline(line.data(), (int)line.size(), col(k.text, 0.85f), 0, kit::px(1.5f));
                    line.clear();
                    continue;
                }
                const float py = yBot - (yBot - yTop) * (float)dect2::scan::pseudoFraction(sn.aboveDb[j], 0.0, scale);   // each point above its own floor, one shared scale
                line.push_back(ImVec2(X(sn.pointHz(j)), py));
            }
            if (v.active && sn.headHz >= r.loHz && sn.headHz <= r.hiHz) dl->AddLine(ImVec2(X(sn.headHz), topY), ImVec2(X(sn.headHz), axisY), col(k.accent, 0.8f), kit::px(1.5f));
        }
        // the catch column
        if (cc.showSignal && v.freqHz >= r.loHz && v.freqHz <= r.hiHz)
            dl->AddRectFilled(ImVec2(X(v.freqHz) - kit::px(3), topY), ImVec2(X(v.freqHz) + kit::px(3), axisY), col(k.accent, 0.18f));
        // learned spurs: a small cross on the axis
        if (v.spurs) for (const dect2::scan::SpurEntry& sp : v.spurs->spurs()) if (sp.freqHz >= r.loHz && sp.freqHz <= r.hiHz) {
            const float sx = X(sp.freqHz), h = kit::px(3);
            dl->AddLine(ImVec2(sx - h, axisY - h), ImVec2(sx + h, axisY + h), col(k.textDim, 0.7f));
            dl->AddLine(ImVec2(sx - h, axisY + h), ImVec2(sx + h, axisY - h), col(k.textDim, 0.7f));
        }
        // hit markers: proven = filled ok triangle (a ring breathes for 3 s after the proof), unknown = hollow, locked out = hollow and struck through
        if (v.book) for (const huntvm::Row& row : v.book->rows()) if (row.freqHz >= r.loHz && row.freqHz <= r.hiHz) {
            const float mx = X(row.freqHz), my = topY + kit::px(30), s = kit::px(5);
            const ImVec2 t0(mx - s, my - s), t1(mx + s, my - s), t2(mx, my + s);
            if (row.proven && !row.locked) {
                dl->AddTriangleFilled(t0, t1, t2, col(k.ok));
                if (now - row.lastSec < 3) dl->AddCircle(ImVec2(mx, my - s * 0.3f), kit::px(9), col(k.ok, pal::pulse(now, 5.24f, 0.35f)), 0, 1.5f);
            } else {
                dl->AddTriangle(t0, t1, t2, col(k.textDim), 1.2f);
                if (row.locked) dl->AddLine(ImVec2(mx - s, my + s), ImVec2(mx + s, my - s), col(k.textDim));
            }
            if (cc.showSignal && std::fabs(row.freqHz - v.freqHz) < 4000) {
                char chip[48]; snprintf(chip, sizeof chip, "%s %s", huntvm::mhzText(row.freqHz).c_str(), modeName(row.mode).c_str());
                const ImVec2 ts = ImGui::CalcTextSize(chip);
                const float cx = std::min(std::max(mx - ts.x * 0.5f, o.x), o.x + sz.x - ts.x - kit::px(8));
                dl->AddRectFilled(ImVec2(cx, topY + kit::px(14)), ImVec2(cx + ts.x + kit::px(8), topY + kit::px(14) + ts.y + kit::px(2)), col(k.bg2));
                dl->AddText(ImVec2(cx + kit::px(4), topY + kit::px(15)), col(k.text), chip);
            }
        }
        if (hov && mouse.x >= x0 && mouse.x <= x0 + w) {
            if (std::isnan(hoverDb)) ImGui::SetTooltip("%.4f MHz", (r.loHz + (mouse.x - x0) / w * span) / 1e6);
            else ImGui::SetTooltip("%.4f MHz  %+.0f dB", (r.loHz + (mouse.x - x0) / w * span) / 1e6, hoverDb);
        }
        x0 += w;
        if (i + 1 < (int)rg.size()) {   // the dashed break between two ranges
            for (float y = topY; y < axisY; y += kit::px(8)) dl->AddLine(ImVec2(x0 + brk * 0.5f, y), ImVec2(x0 + brk * 0.5f, y + kit::px(4)), col(k.border));
            x0 += brk;
        }
    }
    ImGui::EndChild();
    (void)a;
}

// ---- Found
void foundList(App& a, const huntrun::HuntView& v, float h) {
    const kit::Tokens& k = kit::tokens();
    static const std::vector<huntvm::Row> none;
    const std::vector<huntvm::Row>& rows = v.book ? v.book->rows() : none;
    const double now = glfwGetTime();
    ImGui::BeginChild("##hfound", ImVec2(0, h), 0, ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s %d", tr("Found"), (int)rows.size());
    const struct { huntvm::Filter f; const char* l; } fl[] = {{huntvm::Filter::All, tr("All")}, {huntvm::Filter::Proven, tr("Proven")}, {huntvm::Filter::Unknown, tr("Unknown")}, {huntvm::Filter::LockedOut, tr("Locked out")}};
    for (const auto& f : fl) {
        ImGui::SameLine(0, kit::px(k.s8));
        bool on = U.filter == f.f;
        char l[48]; snprintf(l, sizeof l, "%s %d##hf%d", f.l, huntvm::count(rows, f.f), (int)f.f);
        if (kit::toggleButton(l, &on) && on) U.filter = f.f;
        if (!on && U.filter == f.f) U.filter = f.f;   // the pressed one stays pressed
    }
    {
        const char* items[] = {tr("Last heard"), tr("Frequency"), tr("Hits")};
        ImGui::SameLine(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - kit::px(140)));
        kit::combo("##hsort", &U.sortSel, items, 3, kit::px(130));
    }
    const std::vector<int> ix = huntvm::visible(rows, U.filter, (huntvm::Sort)U.sortSel);
    if (ix.empty()) { kit::emptyState(rows.empty() ? tr("Nothing found yet") : tr("Nothing in this filter")); ImGui::EndChild(); return; }
    const char* heads[] = {"", tr("Frequency"), tr("Mode"), tr("Proof"), tr("Hits"), tr("Last"), tr("Tags")};
    if (kit::beginTable("##hfoundt", 7, heads)) {
        ImGui::TableSetColumnIndex(0);
        for (int n = 0; n < (int)ix.size(); n++) {
            const huntvm::Row& r = rows[ix[n]];
            ImGui::PushID(ix[n]);
            ImGui::TableNextRow(0, kit::px(30));
            ImGui::TableSetColumnIndex(0);
            if (kit::iconButton("##star", Ic::Star, tr("Priority"), r.star)) huntrun::togglePriority(r.freqHz);
            ImGui::TableSetColumnIndex(1);
            char f[24]; snprintf(f, sizeof f, "%s", huntvm::mhzText(r.freqHz).c_str());
            if (ImGui::Selectable(f, U.selected == r.freqHz, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, kit::px(26)))) U.selected = r.freqHz;
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) openInRx(a, r.freqHz);
            if (ImGui::BeginPopupContextItem("##hrow")) {
                if (ImGui::MenuItem(tr("Open in RX"))) openInRx(a, r.freqHz);
                if (ImGui::MenuItem(r.locked ? tr("Unlock") : tr("Lock out"))) huntrun::lockOut(r.freqHz);
                if (ImGui::MenuItem(tr("Priority"), nullptr, r.star)) huntrun::togglePriority(r.freqHz);
                if (ImGui::MenuItem(tr("Copy frequency"))) ImGui::SetClipboardText(f);
                ImGui::EndPopup();
            }
            ImGui::TableSetColumnIndex(2);
            if (r.proven) kit::statusText(kit::Status::Ok, modeName(r.mode).c_str());
            else if (!r.guess.empty()) ImGui::TextDisabled("%s %s", tr("maybe"), modeName(r.guess).c_str());
            else ImGui::TextDisabled("%s", tr("unknown"));
            ImGui::TableSetColumnIndex(3);
            { typo::Scoped m(a.mono); ImGui::TextDisabled("%s", r.proof.c_str()); }
            ImGui::TableSetColumnIndex(4); ImGui::Text("%d", r.hits);
            ImGui::TableSetColumnIndex(5); ImGui::TextDisabled("%s", huntvm::lastText(now - r.lastSec).c_str());
            ImGui::TableSetColumnIndex(6); ImGui::TextDisabled("%s", r.tag.c_str());
            ImGui::PopID();
        }
        kit::endTable();
    }
    ImGui::EndChild();
}

// ---- Catch card, radios, this hunt
void ring(ImVec2 c, float r, float frac, const char* inside) {
    const kit::Tokens& k = kit::tokens();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddCircle(c, r, col(k.border), 0, kit::px(3));
    if (frac > 0.001f) { dl->PathArcTo(c, r, -1.5708f, -1.5708f + 6.2832f * std::min(1.f, frac), 48); dl->PathStroke(col(k.accent), 0, kit::px(3)); }
    const ImVec2 ts = ImGui::CalcTextSize(inside);
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col(k.text), inside);
}

void catchCard(App& a, const huntrun::HuntView& v, const huntvm::CatchCard& cc) {
    const kit::Tokens& k = kit::tokens();
    const double now = glfwGetTime();
    kit::sectionHeader(tr("Catch"));
    if (!cc.showSignal) {
        ImGui::TextDisabled("%s", cc.kind == huntvm::CatchKind::NoRadio ? tr("No radio") : cc.kind == huntvm::CatchKind::Idle ? tr("Press Start to hunt") : tr("Listening for a signal"));
    } else {
        if (v.freqHz != U.lastCatch) { U.lastCatch = v.freqHz; U.catchAt = now; }
        const float fade = pal::reduceMotion() ? 1.f : std::min(1.f, (float)((now - U.catchAt) / 0.15));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade);
        const huntvm::Row* row = v.book ? v.book->find(v.freqHz) : nullptr;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::SetWindowFontScale(2.2f);
        { typo::Scoped m(a.mono); ImGui::TextUnformatted(huntvm::mhzText(v.freqHz, 5).c_str()); }
        ImGui::SetWindowFontScale(1.f);
        ImGui::SameLine(0, kit::px(4)); ImGui::TextDisabled("MHz");
        ImGui::SetWindowFontScale(1.4f);
        kit::statusText(kit::Status::Ok, modeName(v.mode).c_str());
        ImGui::SetWindowFontScale(1.f);
        if (row && !row->proof.empty()) { typo::Scoped m(a.mono); ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", row->proof.c_str()); ImGui::PopTextWrapPos(); }
        const float sq = scannerLive().levelDb;   // the audio level of the demodulator that is on
        const float frac = std::min(1.f, std::max(0.f, (sq + 100.f) / 100.f));
        kit::meter(frac, ImGui::GetContentRegionAvail().x - kit::px(60));
        ImGui::SameLine(); ImGui::TextDisabled("%.0f dB", sq);
        char rem[16]; snprintf(rem, sizeof rem, "%s", huntvm::remainText(cc.hangRemainSec).c_str());
        ring(ImVec2(p.x + ImGui::GetContentRegionAvail().x - kit::px(30), p.y + kit::px(32)), kit::px(24), (float)cc.ringFrac, rem);
        ImGui::PopStyleVar();
    }
    // actions
    ImGui::BeginDisabled(!cc.showSignal);
    kit::FlowAuto fa(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x, kit::px(k.s6));
    const struct { const char* l; const char* key; } btn[] = {{tr("Hold"), "H"}, {tr("Skip"), "S"}, {tr("Lock out"), "L"}, {tr("Open in RX"), "Enter"}};
    for (int i = 0; i < 4; i++) fa.item(btn[i].l, [&] {
        const bool on = i == 0 && v.held;
        bool t = on;
        const bool hit = i == 0 ? kit::toggleButton(btn[i].l, &t) : kit::button(btn[i].l);
        kit::tooltip(btn[i].l, btn[i].key);
        if (!hit) return;
        if (i == 0) huntrun::hold(!v.held); else if (i == 1) huntrun::skip(); else if (i == 2) huntrun::lockOutCurrent(); else openInRx(a, v.freqHz);
    });
    ImGui::EndDisabled();
}

void radiosMini(App& a, const huntrun::HuntView& v, const huntvm::CatchCard& cc) {
    kit::sectionHeader(tr("Radios"));
    dect2::scan::RadioPool pool;
    for (int i = 0; i < (int)a.devices.size(); i++) {
        const auto& d = a.devices[i];
        if (!d.isRadio()) continue;
        dect2::scan::RadioCaps c; c.bandwidthHz = d.maxRateHz; c.loHz = 1e3; c.hiHz = 6e9;
        pool.addRadio(i, c);
    }
    if (pool.radios().empty()) { ImGui::TextDisabled("%s", tr("No radio")); return; }
    for (const dect2::scan::Radio& r : pool.radios()) {
        const auto& d = a.devices[r.id];
        const bool mine = r.id == a.devIdx;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + kit::px(4), p.y + ImGui::GetTextLineHeight() * 0.5f), kit::px(3.5f), col(mine && v.active ? kit::tokens().accent : kit::tokens().ok));
        ImGui::Dummy(ImVec2(kit::px(12), ImGui::GetTextLineHeight())); ImGui::SameLine(0, 0);
        ImGui::TextUnformatted(d.name.c_str());
        const char* role = r.role == dect2::scan::RadioRole::Scan ? tr("Scan") : r.role == dect2::scan::RadioRole::Listen ? tr("Listen") : r.role == dect2::scan::RadioRole::Decode ? tr("Decode") : tr("Off");
        ImGui::SameLine(0, kit::px(8)); ImGui::PushStyleColor(ImGuiCol_Button, kit::tokens().bg2); ImGui::SmallButton(role); ImGui::PopStyleColor();
        if (mine && v.active) { ImGui::SameLine(0, kit::px(8)); ImGui::TextDisabled("%s", cc.showSignal ? huntvm::mhzText(v.freqHz, 3).c_str() : tr(cc.word)); }
    }
}

void thisHunt(const huntrun::HuntView& v) {
    kit::sectionHeader(tr("This hunt"));
    const int sec = (int)v.elapsedSec;
    kit::labelValue(tr("Time"), "%02d:%02d", sec / 60, sec % 60);
    kit::labelValue(tr("Sweeps"), "%d", v.passes);
    kit::labelValue(tr("Found"), "%d", v.book ? (int)v.book->rows().size() : 0);
    kit::labelValue(tr("Proven"), "%d", v.book ? huntvm::count(v.book->rows(), huntvm::Filter::Proven) : 0);
    kit::labelValue(tr("Spurs skipped"), "%d", v.spursSkipped);
}

void keys(App& a, const huntrun::HuntView& v, const huntvm::CatchCard& cc) {
    if (ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && (v.hasRadio || v.active)) { if (v.active) huntrun::stop(); else huntrun::start(a, U.ranges, U.target, kWidthKhz[U.widthSel]); }
    if (!cc.showSignal) return;
    if (ImGui::IsKeyPressed(ImGuiKey_H, false)) huntrun::hold(!v.held);
    if (ImGui::IsKeyPressed(ImGuiKey_S, false)) huntrun::skip();
    if (ImGui::IsKeyPressed(ImGuiKey_L, false)) huntrun::lockOutCurrent();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false)) openInRx(a, v.freqHz);
}

}  // namespace

void huntTab(App& a) {
    const kit::Tokens& k = kit::tokens();
    huntrun::tick(a);
    const huntrun::HuntView v = huntrun::view(a);
    const huntvm::CatchCard cc = huntvm::catchCard(v.state, v.hasRadio, v.held, glfwGetTime(), v.hangEnd, v.hangSec);
    keys(a, v, cc);
    setupBar(a, v, cc);
    const float statusH = kit::px(k.rowH);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const bool narrow = avail.x < 900 * gUi;
    ImGui::BeginChild("##hbody", ImVec2(0, avail.y - statusH), 0, ImGuiWindowFlags_NoScrollbar);
    const float rightW = narrow ? 0 : kit::px(384);
    auto right = [&] {
        ImGui::BeginChild("##hright", ImVec2(rightW, narrow ? kit::px(420) : 0), ImGuiChildFlags_Borders);
        catchCard(a, v, cc); ImGui::Spacing(); radiosMini(a, v, cc); ImGui::Spacing(); thisHunt(v);
        ImGui::EndChild();
    };
    auto left = [&] {
        const float w = narrow ? 0 : ImGui::GetContentRegionAvail().x - rightW - kit::px(k.s8);
        ImGui::BeginChild("##hleft", ImVec2(w, 0));
        const float h = ImGui::GetContentRegionAvail().y;
        const float specH = std::min(kit::px(318), h * 0.5f);
        spectrum(a, v, cc, ImVec2(0, specH));
        foundList(a, v, h - specH - kit::px(k.s8));
        ImGui::EndChild();
    };
    if (narrow) { right(); left(); } else { left(); ImGui::SameLine(0, kit::px(k.s8)); right(); }
    ImGui::EndChild();
    kit::statusBarBegin(avail.x);
    std::string rs;
    for (const FreqRange& r : U.ranges) { if (!rs.empty()) rs += ", "; char b[32]; snprintf(b, sizeof b, "%.0f-%.0f", r.loHz / 1e6, r.hiHz / 1e6); rs += b; }
    ImGui::Text("%s %s MHz   %s", tr("Scan"), rs.c_str(), tr("Space start / stop   H hold   S skip   L lock out"));
    kit::statusBarEnd();
}
