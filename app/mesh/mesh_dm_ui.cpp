// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Mesh "DMs" view: one row per direct message, one thread per node pair; a click shows the packet details. The map draws a line between
// the two nodes of a thread when both positions are known (dmLines, called by mapView).
#include "mesh_internal.h"
#include "mesh_dm_logic.h"
#include "ui/ui_common.h"

namespace meshui {

namespace {
std::string selRow;   // protocol + "|" + sender + "|" + packet time: the selected message
std::string selPair;  // protocol + "|" + a + "|" + b: the thread drawn bold on the map

std::string pairKey(const DmThread& th) { return std::to_string(th.protocol) + "|" + th.a + "|" + th.b; }

void details(const dect2::MeshTelemetry& t, const DmRow& r) {
    const dect2::MeshPacket& p = *r.p;
    if (!r.text.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(r.text.c_str()); ImGui::PopTextWrapPos(); }
    const auto kv = [](const char* k, const std::string& v) { ImGui::TextDisabled("%s", k); ImGui::SameLine(110 * gUi); ImGui::TextUnformatted(v.c_str()); };
    char b[64];
    if (p.packetId) { snprintf(b, sizeof b, "%08x", p.packetId); kv("packet id", b); }
    kv("type", p.type);
    if (p.protocol == 1) {
        snprintf(b, sizeof b, "%d / %d", p.hopLimit, p.hopStart); kv("hop limit / start", b);
        if (p.relayNode >= 0) { snprintf(b, sizeof b, "%02x", p.relayNode); kv("relay", b); }
        kv("via MQTT", p.viaMqtt ? "yes" : "no");
        kv("want ack", p.wantAck ? "yes" : "no");
        if (p.channelHash >= 0) { snprintf(b, sizeof b, "%02x", p.channelHash); kv("channel hash", b); }
        kv("PKI", p.pki ? "yes" : "no");
    } else {
        if (p.routeType >= 0) { snprintf(b, sizeof b, "%d", p.routeType); kv("route type", b); }
        if (p.pathLen >= 0) { snprintf(b, sizeof b, "%d", p.pathLen); kv("path length", b); }
        if (!p.path.empty()) kv("path", p.path);
        if (!p.srcHash.empty()) kv("src / dst hash", p.srcHash + " / " + p.dstHash);
    }
    snprintf(b, sizeof b, "%zu bytes", p.payloadLen ? p.payloadLen : (size_t)p.size); kv("payload", b);
    snprintf(b, sizeof b, "%d (%s)", r.copies, r.copies > 1 ? "retries or relays heard" : "heard once"); kv("copies", b);
    kv("ack", r.acked ? "seen" : "not seen");
    if (!p.dmKey.empty()) kv("key", p.dmKey);
    (void)t;
}
}  // namespace

void dmView(const App& a) {
    const dect2::MeshTelemetry& t = a.rx.mesh;
    if (!live(a)) { ImGui::TextDisabled("%s", tr("start the receiver")); return; }
    const auto th = dmThreads(t, [&a](int pr) { return shows(a, pr); });
    ImGui::TextDisabled("%zu %s", th.size(), th.size() == 1 ? "thread" : "threads");
    ImGui::SameLine(0, 8 * gUi); ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Direct messages are readable only with your own node key (Voice keys window). Others show as encrypted for the recipient."));
    const float H = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##dml", ImVec2(0, selRow.empty() ? H : H * 0.62f), ImGuiChildFlags_Borders);
    const DmRow* chosen = nullptr;
    for (const auto& x : th) {
        const std::string head = x.nameA + " <-> " + x.nameB + "  (" + std::to_string(x.rows.size()) + ")###" + pairKey(x);
        ImGui::PushStyleColor(ImGuiCol_Text, protoColour(x.protocol));
        const bool open = ImGui::CollapsingHeader(head.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked()) selPair = pairKey(x);
        if (!open) continue;
        if (!ImGui::BeginTable(("##dmt" + pairKey(x)).c_str(), 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) continue;
        for (const auto& r : x.rows) {
            const dect2::MeshPacket& p = *r.p;
            const std::string key = std::to_string(p.protocol) + "|" + dmEndpoint(p, true) + "|" + std::to_string(p.timeSec);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable((clock(p.timeSec) + "##" + key).c_str(), selRow == key, ImGuiSelectableFlags_SpanAllColumns)) { selRow = selRow == key ? "" : key; selPair = pairKey(x); }
            if (selRow == key) chosen = &r;
            ImGui::TableNextColumn(); ImGui::Text("%s -> %s", r.from.c_str(), r.to.c_str());
            ImGui::TableNextColumn();
            if (p.hopStart >= 0 && p.hopLimit >= 0) ImGui::Text("%d hop", p.hopStart - p.hopLimit); else if (p.pathLen >= 0) ImGui::Text("%d hop", p.pathLen); else ImGui::TextDisabled("-");
            ImGui::TableNextColumn(); ImGui::TextDisabled("%.0f dB / %.1f", p.levelDb, p.snrDb);
            ImGui::TableNextColumn();
            const std::string st = dmStatus(t, r);
            ImGui::TextColored(p.decrypted ? pal::okGreen() : pal::warnAmber(), "%s", st.c_str());
            ImGui::TableNextColumn();
            if (!r.text.empty()) ImGui::TextUnformatted(r.text.c_str());
        }
        ImGui::EndTable();
    }
    if (th.empty()) ImGui::TextDisabled("%s", tr("no direct message heard yet"));
    ImGui::EndChild();
    if (chosen) {
        ImGui::BeginChild("##dmd", ImVec2(0, 0), ImGuiChildFlags_Borders);
        details(t, *chosen);
        ImGui::EndChild();
    }
}

void dmLines(const App& a, ImDrawList* dl) {
    const dect2::MeshTelemetry& t = a.rx.mesh;
    if (!live(a)) return;
    for (const auto& x : dmThreads(t, [&a](int pr) { return shows(a, pr); })) {
        const dect2::MeshNode* na = dmNode(t, x.protocol, x.a);
        const dect2::MeshNode* nb = dmNode(t, x.protocol, x.b);
        if (!na || !nb || !na->hasPosition || !nb->hasPosition) continue;
        const bool sel = pairKey(x) == selPair;
        const ImU32 col = (ImGui::ColorConvertFloat4ToU32(protoColour(x.protocol)) & 0x00FFFFFFu) | (sel ? 0xF2000000u : 0x73000000u);   // the protocol colour, bold when selected
        dl->AddLine(adsbmap::project(na->lat, na->lon), adsbmap::project(nb->lat, nb->lon), col, sel ? 3.f : 1.5f);
    }
}

}  // namespace meshui
