// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Reading trend per wireless M-Bus meter: the last readings of the volume or energy register (the same register the Mine view follows),
// kept per meter ID and drawn as a small plot in the meter's detail. The ring and the change logic are in dect2/wmbus/wmbus_trend.h.
// wmbusTrendTick runs every frame from smart5Tick, so the history does not depend on which screen is open.
#include "app.h"
#include "dect2/wmbus/wmbus_proto.h"
#include "dect2/wmbus/wmbus_tel.h"
#include "dect2/wmbus/wmbus_trend.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace {
std::map<std::string, dect2::WmbusTrend> gTrend;   // key: manufacturer + ID
std::map<std::string, int64_t> gFed;               // last frame time already taken per meter

std::string keyOf(const dect2::WmbusDevice& d) { return d.mfr + " " + d.id; }
// the register the Mine view follows: the current volume or energy, function 0, storage 0, tariff 0
const dect2::wmbus::Record* reg(const dect2::WmbusDevice& d) {
    for (const auto& r : d.records)
        if (r.numeric && r.func == 0 && r.storage == 0 && r.tariff == 0 && (r.quantity == "Volume" || r.quantity == "Energy")) return &r;
    return nullptr;
}
std::string unitOf(const dect2::wmbus::Record& r) { const size_t p = r.value.rfind(' '); return p == std::string::npos ? std::string() : r.value.substr(p + 1); }
}

void wmbusTrendTick(App& a) {
    if (a.rx.standard != 87) return;
    for (const auto& d : a.rx.wmbus.devices) {
        const auto* r = reg(d);
        if (!r) continue;
        const std::string k = keyOf(d);
        int64_t& fed = gFed[k];
        if (d.lastSeen <= fed) continue;   // this frame was taken already
        fed = d.lastSeen;
        gTrend[k].push(d.lastSeen, r->number, unitOf(*r));
    }
}

void wmbusTrendView(App& a, const std::string& meterKey) {
    const auto it = gTrend.find(meterKey);
    if (it == gTrend.end() || it->second.size() < 2) return;
    const dect2::WmbusTrend& w = it->second;
    double change = 0, rate = 0;
    if (!w.delta(change)) return;   // fewer than two readings since the register last stepped back
    const std::string unit = w.at(w.size() - 1).unit;
    char b[160];
    if (w.ratePerHour(rate)) snprintf(b, sizeof b, "%+.3f %s, %.3f %s/h", change, unit.c_str(), rate, unit.c_str());
    else snprintf(b, sizeof b, "%+.3f %s", change, unit.c_str());
    ImGui::TextDisabled("%s", tr("trend")); kvColumn(130 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(b); ImGui::PopFont();
    ImGui::SameLine(); ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The last readings of this meter's volume or energy register, oldest on the left. The change starts again when the register steps back."));

    const std::vector<float> v = w.values();
    const float vmin = *std::min_element(v.begin(), v.end()), vmax = *std::max_element(v.begin(), v.end());
    float lo = vmin, hi = vmax;
    if (hi - lo < 1e-3f) { lo -= 0.5f; hi += 0.5f; }
    ImGui::PushStyleColor(ImGuiCol_PlotLines, pal::accent());
    ImGui::PushStyleColor(ImGuiCol_FrameBg, pal::accent(0));   // no frame behind the plot
    ImGui::PlotLines("##wmtrend", v.data(), (int)v.size(), 0, nullptr, lo, hi, ImVec2(std::min(360 * gUi, ImGui::GetContentRegionAvail().x), 46 * gUi));
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%zu readings, %.3f to %.3f %s", v.size(), (double)vmin, (double)vmax, unit.c_str());
}
