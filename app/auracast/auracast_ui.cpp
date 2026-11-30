// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast (Bluetooth LE Audio broadcast) screens, receive only: the broadcasts heard (name, language, program info, public or encrypted, codec, signal)
// and Listen, which plays the LC3 sound of one broadcast. Encrypted broadcasts play only with the Broadcast Code the user types in.
#include "app.h"
#include "dect2/common/diag.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/audio/audioout.h"
#include "dect2/auracast/auracast_lc3.h"
#include "dect2/auracast/auracast_rx.h"
#include "dect2/auracast/auracast_tel.h"
#include "dect2/dsp/resampler.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct State {
    int sel = -1, bis = 1, side = 2;   // selected broadcast, its BIS, 0 left / 1 right / 2 both
    bool listen = false;
    char code[24] = {};
    uint32_t codeFor = 0;
} S;

dect2::AudioOut gOut;
dect2::RationalResampler gRs;
int gRsRate = 0;
constexpr int kOutRate = 48000;

bool live(const App& a) { return a.rx.standard == 903; }   // the engine reports its standard code minus one

// Moves the sound of the selected BIS to the speaker (called every frame the tab is drawn)
void pump(App& a) {
    if (!S.listen || !live(a)) { if (gOut.running()) gOut.stop(); return; }
    std::vector<float> pcm; int rate = 0;
    if (!a.engine.auracast().takeAudio(S.sel, S.bis, pcm, rate) || rate <= 0 || pcm.empty()) return;
    const int ch = std::max(1, a.engine.auracast().audioChannels(S.sel, S.bis));
    if (!gOut.running()) gOut.start(kOutRate);
    gOut.setVolume(a.volume); gOut.setMuted(a.muted);
    if (rate != gRsRate) { gRsRate = rate; gRs.configure(rate, kOutRate); }
    const size_t n = pcm.size() / (size_t)ch;
    std::vector<dect2::cf32> l(n), r(n), ol, orr;
    for (size_t i = 0; i < n; i++) {
        const float L = pcm[i * ch], R = pcm[i * ch + (ch > 1 ? 1 : 0)];
        l[i] = dect2::cf32(S.side == 1 ? R : L, 0.f);
        r[i] = dect2::cf32(S.side == 0 ? L : R, 0.f);
    }
    static dect2::RationalResampler rr; static int rrRate = 0;
    if (rrRate != rate) { rrRate = rate; rr.configure(rate, kOutRate); }
    gRs.process(l.data(), n, ol); rr.process(r.data(), n, orr);
    const size_t m = std::min(ol.size(), orr.size());
    std::vector<float> st(m * 2);
    for (size_t i = 0; i < m; i++) { st[2 * i] = ol[i].real(); st[2 * i + 1] = orr[i].real(); }
    if (m) gOut.write(st.data(), (int)m);
}

std::string codecText(const dect2::AuracastBroadcast& b) {
    if (b.codingFormat == 0x06) { char t[64]; snprintf(t, sizeof t, "LC3 %.1f kHz, %.1f ms, %d octets", b.samplingHz / 1000.0, b.frameMs, b.octets); return t; }
    return b.hasBase ? "other codec" : "-";
}

void listen(App& a, const std::vector<dect2::AuracastBroadcast>& bc) {
    if (S.sel < 0 || S.sel >= (int)bc.size()) { ImGui::TextDisabled("%s", tr("Click a broadcast to select it.")); return; }
    const dect2::AuracastBroadcast& b = bc[(size_t)S.sel];
    ImGui::Text("%s", b.name.empty() ? tr("(no name)") : b.name.c_str());
    if (ImGui::Checkbox(tr("Listen"), &S.listen)) {}
    ImGui::SameLine(); ImGui::SetNextItemWidth(70 * gUi);
    if (b.numBis > 1) { ImGui::SliderInt("##acbis", &S.bis, 1, b.numBis, tr("Stream %d")); } else S.bis = 1;
    ImGui::SameLine(); ImGui::SetNextItemWidth(90 * gUi);
    const char* sides[3] = {tr("Left"), tr("Right"), tr("Both")};
    if (ImGui::BeginCombo("##acside", sides[S.side])) { for (int i = 0; i < 3; i++) if (ImGui::Selectable(sides[i], i == S.side)) S.side = i; ImGui::EndCombo(); }
    if (b.encrypted && b.hasId) {
        if (S.codeFor != b.broadcastId) { S.codeFor = b.broadcastId; S.code[0] = 0; }
        ImGui::SetNextItemWidth(180 * gUi);
        if (ImGui::InputTextWithHint("##accode", tr("Broadcast Code (up to 16 characters)"), S.code, sizeof S.code, ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit())
            if (!a.engine.auracast().setBroadcastCode(b.broadcastId, S.code)) DIAG(718264, "The Broadcast Code %s is longer than 16 characters, so it was not used and the encrypted broadcast stays silent.", S.code);
    }
    ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", b.audioStatus.c_str()); ImGui::PopTextWrapPos();
    const std::string why = dect2::auracast::lc3Status();
    if (!why.empty()) { ImGui::TextDisabled("(?)"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", why.c_str()); }
}

void tab(App& a) {
    pump(a);
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& bc = a.rx.auracast.broadcasts;
    char cl[40]; snprintf(cl, sizeof cl, "%s##acclr", tr("Clear"));
    if (ImGui::Button(cl)) { a.engine.auracast().clearResults(); S.sel = -1; }
    ImGui::Spacing();
    if (ImGui::BeginTable("##acb", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, std::max(120.f * gUi, ImGui::GetContentRegionAvail().y - 110 * gUi)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Name")); ImGui::TableSetupColumn(tr("Language")); ImGui::TableSetupColumn(tr("Program"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Access")); ImGui::TableSetupColumn(tr("Codec")); ImGui::TableSetupColumn(tr("Streams")); ImGui::TableSetupColumn("RSSI");
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < bc.size(); i++) {
            const auto& b = bc[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable((std::string(b.name.empty() ? "(no name)" : b.name.c_str()) + "##acr" + std::to_string(i)).c_str(), S.sel == (int)i, ImGuiSelectableFlags_SpanAllColumns)) { S.sel = (int)i; S.bis = 1; }
            ImGui::TableNextColumn(); ImGui::TextUnformatted(b.language.empty() ? "-" : b.language.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(b.programInfo.empty() ? "-" : b.programInfo.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(b.encrypted ? tr("encrypted") : tr("public"));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(codecText(b).c_str());
            ImGui::TableNextColumn(); ImGui::Text("%d", b.numBis);
            ImGui::TableNextColumn(); ImGui::Text("%.0f dB", b.rssiDbfs);
        }
        ImGui::EndTable();
    }
    if (bc.empty()) ImGui::TextDisabled("%s", tr("no broadcast yet"));
    if (ImGui::CollapsingHeader(trw("Listen"), ImGuiTreeNodeFlags_DefaultOpen)) listen(a, bc);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    for (const auto& b : a.rx.auracast.broadcasts) { ImGui::PushTextWrapPos(0); ImGui::Text("%s  %s  %s", b.name.c_str(), b.language.c_str(), b.encrypted ? tr("encrypted") : tr("public")); ImGui::PopTextWrapPos(); }
    if (a.rx.auracast.broadcasts.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::AuracastTelemetry& t = a.rx.auracast;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::auracastSummary(t).c_str());
    kv(tr("input"), "%.3f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    kv(tr("signal time"), "%.1f s", t.timeSec);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Broadcasts"), !on ? 0 : a.rx.auracast.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::auracastSummary(a.rx.auracast).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "Auracast";
    if (live(a)) l2 = dect2::auracastSummary(a.rx.auracast);
}

} // namespace

extern const ModeUi kAuracastUi;
const ModeUi kAuracastUi = {.sideTitle = "BROADCASTS", .tabName = "Auracast", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
