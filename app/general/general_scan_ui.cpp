// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Scan bar of the General screen (logic: general_scan.h). Scan memories / Scan this band / Stop / Lock out / Priority, in the demodulator that is
// on: each step is generalSetListenHz (the channel marker, or a live retune of the radio when it leaves the captured band), so no mode switch and no
// restart. A memory that needs another mode hands the whole scan to the Scanner window (scannerLoadList), which switches modes.
#include "../app.h"
#include "../memory/memory_options.h"
#include "../ui/ui_common.h"
#include "general_panels.h"
#include "general_scan.h"
#include "../scan/scan_plan.h"
#include "imgui.h"
#include <GLFW/glfw3.h>
#include <cmath>

namespace {

genscan::Scan gScan;
genscan::Settings gSet;
std::string gKey, gNote;      // the mode key the scan runs in; a plain note under the bar (nothing to scan, fell back ...)
bool gKeyToggle = false, gKeyLock = false;   // the / and L keys (generalShortcuts), handled on the next frame of the bar
double gDialSetMhz = 0;       // the dial after the scan's last tuneTo(); a move away from it by hand stops the scan
void keyToggle(App&) { gKeyToggle = true; }
void keyLock(App&) { gKeyLock = true; }

std::string keyOf(const App& a) {
    for (int i = 0; i < kNumModes; i++) if (modeSelected(a, kModes[i])) return scanModeKey(kModes[i]);
    return "";
}

std::vector<genscan::Mem> scanMemories() {
    std::vector<genscan::Mem> v;
    for (const dect2::Memory& m : memoryBank().all()) {
        if (!m.scan || m.mode.empty() || m.freqHz == 0) continue;
        scanplan::Row r;
        scanplan::readRow(m.options, r);
        genscan::Mem x;
        x.mhz = (double)m.freqHz / 1e6; x.mode = m.mode; x.name = m.name; x.dwellSec = m.dwellSec; x.lockout = r.lockout; x.priority = r.priority;
        v.push_back(x);
    }
    return v;
}

// A lockout or a new priority is written back to the memory with that frequency (the same option keys the Scanner view uses).
void writeBack(double mhz, bool lockout, bool priority) {
    bool changed = false;
    for (const dect2::Memory& c : memoryBank().all()) {
        if (!c.scan || std::fabs((double)c.freqHz / 1e6 - mhz) > 1e-6) {
            if (priority && c.scan) if (dect2::Memory* m = memoryBank().find(c.id)) { scanplan::Row r; scanplan::readRow(m->options, r); if (r.priority) { r.priority = false; scanplan::writeRow(m->options, r); changed = true; } }
            continue;
        }
        if (dect2::Memory* m = memoryBank().find(c.id)) {
            scanplan::Row r; scanplan::readRow(m->options, r);
            if (lockout) r.lockout = true;
            if (priority) r.priority = true;
            scanplan::writeRow(m->options, r);
            changed = true;
        }
    }
    if (changed) memoryChanged();
}

void tuneTo(App& a, double mhz) { generalSetListenHz(a, mhz * 1e6); gDialSetMhz = a.freqMhz; }

}  // namespace

void generalScanBar(App& a) {
    const double now = glfwGetTime();
    bool sqOn = true, open = false, isLive = false; double stepHz = 25e3;
    generalScanInfo(a, sqOn, open, isLive, stepHz);
    const std::string key = keyOf(a);
    if (gScan.running() && key != gKey) { gScan.stop(); gNote = "Scan stopped: the mode changed."; }
    if (gScan.running() && genscan::movedByHand(gDialSetMhz, a.freqMhz, stepHz / 1e3)) { gScan.stop(); gNote = "Scan stopped: the dial moved."; }
    if (gScan.running() && gScan.tick(now, isLive, sqOn && open)) tuneTo(a, gScan.target().mhz);

    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Scan"));
    ImGui::SameLine(0, 6 * gUi);
    const bool running = gScan.running();
    generalScanHook = keyToggle; generalLockoutHook = keyLock; generalBookmarkHook = memoryStoreQuick;
    const bool keyStart = gKeyToggle && !running, keyStop = gKeyToggle && running, keyLockNow = gKeyLock && running;
    gKeyToggle = gKeyLock = false;
    const std::vector<genscan::Mem> all = scanMemories();
    ImGui::BeginDisabled(running || all.empty());
    char l[64];
    snprintf(l, sizeof l, "%s (%d)###gscanmem", tr("Scan memories"), (int)all.size());
    if (ImGui::SmallButton(l)) {
        gNote.clear();
        if (genscan::needsOtherMode(all, key)) {   // a memory in another mode: the Scanner window switches modes
            std::vector<ScanSeed> list;
            for (const genscan::Mem& m : all) list.push_back({m.mhz, m.mode, m.name, m.dwellSec, m.priority, m.lockout});
            scannerLoadList(a, list);
            gNote = "Some memories use another mode, so the Scanner window took over.";
        } else {
            gKey = key;
            if (!gScan.startMemories(genscan::sameMode(all, key), gSet, now)) gNote = "Nothing to scan: every memory is locked out.";
            else tuneTo(a, gScan.target().mhz);
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) wrapTooltip(380 * gUi, tr("Steps through the memories marked 'Include in the memory scan' in this demodulator and stops while the squelch is open. A memory that needs another mode hands the scan to the Scanner window."));
    ImGui::SameLine(0, 4 * gUi);
    double lo = 0, hi = 0, bstep = 0; std::string bname;
    const bool haveBand = bandPlanBoundsAt(a, generalListenHz(a), lo, hi, bstep, bname);
    ImGui::BeginDisabled(running || !haveBand);
    if (ImGui::SmallButton(tr("Scan this band")) || (keyStart && haveBand)) {
        gNote.clear(); gKey = key;
        const genscan::BandRange b = genscan::bandRange(lo, hi, (bstep > 0 ? bstep : stepHz) / 1e3);
        if (!gScan.startBand(b, key, gSet, now)) gNote = "This band cannot be scanned.";
        else tuneTo(a, gScan.target().mhz);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) wrapTooltip(380 * gUi, haveBand ? tr("Steps through the band the VFO is in, from the band plan, at its channel spacing.") : tr("The VFO is not inside a band of the active band plan."));
    ImGui::SameLine(0, 4 * gUi);
    ImGui::BeginDisabled(!running);
    if (ImGui::SmallButton(tr("Stop")) || keyStop) { gScan.stop(); gNote.clear(); }
    ImGui::SameLine(0, 4 * gUi);
    if (ImGui::SmallButton(tr("Lock out")) || keyLockNow) {
        const double f = gScan.target().mhz;
        const bool mem = gScan.what == genscan::What::Memories;
        if (gScan.lockout(now)) tuneTo(a, gScan.target().mhz); else gNote = "Nothing left to scan.";
        if (mem) writeBack(f, true, false);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) wrapTooltip(380 * gUi, tr("Skips this frequency from now on (a memory keeps the lockout) and moves on."));
    ImGui::SameLine(0, 4 * gUi);
    const bool memScan = running && gScan.what == genscan::What::Memories;
    ImGui::BeginDisabled(!memScan);
    if (ImGui::SmallButton(tr("Make priority"))) { writeBack(gScan.target().mhz, false, true); gScan.stop(); gNote = "Priority set: start the scan again."; }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) wrapTooltip(380 * gUi, tr("Marks this memory as the priority channel (one at a time): it is looked at every few seconds while the scan runs."));
    ImGui::SameLine(0, 8 * gUi);
    ImGui::Checkbox(tr("Priority"), &gSet.priorityOn);
    ImGui::SameLine(0, 4 * gUi);
    ImGui::SetNextItemWidth(60 * gUi);
    float rs = (float)gSet.resumeSec;
    if (ImGui::DragFloat("##gscanresume", &rs, 0.1f, 0.f, 30.f, "%.1f s")) gSet.resumeSec = rs;
    if (ImGui::IsItemHovered()) wrapTooltip(380 * gUi, tr("Resume delay: how long after the squelch closes the scan stays before moving on."));
    ImGui::SameLine(0, 8 * gUi);
    const std::string line = running ? gScan.status() : genscan::rule(gSet, sqOn);
    ImGui::TextColored(!sqOn ? pal::warnAmber() : pal::grey(), "%s", line.c_str());
    if (running && !sqOn) { ImGui::SameLine(0, 8 * gUi); ImGui::TextColored(pal::warnAmber(), "%s", tr("Squelch is off: the scan will not stop.")); }
    if (!gNote.empty()) { ImGui::SameLine(0, 8 * gUi); ImGui::TextColored(pal::warnAmber(), "%s", gNote.c_str()); }
}
