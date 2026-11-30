// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sweep scanner: activity map per cell and hour (saved, merged over days), new-signal alert against it, classification of the persistent signals. docs/WIRING-4.0.md
#include "d40_ui.h"
#include "../ui/typography.h"
#include "dect2/d40/scan_d40.h"
#include "dect2/sweep/sweep.h"
#include "dect2/sweep/survey.h"
#include "dect2/occheat/occheat.h"
#include "../occheat/occheat_ui.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>

namespace d4 = dect2::d40;

namespace {
std::mutex mu;
d4::ActivityMap map;
d4::NewSignalWatch watch;
// busy share per 25 kHz channel (rows, 0 to 1 GHz) and hour of the day (columns); saved next to the activity map
constexpr int kRows = 40000, kCols = 24;
constexpr double kCellHz = 25e3;
dect2::occheat::Heat heat(kRows, kCols);
std::deque<std::string> alerts;
bool loaded = false, on = true, byHour = false;
int sweepsSession = 0;
double lastSave = 0;

std::string path() { return plat::dataDir() + "/sweep_activity.txt"; }
std::string heatPath() { return plat::dataDir() + "/sweep_occheat.txt"; }
void load() {
    if (loaded) return;
    loaded = true;
    on = plat::prefs().getB("d40ScanMap", true);
    byHour = plat::prefs().getB("d40ScanByHour", false);
    std::ifstream f(path());
    if (f) { std::stringstream b; b << f.rdbuf(); map.load(b.str()); }
    std::ifstream h(heatPath());
    if (h) { std::stringstream b; b << h.rdbuf(); heat.load(b.str()); }
}
void save() {
    std::ofstream f(path(), std::ios::trunc); if (f) f << map.save();
    std::ofstream h(heatPath(), std::ios::trunc); if (h) h << heat.save();
}
}  // namespace

// called by the sweep thread after every sweep
void d40ScanFeed(const dect2::sweep::Sweep& s) {
    std::lock_guard<std::mutex> l(mu);
    load();
    if (!on || s.bins() == 0) return;
    std::vector<double> hits;
    for (const auto& d : s.signals) hits.push_back(d.freqHz);
    const std::time_t t = (std::time_t)s.timeSec;
    const int hour = std::localtime(&t)->tm_hour;
    const double hi = s.freqOf(s.bins() - 1);
    for (const auto& al : watch.check(map, hour, hits)) {   // before the sweep joins the baseline
        alerts.push_front(al.text);
        if (alerts.size() > 20) alerts.pop_back();
    }
    map.addSweep(hour, s.startHz, hi, hits);
    {   // one sample per channel swept: busy when a hit centre falls in it
        std::set<long> busyCells;
        for (double h : hits) busyCells.insert((long)std::floor(h / kCellHz));
        const long c0 = std::max(0L, (long)std::floor(s.startHz / kCellHz)), c1 = std::min((long)kRows - 1, (long)std::floor(hi / kCellHz));
        for (long c = c0; c <= c1; c++) heat.add((int)c, hour, busyCells.count(c) > 0);
    }
    sweepsSession++;
    if (s.timeSec - lastSave > 60) { lastSave = s.timeSec; save(); }
}

void d40ScanCard(const std::vector<dect2::sweep::PersistentSignal>& persist) {
    std::lock_guard<std::mutex> l(mu);
    load();
    if (!typo::collapsingHeader(trw("Activity map and signal names"), 0)) return;
    if (ImGui::Checkbox(tr("Keep an activity map"), &on)) plat::prefs().setB("d40ScanMap", on);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Counts, per 25 kHz cell and hour of the day, how often a signal was there. Saved between runs and merged over days. A signal in a cell that was almost always quiet at this hour raises an alert."));
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Save now"))) save();
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Forget the map"))) { map = d4::ActivityMap(); heat = dect2::occheat::Heat(kRows, kCols); alerts.clear(); save(); }
    ImGui::TextDisabled("%d %s", sweepsSession, tr("sweeps added this session; alerts need 20 sweeps at the same hour"));
    for (const auto& t : alerts) ImGui::TextColored(pal::warnAmber(), "%s", t.c_str());
    if (ImGui::Checkbox(tr("Activity by hour"), &byHour)) plat::prefs().setB("d40ScanByHour", byHour);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Rows are 25 kHz channels, columns the hours of the day. Brighter means busier."));
    if (byHour) {
        const auto rows = heat.rowsWithData();
        const size_t shown = std::min<size_t>(rows.size(), 40);
        if (shown == 0) ImGui::TextDisabled("%s", tr("no data yet"));
        else {
            const auto view = heat.slice(std::vector<int>(rows.begin(), rows.begin() + shown));
            const float g = gUi;
            const ImVec2 cell(10.0f * g, 8.0f * g);
            occheat_ui::drawGrid(view, ImGui::GetCursorScreenPos(), cell, g);
            ImGui::Dummy(ImVec2(view.cols() * (cell.x + g), view.rows() * (cell.y + g)));
            if (rows.size() > shown) ImGui::TextDisabled("%zu %s", rows.size(), tr("channels with data, first 40 shown"));
        }
    }
    if (!persist.empty() && ImGui::BeginTable("##d40cls", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY, ImVec2(0, 130 * gUi))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("MHz")); ImGui::TableSetupColumn(tr("Looks like")); ImGui::TableSetupColumn(tr("Sure")); ImGui::TableSetupColumn(tr("Busy hours"));
        ImGui::TableHeadersRow();
        for (const auto& p : persist) {
            d4::HitFeatures f; f.centreHz = p.freqHz; f.bwHz = p.bwHz; f.duty = p.occupancy; f.peakToMeanDb = p.maxDb - p.meanDb; f.levelStdDb = (p.maxDb - p.meanDb) / 2;
            const auto c = d4::classifyHit(f);
            const auto bh = map.busyHours(p.freqHz);
            std::string hrs;
            for (size_t i = 0; i < bh.size() && i < 8; i++) { char b[8]; snprintf(b, sizeof b, "%s%d", i ? "," : "", bh[i]); hrs += b; }
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%.4f", p.freqHz / 1e6);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(c[0].what.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", c[0].why.c_str());
            ImGui::TableNextColumn(); ImGui::Text("%.0f %%", c[0].confidence * 100);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(hrs.c_str());
        }
        ImGui::EndTable();
    }
}
