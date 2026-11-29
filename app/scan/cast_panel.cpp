// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a TV or speaker (DLNA / UPnP renderers on the home network). Outputs tab, below the network tuner. The network is searched only when
// the user presses "Find devices"; the playing service goes out as a transport stream from the network tuner (docs/CAST.md).
#include "../app.h"
#include "dect2/net/cast.h"
#include <random>

void castPanel(App& a) {
    static dect2::cast::Caster caster;
    static int pick = -1;
    static bool casting = false;
    static std::string msg, deviceName;
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0); ImGui::TextColored(pal::heading(), "Cast to a TV or speaker"); ImGui::PopTextWrapPos();
    const int sid = a.engine.player().selected();
    const bool searching = caster.searching();
    ImGui::BeginDisabled(searching);
    if (ImGui::Button("Find devices")) { caster.discover(); pick = -1; msg.clear(); }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (searching) ImGui::TextDisabled("looking on your network...");
    const auto devs = caster.devices();
    if (!searching && devs.empty() && ImGui::IsItemHovered() == false) ImGui::TextDisabled("Press Find devices. Nothing is sent on the network before that.");
    for (int i = 0; i < (int)devs.size(); i++)
        if (ImGui::Selectable((devs[i].name + "##cast" + std::to_string(i)).c_str(), pick == i)) pick = i;
    ImGui::BeginDisabled(pick < 0 || pick >= (int)devs.size() || sid < 0);
    if (ImGui::Button("Cast the playing service")) {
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
            const std::string url = "http://" + addrs[0] + ":" + std::to_string(ns.port) + "/stream/" + std::to_string(sid) + "?key=" + a.netKey;
            std::string err;
            casting = caster.play(devs[pick], url, "OnAir", err);
            deviceName = devs[pick].name;
            msg = casting ? "" : err;
            a.engine.log(casting ? "casting to " + deviceName : "casting failed: " + err);
        } else msg = "The network tuner is not reachable from the network.";
    }
    ImGui::EndDisabled();
    if (sid < 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Play a service first (click it in the list), then pick a device.");
    if (casting) {
        ImGui::SameLine(); ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1), "casting to %s", deviceName.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("stop casting")) {
            std::string err;
            for (auto& d : devs) if (d.name == deviceName) caster.stop(d, err);
            casting = false;
            msg = err;
        }
    }
    if (!msg.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(ImVec4(0.95f, 0.4f, 0.3f, 1), "%s", msg.c_str()); ImGui::PopTextWrapPos(); }
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Smart TVs and many speakers (DLNA / UPnP). No device in the list? They must be on the same Wi-Fi network as this computer, and the TV's media renderer must be on. Starting takes several seconds. The picture and sound go out as broadcast; your own sound plays on as usual.");
    ImGui::PopTextWrapPos();
}
