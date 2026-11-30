// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The drop-down menus' grouping data, in one place and without ImGui: the Receive, Decode, Analyse, Server and Advanced menus (which item sits in which menu and submenu) and the Mode menu's
// split of a big category into second-level chunks. app/ui/ui2_shell.cpp draws the menus from it; tests/app/test_menu_groups.cpp checks that
// every item still appears exactly once. Docs: docs/MENUS-4.0.md, docs/MENUS-4.9.md.
#pragma once
#include <cctype>
#include <cstring>
#include <string>

#ifndef N_
#define N_(s) s
#endif

namespace menugroups {

// ---- the Receive, Decode, Analyse, Server (feeds) and Advanced menus (4.9: they replaced the 52-entry Tools menu) ----
enum class Tool {
    Transcripts, Passes, Scheduler, Recordings, SatNogs, Df, Rfi, PassiveRadar, Images, Feeds, EchoLink, Wireshark, Swarm, Messages,
    ProtoLab, Esp32, SignalLab, ModeBuilder, TxStudio, VideoGen, Integrations, Conversations, Watchlists, Automations, Plugins, Backup,
    Memory, Datasets, Packs, Frequencies, FreqTab, Transmit, Map, Sweep, Heard, Insights, MyStation,
    WideAll, Trunking, VoiceScout, Propagation, AntDesigner, Rotator, VoiceKeys, Calibrate,
    PluginStore,   // new in 4.0: opens the plugin window on its Store tab
    RecordOnDecode,   // new in 4.8: opens the Record on decode window (rules and triggered recordings)
    SharedChannels,   // the crowd-sourced OnAir channel list (was a loose entry of the Tools menu)
    SignalCheck,      // 4.9: the Check signal card (the same card as the action row button)
};
enum class Menu { Receive, Decode, Analyse, Server, Advanced };
constexpr int kNumMenus = 5;
constexpr int kMaxMenuEntries = 16;   // no menu lists more than this many entries (the test checks it)
inline const char* menuTitle(Menu m) {
    switch (m) {
        case Menu::Receive: return N_("Receive");   case Menu::Decode: return N_("Decode");   case Menu::Analyse: return N_("Analyse");
        case Menu::Server: return N_("Server");     case Menu::Advanced: return N_("Advanced");
    }
    return "";
}
constexpr int kTopLevel = -1;   // shown directly in its menu, above the submenus
struct SubMenu { Menu menu; const char* title; };
constexpr int kNumSubMenus = 8;
inline const SubMenu& subMenu(int s) {
    static const SubMenu t[kNumSubMenus] = {
        {Menu::Receive, N_("Scan and hunt")}, {Menu::Receive, N_("Satellites")},
        {Menu::Decode, N_("Find and watch")}, {Menu::Decode, N_("Record and replay")},
        {Menu::Analyse, N_("Plan")},
        {Menu::Server, N_("Feeds and network")},
        {Menu::Advanced, N_("Transmit and generate")},
        {Menu::Analyse, N_("More tools")}};   // 4.9: the specialist tools; Insights, Signal Lab, Protocol lab, Passive radar, Interference hunter, nRF24/ESP32, video generator, LAN swarm
    return t[s >= 0 && s < kNumSubMenus ? s : 0];
}
struct ToolItem { Tool id; const char* label; Menu menu; int sub; };
// the label is the English text the item has always had (tr() runs when it is drawn); within a menu or submenu, the order shown
inline const ToolItem* toolItems(int& n) {
    using M = Menu;
    static const ToolItem items[] = {
        // Receive
        {Tool::Frequencies, N_("Frequencies..."), M::Receive, kTopLevel}, {Tool::FreqTab, N_("Show Frequencies as a tab"), M::Receive, kTopLevel},
        {Tool::SharedChannels, N_("Shared channel list"), M::Receive, kTopLevel}, {Tool::Memory, N_("Memory..."), M::Receive, kTopLevel},
        {Tool::VoiceScout, N_("Voice scout"), M::Receive, 0}, {Tool::Sweep, N_("Sweep scanner"), M::Receive, 0},
        {Tool::Trunking, N_("Multi-radio trunking"), M::Receive, 0},
        {Tool::Passes, N_("Passes"), M::Receive, 1}, {Tool::SatNogs, N_("SatNOGS transmitters"), M::Receive, 1},
        // Decode
        {Tool::Map, N_("Map"), M::Decode, kTopLevel}, {Tool::Messages, N_("Messages..."), M::Decode, kTopLevel},
        {Tool::Transcripts, N_("Transcripts ..."), M::Decode, kTopLevel}, {Tool::Conversations, N_("Conversations..."), M::Decode, kTopLevel},
        {Tool::Images, N_("Images"), M::Decode, kTopLevel}, {Tool::VoiceKeys, N_("Voice keys..."), M::Decode, kTopLevel},
        {Tool::Heard, N_("Search everything heard"), M::Decode, 2}, {Tool::WideAll, N_("Everything in view"), M::Decode, 2},
        {Tool::Watchlists, N_("Watchlists..."), M::Decode, 2},
        {Tool::Recordings, N_("Recordings..."), M::Decode, 3}, {Tool::Scheduler, N_("Scheduler..."), M::Decode, 3},
        {Tool::RecordOnDecode, N_("Record on decode..."), M::Decode, 3}, {Tool::Datasets, N_("Datasets..."), M::Decode, 3},
        {Tool::Packs, N_("Data packs..."), M::Decode, 3}, {Tool::Backup, N_("Backup and restore..."), M::Decode, 3},
        // Analyse
        {Tool::SignalCheck, N_("Signal check"), M::Analyse, kTopLevel},
        {Tool::Df, N_("Direction finder"), M::Analyse, kTopLevel},
        {Tool::Calibrate, N_("Calibrate frequency..."), M::Advanced, kTopLevel}, {Tool::MyStation, N_("My station"), M::Analyse, kTopLevel},
        {Tool::Propagation, N_("Propagation..."), M::Analyse, 4}, {Tool::AntDesigner, N_("Antenna designer..."), M::Analyse, 4},
        {Tool::Rotator, N_("Antenna rotator..."), M::Analyse, 4},
        {Tool::Insights, N_("Insights"), M::Analyse, 7}, {Tool::SignalLab, N_("Signal Lab..."), M::Analyse, 7},
        {Tool::ProtoLab, N_("Protocol lab..."), M::Analyse, 7}, {Tool::PassiveRadar, N_("Passive radar"), M::Analyse, 7},
        {Tool::Rfi, N_("Interference hunter"), M::Analyse, 7}, {Tool::Esp32, N_("nRF24 / ESP32 radio..."), M::Analyse, 7},
        {Tool::VideoGen, N_("Digital video generator..."), M::Analyse, 7}, {Tool::Swarm, N_("LAN swarm..."), M::Analyse, 7},
        // Server (appended to the existing Server menu, in one submenu)
        {Tool::Feeds, N_("Data feeds..."), M::Server, 5}, {Tool::EchoLink, N_("EchoLink..."), M::Server, 5}, {Tool::Wireshark, N_("Wireshark..."), M::Server, 5},
        {Tool::Integrations, N_("Integrations..."), M::Server, 5},
        // Advanced
        {Tool::PluginStore, N_("Plugin store..."), M::Advanced, kTopLevel}, {Tool::Plugins, N_("Plugins..."), M::Advanced, kTopLevel},
        {Tool::Automations, N_("Automations..."), M::Advanced, kTopLevel}, {Tool::ModeBuilder, N_("Mode Builder..."), M::Advanced, kTopLevel},
        {Tool::Transmit, N_("Transmit..."), M::Advanced, 6}, {Tool::TxStudio, N_("TX studio..."), M::Advanced, 6},
    };
    n = (int)(sizeof items / sizeof items[0]);
    return items;
}
// 4.9: items taken out of the menus. Each leaves one stub in its submenu for one release (rules: a moved feature is never silent). Several removed items share a stub.
struct MovedItem { const char* was; const char* label; Menu menu; int sub; };
inline const MovedItem* movedItems(int& n) {
    static const MovedItem items[] = {
        {"RF fingerprint", N_("Moved: use Signal check"), Menu::Analyse, kTopLevel},
        {"Station health", N_("Moved: use Signal check"), Menu::Analyse, kTopLevel},
        {"Reception doctor", N_("Moved: use Signal check"), Menu::Analyse, kTopLevel},
        {"Scanner (highly experimental)", N_("Moved: use the Sweep scanner"), Menu::Receive, 0},
        {"Calibrate frequency...", N_("Moved: use Advanced > Calibrate frequency"), Menu::Analyse, kTopLevel},
    };
    n = (int)(sizeof items / sizeof items[0]);
    return items;
}
// case-insensitive substring test for the menu's search entry (an empty query matches everything)
inline bool matchesQuery(const char* label, const char* q) {
    if (!q || !*q) return true;
    const std::string a = label, b = q;
    auto low = [](std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; };
    return low(a).find(low(b)) != std::string::npos;
}

// ---- Alt accelerators of the menu bar (#596): Alt+F opens File, so Alt+F then X-style navigation works as on any Windows program ----
// the numbers 5 (Memory) and 6 (Server) are passed to menuAccelOpen() by memory_ui.cpp and map_send.cpp: keep them
enum class TopMenu { None, File, Mode, View, Receive, Memory, Server, Settings, Help, Decode, Analyse, Advanced };
// the menu an Alt+letter opens (the letter in lower or upper case), or None. One letter per top-level menu, the first letter of its English name
// except Mode (O: Alt+M is the audio mute, audio_control_ui.cpp), Memory (E: the Simple layout's own menu; in the normal layout it opens Receive, where Memory
// now sits), Server (R) and Advanced (N: no Alt+N anywhere in input_map.h); Settings is a plain item, so its letter opens the Settings window.
inline TopMenu menuForAccelerator(char c) {
    switch (std::tolower((unsigned char)c)) {
        case 'f': return TopMenu::File;   case 'o': return TopMenu::Mode;   case 'v': return TopMenu::View;
        case 't': return TopMenu::Receive; case 'e': return TopMenu::Memory; case 'r': return TopMenu::Server;
        case 'd': return TopMenu::Decode;  case 'a': return TopMenu::Analyse; case 'n': return TopMenu::Advanced;
        case 's': return TopMenu::Settings; case 'h': return TopMenu::Help;
        default:  return TopMenu::None;
    }
}

// ---- Mode menu: a category with more than kMaxPerSubmenu modes gets a second level of consecutive chunks (table order) ----
constexpr int kMaxPerSubmenu = 25;
inline int chunkCount(int n) { return n <= kMaxPerSubmenu ? 1 : (n + kMaxPerSubmenu - 1) / kMaxPerSubmenu; }
// chunk i of n rows: [begin, end), sizes differ by at most one
inline void chunkRange(int n, int i, int& b, int& e) {
    const int c = chunkCount(n);
    b = (int)((long long)n * i / c); e = (int)((long long)n * (i + 1) / c);
}

}  // namespace menugroups
