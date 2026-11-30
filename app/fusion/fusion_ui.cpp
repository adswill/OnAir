// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Yaesu System Fusion screens (work in progress): lock, frame counts, call mode, source / destination callsigns, repeater, the slow data
// text and the state of the speech codec plug-in. The voice needs a codec that the user installs (codec id "ysf", docs/CODECS.md).
#include "app.h"
#include "ease/ease_ui.h"
#include "ui/kit/mode_frame.h"
#include "ui/kit/session_list.h"
#include "voice/voice_monitor_ui.h"
#include "codec/speech_codec_ui.h"
#include "dect2/fusion/fusion_rx.h"
#include "dect2/common/time_fmt.h"
#include "../adsb/adsb_map.h"
#include "ui/kit/theme_tokens.h"
#include "ui/ui_common.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstdio>
#include <memory>
#include <string>

namespace {

bool live(const App& a) { return a.rx.standard == 129; }   // the engine reports its standard code (130) minus one

struct State {
    bool wasRunning = false;
    float pushedVol = -1;
    bool pushedMute = false;
    bool codecGiven = false;                          // the plug-in was handed to the receiver
    std::unique_ptr<dect2::codec::SpeechCodec> codec;
    adsbmap::View map; bool mapFollow = true, mapLoaded = false;
} S;

const char* frameName(int fi) { return fi == 0 ? "header" : fi == 1 ? "communication" : fi == 2 ? "terminator" : fi == 3 ? "test" : "-"; }
const char* dataName(int dt) { return dt == 0 ? "V/D mode 1" : dt == 1 ? "data FR" : dt == 2 ? "V/D mode 2" : dt == 3 ? "voice FR" : "-"; }
const char* callName(int cm) { return cm == 0 ? "group / CQ" : cm == 3 ? "individual" : cm < 0 ? "-" : "reserved"; }
const char* routeName(int mr) { return mr == 0 ? "direct" : mr == 1 ? "downlink (uplink idle)" : mr == 2 ? "downlink (uplink busy)" : mr < 0 ? "-" : "reserved"; }

void field(const char* label, const std::string& v) {
    if (v.empty()) ImGui::TextDisabled("%s: -", label);
    else ImGui::Text("%s: %s", label, v.c_str());
}

// the whole-span bank makes a receiver per carrier: each opens its own decoder from the same plug-in
std::function<std::unique_ptr<dect2::codec::SpeechCodec>()> codecFactory() {
    return [] {
        std::unique_ptr<dect2::codec::SpeechCodec> c;
        // the notice was accepted when the first one loaded; called from the engine thread, so no UI state is touched
        dect2::codec::loadSpeechCodecInDirs("ysf", appcodec::codecSearchPaths(), true, c);
        return c;
    };
}

// the call log: when, who called whom, through which repeater
void logView(App& a) {
    const auto& calls = a.rx.fusion.calls;
    if (!ImGui::BeginTable("##ysflog", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Source")); ImGui::TableSetupColumn(tr("Destination"));
    ImGui::TableSetupColumn(tr("Repeater downlink")); ImGui::TableSetupColumn(tr("Repeater uplink"));
    ImGui::TableHeadersRow();
    for (const auto& c : calls) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(c.utc).c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(c.src.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(c.dest.empty() ? "-" : c.dest.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(c.down.empty() ? "-" : c.down.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(c.up.empty() ? "-" : c.up.c_str());
    }
    ImGui::EndTable();
    if (calls.empty()) ImGui::TextDisabled("%s", tr("no call yet"));
}

// the positions the radios sent (GPS block of the slow data), the newest of each callsign, on the map
void mapView(App& a) {
    const dect2::FusionTelemetry& t = a.rx.fusion;
    struct Pt { std::string call; double lat, lon; };
    std::vector<Pt> pts;
    auto add = [&](const std::string& call, double la, double lo) {
        for (const Pt& p : pts) if (p.call == call) return;
        pts.push_back({call, la, lo});
    };
    if (t.hasGps && !t.src.empty()) add(t.src, t.gpsLat, t.gpsLon);
    for (const auto& c : t.calls) if (c.hasGps) add(c.src, c.lat, c.lon);
    if (!S.mapLoaded) { S.mapLoaded = true; S.map.zoom = 9; }
    const ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(120.f, ImGui::GetContentRegionAvail().y));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (S.mapFollow && !pts.empty()) {
        double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180;
        for (const Pt& p : pts) { la0 = std::min(la0, p.lat); la1 = std::max(la1, p.lat); lo0 = std::min(lo0, p.lon); lo1 = std::max(lo1, p.lon); }
        S.map.lat = (la0 + la1) / 2; S.map.lon = (lo0 + lo1) / 2;
        const double span = std::max(0.005, std::max(lo1 - lo0, (la1 - la0) * 1.4));
        S.map.zoom = std::max(2, std::min(14, (int)std::floor(std::log2(0.7 * size.x * 360.0 / (256.0 * span)))));
    }
    const double lat0 = S.map.lat, lon0 = S.map.lon; const int zoom0 = S.map.zoom;
    adsbmap::draw(S.map, size);
    adsbmap::fullCorner(p0, size);
    if (S.map.lat != lat0 || S.map.lon != lon0 || S.map.zoom != zoom0) S.mapFollow = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    for (const Pt& p : pts) {
        const ImVec2 q = adsbmap::project(p.lat, p.lon);
        dl->AddCircleFilled(q, 5.f * gUi, kit::u32(kit::tokens().accent));
        dl->AddCircle(q, 5.f * gUi, adsbmap::tint(adsbmap::panelColour(), 200));
        if (adsbmap::labelsAt(S.map.zoom, false)) {
            const unsigned c = adsbmap::overlayText();
            dl->AddText(ImVec2(q.x + 9 * gUi, q.y - 7 * gUi), adsbmap::tint(c, 230), p.call.c_str());
        }
    }
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + 8 * gUi));
    mapCornerButtons(S.map, S.mapFollow, "never the position itself");
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
    if (pts.empty()) adsbmap::legend(size.x, "%s", tr("no positions yet (GPS in the slow data)"));
    else adsbmap::legend(size.x, "%zu positions", pts.size());
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));
}

void tick(App& a) {
    if (!a.engine.running()) { S.wasRunning = false; return; }
    dect2::FusionReceiver& r = a.engine.fusion();
    // Load the voice codec while the mode runs, whichever tab is drawn (the tab only shows the state).
    if (live(a) && !S.codecGiven &&
        appcodec::speechCodecPoll("ysf", S.codec).status == dect2::codec::CodecStatus::Ready && S.codec) {
        r.setSpeechCodec(std::move(S.codec), std::string());
        S.codecGiven = true;
        a.engine.setFusionCodecFactory(codecFactory());
    }
    if (!S.wasRunning || a.volume != S.pushedVol || a.muted != S.pushedMute) {
        r.setVolume(a.volume); r.setMuted(a.muted);
        S.pushedVol = a.volume; S.pushedMute = a.muted;
    }
    S.wasRunning = true;
}

void codecBlock(App& a) {
    const dect2::FusionTelemetry& t = a.rx.fusion;
    ImGui::Spacing();
    ImGui::TextUnformatted("Voice");
    appcodec::voiceCodecLine("ysf", "AMBE+2 (Yaesu)");
    if (!S.codecGiven) {
        // the gate draws the not-installed text, the notice dialog or the load error, and hands over the codec once it is ready
        if (appcodec::speechCodecGate("ysf", S.codec)) {
            a.engine.fusion().setSpeechCodec(std::move(S.codec), std::string());
            S.codecGiven = true;
            a.engine.setFusionCodecFactory(codecFactory());
        }
    }
    if (ImGui::TreeNode("Install helper##ysf")) { appcodec::codecInstallHelper("ysf"); ImGui::TreePop(); }
    if (S.codecGiven) ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.6f, 1), "codec ready: %llu of %llu voice frames decoded", (unsigned long long)t.voiceDecoded, (unsigned long long)t.voiceSubFrames);
    else ImGui::TextDisabled("no audio until the codec above is ready. Callsigns and data are still decoded (%llu voice frames received)", (unsigned long long)t.voiceSubFrames);
}

void tab(App& a) {
    {   // the voice monitor's strip, the same in every voice mode
        const dect2::FusionTelemetry& t = a.rx.fusion;
        voiceui::Link l;
        l.live = live(a); l.locked = l.live && t.dataValid; l.codecName = "AMBE+2 (Yaesu)"; l.codecId = "ysf";
        l.codecReady = S.codecGiven;
        const double tot = (double)t.dchOk + (double)t.dchBad;
        l.errorRate = l.locked && tot > 20 ? (float)(t.dchBad / tot) : -1.f;   // the frames whose data channel failed its check
        voiceui::strip(a, "ysf", "Yaesu System Fusion", l);
    }
    kit::modeHeader({128, "Yaesu Fusion", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    static int fview = 0;
    kit::modeNav("ysfv", fview, {{tr("Live"), 0}, {tr("Calls"), 1}, {tr("Log"), 2}, {tr("Map"), 3}});
    if (fview == 1) { kit::sessionItems(128, 1, "ysf"); return; }
    if (fview == 2) { logView(a); return; }
    if (fview == 3) { mapView(a); return; }
    if (!live(a)) {
        ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "tune to a Yaesu Fusion channel (2 m or 70 cm, 12.5 kHz) and start the receiver");
        codecBlock(a);
        return;
    }
    const dect2::FusionTelemetry& t = a.rx.fusion;
    ImGui::TextUnformatted("Yaesu System Fusion: C4FM 4800 symbols/s, 12.5 kHz");
    ImGui::Spacing();
    ImGui::Text("Lock: %s", t.dataValid ? "receiving" : t.blocksOk ? "idle (last transmission below)" : "listening");
    ImGui::Text("Frames: %llu good, %llu bad (headers %llu, communication %llu, terminators %llu)", (unsigned long long)t.blocksOk,
                (unsigned long long)t.blocksBad, (unsigned long long)t.headers, (unsigned long long)t.comms, (unsigned long long)t.terminators);
    ImGui::Text("Data channel units: %llu good, %llu bad", (unsigned long long)t.dchOk, (unsigned long long)t.dchBad);
    ImGui::Text("Level %.0f dBFS, offset %+.0f Hz, SNR %.0f dB%s", t.levelDb, t.cfoHz, t.snrDb, t.inverted ? ", spectrum mirrored" : "");
    ImGui::Spacing();
    ImGui::Text("Last frame: %s, %s, frame %d of %d", frameName(t.frameType), dataName(t.dataType), t.fn + 1, t.ft + 1);
    ImGui::Text("Call mode: %s", callName(t.callMode));
    ImGui::Text("Routing: %s%s", routeName(t.routing), t.voip == 1 ? ", via internet" : "");
    if (t.squelch > 0) ImGui::Text("Squelch code: %d", t.squelch);
    ImGui::Spacing();
    field("Source", t.src);
    field("Destination", t.dest);
    field("Repeater downlink", t.down);
    field("Repeater uplink", t.up);
    if (t.haveCsd[2]) ImGui::Text("Supplementary: %s | %s | %s | %s", t.rem[0].c_str(), t.rem[1].c_str(), t.rem[2].c_str(), t.rem[3].c_str());
    ImGui::Spacing();
    ImGui::TextUnformatted("Position / slow data text");
    if (t.hasGps) ImGui::Text("%s: %s, %.5f %.5f", tr("GPS"), t.radioModel.empty() ? "-" : t.radioModel.c_str(), t.gpsLat, t.gpsLon);
    if (!t.gpsExtraHex.empty()) ImGui::TextDisabled("%s: %s", tr("GPS bytes after the fields"), t.gpsExtraHex.c_str());
    if (t.slowText.empty() && t.slowHex.empty()) ImGui::TextDisabled("none received (the GPS data format is not in the public specification, so only the text is shown)");
    else {
        std::string shown = t.slowText;
        if (!t.slowHex.empty()) shown += (shown.empty() ? "" : "\n") + std::string(tr("Hex")) + ": " + t.slowHex;
        ImGui::TextWrapped("%s", shown.c_str());
    }
    codecBlock(a);
    ImGui::Spacing();
    ImGui::TextDisabled("Input %.0f Hz, centre %.4f MHz", t.inputRate, t.centerHz / 1e6);
    wideCarriersTable(a, 0);   // whole span: every Fusion carrier in the span (callsigns; the sound of the one listened to)
}

void receiver(App& a) {
    easeui::repeaterPicker(a, "Fusion");
    if (!live(a)) return;
    const dect2::FusionTelemetry& t = a.rx.fusion;
    ImGui::Text("%s", dect2::fusionSummary(t).c_str());
    ImGui::Text("frames %llu, level %.1f dBFS, offset %+.1f Hz", (unsigned long long)t.blocksOk, t.levelDb, t.cfoHz);
}

void list(App&) {}

void status(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("State");
    ImGui::SameLine();
    ImGui::TextUnformatted(live(a) ? dect2::fusionSummary(a.rx.fusion).c_str() : (a.engine.running() ? "starting" : "stopped"));
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "Yaesu Fusion";
    if (live(a)) l2 = dect2::fusionSummary(a.rx.fusion);
}

} // namespace

extern const ModeUi kFusionUi;
const ModeUi kFusionUi = {
    .sideTitle = "CALLS",
    .tabName = "Fusion",
    .tabIcon = Ic::Radio,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .status = status,
    .summary = summary,
    .tick = tick,
};
