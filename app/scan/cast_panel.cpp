// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a TV or speaker (DLNA / UPnP renderers on the home network). Outputs tab, below the network tuner. The network is searched only when
// the user presses "Find devices"; the playing service goes out as a transport stream from the network tuner (docs/CAST.md).
#include "../app.h"
#include "dect2/net/cast.h"
#include "dect2/net/chromecast.h"
#include <random>

static bool gCasting = false;   // shared with the Cast buttons of the TV and radio panels

void castPanel(App& a) {
    static dect2::cast::Caster caster;
    static dect2::cast::Chromecaster chrome;
    static int pick = -1;
    static bool& casting = gCasting;
    static std::string msg, deviceName;
    const bool haveCc = dect2::cast::Chromecaster::available();
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0); ImGui::TextColored(pal::heading(), "%s", tr("Cast to a TV or speaker")); ImGui::PopTextWrapPos();
    const int sid = a.engine.player().selected();
    const bool searching = caster.searching() || chrome.searching();
    ImGui::BeginDisabled(searching);
    if (ImGui::Button(tr("Find devices"))) { caster.discover(); if (haveCc) chrome.discover(); pick = -1; msg.clear(); }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (searching) ImGui::TextDisabled(tr("looking on your network..."));
    const auto devs = caster.devices();
    if (!searching && devs.empty() && ImGui::IsItemHovered() == false) ImGui::TextDisabled(tr("Press Find devices. Nothing is sent on the network before that."));
    const auto ccs = chrome.devices();
    const int nUp = (int)devs.size();
    for (int i = 0; i < nUp; i++)
        if (ImGui::Selectable((devs[i].name + "##cast" + std::to_string(i)).c_str(), pick == i)) pick = i;
    for (int i = 0; i < (int)ccs.size(); i++)
        if (ImGui::Selectable((ccs[i].name + " (Chromecast)##cc" + std::to_string(i)).c_str(), pick == nUp + i)) pick = nUp + i;
    ImGui::BeginDisabled(pick < 0 || pick >= nUp + (int)ccs.size() || sid < 0);
    if (ImGui::Button(tr("Cast the playing service"))) {
        // the renderer fetches the stream from this computer: the network tuner must be reachable on the network, with a key
        NetTunerStats ns = a.net.stats();
        if (!ns.running || !a.netLan || !a.netKey[0]) {
            if (!a.netKey[0]) snprintf(a.netKey, sizeof a.netKey, "%08x", (unsigned)std::random_device{}());
            a.net.stop();
            a.netLan = true;
            NetTunerConfig nc; nc.port = std::max(1024, std::min(65535, a.netPort)); nc.localOnly = false; nc.key = a.netKey;
            a.netOn = a.net.start(nc);
            a.engine.log(a.netOn ? "network tuner on port " + std::to_string(nc.port) + " (for casting)" : "network tuner: " + a.net.stats().error);
            ns = a.net.stats();
        }
        const auto addrs = a.net.addresses();
        if (ns.running && !addrs.empty()) {
            const std::string base = "http://" + addrs[0] + ":" + std::to_string(ns.port);
            const std::string url = base + "/stream/" + std::to_string(sid) + "?key=" + a.netKey;
            const std::string hls = base + "/hls/" + std::to_string(sid) + "/index.m3u8?key=" + a.netKey;
            std::string err;
            if (pick < nUp) {
                dect2::cast::Format used;
                casting = caster.playBest(devs[pick], url, hls, "OnAir", used, err);   // the transport stream, or HLS when the renderer lists only that
                deviceName = devs[pick].name;
            } else {
                const auto& c = ccs[pick - nUp];
                casting = chrome.play(c, hls, "application/x-mpegURL", "OnAir", err);
                deviceName = c.name;
            }
            msg = casting ? "" : err;
            a.engine.log(casting ? "casting to " + deviceName : "casting failed: " + err);
        } else msg = tr("The network tuner is not reachable from the network.");
    }
    ImGui::EndDisabled();
    if (sid < 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Play a service first (click it in the list), then pick a device."));
    if (casting) {
        ImGui::SameLine(); ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1), tr("casting to %s"), deviceName.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("stop casting"))) {
            std::string err;
            chrome.stop();
            for (auto& d : devs) if (d.name == deviceName) caster.stop(d, err);
            casting = false;
            msg = err;
        }
    }
    if (!msg.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(ImVec4(0.95f, 0.4f, 0.3f, 1), "%s", msg.c_str()); ImGui::PopTextWrapPos(); }
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Smart TVs and many speakers (DLNA / UPnP). No device in the list? They must be on the same Wi-Fi network as this computer, and the TV's media renderer must be on. Starting takes several seconds. The picture and sound go out as broadcast; your own sound plays on as usual."));
    ImGui::PopTextWrapPos();
}

// The Cast button of the TV and radio panels: opens the same device list; shows Stop while casting.
void castButton(App& a) {
    if (ImGui::Button(((gCasting ? std::string(tr("Stop cast")) : std::string(tr("Cast"))) + "##castbtn").c_str())) {
        ImGui::OpenPopup("##castpop");   // while casting, the list has the stop button
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Send the playing service to a TV or speaker on your network. Nothing is sent until you press Find devices."));
    if (ImGui::BeginPopup("##castpop")) { castPanel(a); ImGui::EndPopup(); }
}
