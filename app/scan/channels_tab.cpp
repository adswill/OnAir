// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Channels tab of the Scan view: the listening set as a grid of cards (frequency, mode, level, M / S / Rec, last heard).
// The set and its mix rules are in dect2/scan/channel_set.h (tests/scan/test_scan_channels.cpp). The hunt feeds it: while it is parked on
// a proven hit the channel at that frequency is open, and it closes after the hang.
#include "hunt_run.h"
#include "hunt_vm.h"
#include "../app.h"
#include "../ui/kit/kit.h"
#include "../ui/typography.h"
#include "../ui/ui_common.h"
#include "dect2/fastscan/handoff.h"
#include "dect2/scan/channel_set.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>
#include <vector>

namespace {
using dect2::scan::ChannelSet;
using dect2::scan::ListenChannel;

constexpr double kDefaultChannelHz = 12500;   // width of a channel the hunt or "+ Channel" adds

struct Ui {
    int filter = 0;   // 0 All, 1 Talking, 2 Recording, 3 Muted
} U;

ChannelSet& listening() { static ChannelSet s; return s; }

// The hunt's proof: while parked on a hit the channel at that frequency is open (the hang closes it after the hunt lets go).
void feedFromHunt(App& a, ChannelSet& s, double now) {
    const huntrun::HuntView v = huntrun::view(a);
    if (v.active && v.freqHz > 0 && v.state == dect2::fastscan::Handoff::Parked)
        s.proveVoice(v.freqHz, v.mode, kDefaultChannelHz, now, -200);
    s.tick(now);
}

bool passes(const ListenChannel& c, int filter) {
    switch (filter) {
        case 1: return c.open;
        case 2: return c.recording;
        case 3: return c.muted;
        default: return true;
    }
}

void channelCard(App& a, ChannelSet& s, const ListenChannel& c, double now, float width) {
    const kit::Tokens& k = kit::tokens();
    const float pad = kit::px(k.s4);
    ImGui::PushID(c.id);
    ImGui::BeginGroup();
    const float alpha = c.muted ? 0.62f : 1.f;
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    {
        typo::Scoped m(a.mono);
        if (c.open) ImGui::TextColored(k.accent, "%s", huntvm::mhzText(c.freqHz, 5).c_str());
        else ImGui::TextUnformatted(huntvm::mhzText(c.freqHz, 5).c_str());
    }
    ImGui::SameLine(0, pad);
    ImGui::TextDisabled("%s", c.mode.c_str());
    if (c.recording) { ImGui::SameLine(0, pad); ImGui::TextColored(k.error, "%s", tr("rec")); }
    const double hang = s.hangLeft(c, now);
    if (hang > 0) { ImGui::SameLine(0, pad); ImGui::TextDisabled("%.1f s", hang); }

    const float frac = (float)std::clamp((c.levelDb + 90.0) / 90.0, 0.0, 1.0);
    kit::meter(frac, width - 2 * pad);
    ImGui::TextDisabled("%.0f dB", c.levelDb);

    char heard[48];
    if (c.lastVoiceSec < 0) snprintf(heard, sizeof heard, "%s", tr("Nothing heard yet"));
    else snprintf(heard, sizeof heard, "%s %.0f s", tr("Last heard"), std::max(0.0, now - c.lastVoiceSec));
    ImGui::TextDisabled("%s", heard);

    // The three toggles: local copies, written back through the set so the mix rules stay in one place
    bool muted = c.muted, solo = c.solo, rec = c.recording;
    if (kit::toggleButton(tr("M"), &muted)) if (ListenChannel* p = s.find(c.id)) p->muted = muted;
    ImGui::SameLine(0, pad);
    if (kit::toggleButton(tr("S"), &solo)) if (ListenChannel* p = s.find(c.id)) p->solo = solo;
    ImGui::SameLine(0, pad);
    if (kit::toggleButton(tr("Rec"), &rec)) if (ListenChannel* p = s.find(c.id)) p->recording = rec;
    ImGui::SameLine(0, pad);
    if (kit::button(tr("Remove"))) s.remove(c.id);

    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::PopID();
}
}  // namespace

void channelsTab(App& a) {
    ChannelSet& s = listening();
    const double now = ImGui::GetTime();
    // The span the channels must sit in: the hunt's ranges (the radio's live IQ span replaces this when it is wired)
    const huntrun::HuntView v = huntrun::view(a);
    if (!v.ranges.empty()) {
        double lo = v.ranges.front().loHz, hi = v.ranges.front().hiHz;
        for (const auto& r : v.ranges) { lo = std::min(lo, r.loHz); hi = std::max(hi, r.hiHz); }
        s.setSpan((lo + hi) / 2, hi - lo);
    }
    feedFromHunt(a, s, now);

    const kit::Tokens& k = kit::tokens();
    const float gap = kit::px(k.s8);

    // Bar: add, filter, count, mute all, help
    if (kit::button(tr("+ Channel"), true)) {
        const double hz = a.freqMhz * 1e6;
        s.add(hz, v.mode, kDefaultChannelHz);
    }
    ImGui::SameLine(0, gap);
    const char* filters[] = {tr("All"), tr("Talking"), tr("Recording"), tr("Muted")};
    ImGui::SetNextItemWidth(kit::px(140));
    kit::combo("##chfilter", &U.filter, filters, 4);
    ImGui::SameLine(0, gap);
    ImGui::TextDisabled("%d / %d", s.openCount(), (int)s.channels().size());
    ImGui::SameLine(0, kit::px(k.s4));
    ImGui::TextDisabled("(?)");
    kit::tooltip(tr("Channels open when the hunt hears voice and close after the hang. Solo plays only the soloed channels."));
    if (kit::button(tr("Mute all"))) s.muteAll(true);
    ImGui::SameLine(0, kit::px(k.s4));
    if (kit::button(tr("Unmute all"))) s.muteAll(false);

    ImGui::Separator();
    if (s.channels().empty()) { kit::emptyState(tr("No channels. Catches appear here.")); return; }

    // Grid of cards: 1 px hairline gaps, as many 260 px columns as fit
    const float avail = ImGui::GetContentRegionAvail().x;
    const float colW = kit::px(260);
    const int cols = std::max(1, (int)((avail + 1.f) / (colW + 1.f)));
    const float tileW = (avail - (cols - 1)) / cols;
    int shown = 0;
    const std::vector<ListenChannel> list = s.channels();   // a copy: a card's Remove changes the set
    for (const ListenChannel& c : list) {
        if (!passes(c, U.filter)) continue;
        if (shown % cols) ImGui::SameLine(0, 1.f);
        channelCard(a, s, c, now, tileW);
        shown++;
    }
}
