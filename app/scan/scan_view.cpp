// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "scan_view.h"
#include "../app.h"
#include "log_tab.h"
#include "alerts_ui.h"
#include "fast_scan_ui.h"
#include <cstdlib>

bool& scanViewFlag() {
    static bool v = getenv("DECT2_SCANVIEW") != nullptr;
    return v;
}

void huntTab(App& a);   // hunt_tab.cpp
void channelsTab(App& a);   // channels_tab.cpp
void radiosTab(App& a);   // radios_tab.cpp
void listsTab(App& a);   // lists_tab.cpp

namespace {
void tabSweep(App& a) { fastscanui::controls(a); fastscanui::body(a); }   // the plain sweep: spectrum, waterfall and every signal, never stops
void tabHunt(App& a) { huntTab(a); }
void tabChannels(App& a) { channelsTab(a); }
void tabRadios(App& a) { radiosTab(a); }
void tabLists(App& a) { listsTab(a); }
void tabLog(App& a) { logTab(a); }
void tabLearn(App& a) { alertsSection(a); }
}  // namespace

void scanPanel(App& a) {
    if (!ImGui::BeginTabBar("##scantabs")) return;
    struct Tab { const char* name; void (*fn)(App&); };
    const Tab tabs[] = {{tr("Sweep"), tabSweep}, {tr("Hunt"), tabHunt}, {tr("Channels"), tabChannels}, {tr("Radios"), tabRadios},
                        {tr("Lists"), tabLists}, {tr("Log"), tabLog}, {tr("Learn"), tabLearn}};
    for (const Tab& t : tabs)
        if (ImGui::BeginTabItem(t.name)) { t.fn(a); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
}
