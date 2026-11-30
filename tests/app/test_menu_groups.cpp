// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Receive / Decode / Analyse / Server / Advanced menus' table (app/ui/menu_groups.h): every item of the old flat menu appears exactly once, every submenu is a real
// group, the search matches, and the Mode menu's chunks cover a category exactly with no chunk over the limit.
#include "ui/menu_groups.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
using namespace menugroups;
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

// the items of the flat Tools menu before 4.0 (ui2_shell.cpp)
static const char* const kOld[] = {
    "Transcripts ...",
    "Passes",
    "Scheduler...",
    "Recordings...",
    "SatNOGS transmitters",
    "Direction finder",
    "Interference hunter",
    "Passive radar",
    "Images",
    "Data feeds...",
    "EchoLink...",
    "Wireshark...",
    "LAN swarm...",
    "Messages...",
    "Protocol lab...",
    "nRF24 / ESP32 radio...",
    "Signal Lab...",
    "Mode Builder...",
    "TX studio...",
    "Digital video generator...",
    "Integrations...",
    "Conversations...",
    "Watchlists...",
    "Automations...",
    "Plugins...",
    "Backup and restore...",
    "Memory...",
    "Datasets...",
    "Data packs...",
    "Frequencies...",
    "Show Frequencies as a tab",
    "Transmit...",
    "Map",
    "Voice scout",
    "Sweep scanner",
    "Search everything heard",
    "Insights",
    "My station",
    "Everything in view",
    "Multi-radio trunking",
    "Propagation...",
    "Antenna designer...",
    "Antenna rotator...",
    "Voice keys...",
    "Calibrate frequency..."
};

// 4.9: removed on purpose (the owner's declutter). Each is absent from the table and leaves a "Moved" stub for one release.
static const char* const kRemoved[] = {"Station health", "Reception doctor", "RF fingerprint", "Scanner (highly experimental)"};

int main() {
    int n = 0;
    const ToolItem* it = toolItems(n);
    std::map<std::string, int> seen;
    std::set<int> ids;
    std::map<int, int> perMenu;   // entries per menu (top-level rows plus every item of its submenus)
    std::map<int, int> perSub;
    std::map<int, int> topRows;   // rows shown directly in a menu: its top-level items plus its submenus
    for (int i = 0; i < n; i++) {
        seen[it[i].label]++;
        CHECK(ids.insert((int)it[i].id).second, "tool id %d used twice", (int)it[i].id);
        CHECK(it[i].sub >= kTopLevel && it[i].sub < kNumSubMenus, "%s: submenu %d out of range", it[i].label, it[i].sub);
        perMenu[(int)it[i].menu]++;
        if (it[i].sub == kTopLevel) topRows[(int)it[i].menu]++;
        else {
            perSub[it[i].sub]++;
            CHECK(subMenu(it[i].sub).menu == it[i].menu, "%s: submenu %s belongs to another menu", it[i].label, subMenu(it[i].sub).title);
        }
    }
    // every item of the old flat Tools menu is present exactly once in the new menus
    for (const char* l : kOld) CHECK(seen[l] == 1, "\"%s\" appears %d times in the table (want 1)", l, seen[l]);
    for (const char* l : kRemoved) CHECK(seen[l] == 0, "\"%s\" was removed in 4.9 but is still in the table", l);
    { int nm = 0; const MovedItem* mv = movedItems(nm);
      for (const char* l : kRemoved) { int c = 0; for (int i = 0; i < nm; i++) if (!strcmp(mv[i].was, l)) { c++; CHECK(!strncmp(mv[i].label, "Moved: use ", 11), "%s: stub text", l); } CHECK(c == 1, "\"%s\" has %d Moved stubs (want 1)", l, c); }
      for (int i = 0; i < nm; i++) CHECK(mv[i].sub >= 0 && mv[i].sub < kNumSubMenus && subMenu(mv[i].sub).menu == mv[i].menu, "stub %d: submenu does not belong to its menu", i); }
    { int more = -1; for (int s = 0; s < kNumSubMenus; s++) if (!strcmp(subMenu(s).title, "More tools")) more = s;
      CHECK(more >= 0, "More tools submenu missing");
      for (const char* l : {"Insights", "Signal Lab...", "Protocol lab...", "Passive radar", "Interference hunter", "nRF24 / ESP32 radio...", "Digital video generator...", "LAN swarm..."}) {
          bool in = false; for (int i = 0; i < n; i++) if (!strcmp(it[i].label, l) && it[i].sub == more) in = true;
          CHECK(in, "\"%s\" not under More tools", l); } }
    CHECK(seen["Plugin store..."] == 1, "Plugin store entry missing");
    CHECK(seen["Record on decode..."] == 1, "Record on decode entry missing");
    CHECK(seen["Shared channel list"] == 1, "Shared channel list entry missing");
    CHECK(seen["Signal check"] == 1, "Signal check entry missing (Analyse, top level)");
    CHECK(n == (int)(sizeof kOld / sizeof kOld[0]) + 4, "table has %d items, the old menu %d (without the 4 removed) + Plugin store + Record on decode + Shared channel list + Signal check", n, (int)(sizeof kOld / sizeof kOld[0]));
    CHECK(n == 49, "49 entries (52 minus the 4 removed, plus Signal check), got %d", n);
    // the Simple layout reaches items by id (toolById): the ones it uses must still exist
    for (Tool t : {Tool::Frequencies, Tool::Messages, Tool::Transcripts, Tool::Map, Tool::Heard, Tool::Recordings, Tool::Scheduler, Tool::Backup})
        CHECK(ids.count((int)t) == 1, "Simple layout tool id %d missing", (int)t);
    // entries per menu, and no menu over the limit
    const int want[kNumMenus] = {9, 15, 14, 4, 7};   // Receive, Decode, Analyse (+ Signal check), Server (the new feeds), Advanced (+ Calibrate frequency, moved from Analyse)
    for (int m = 0; m < kNumMenus; m++) {
        CHECK(perMenu[m] == want[m], "menu %s has %d entries, want %d", menuTitle((Menu)m), perMenu[m], want[m]);
        CHECK(perMenu[m] <= kMaxMenuEntries && kMaxMenuEntries == 16, "menu %s has %d entries: no menu over 16", menuTitle((Menu)m), perMenu[m]);
        CHECK(*menuTitle((Menu)m), "menu %d has no title", m);
        int subs = 0;
        for (int s = 0; s < kNumSubMenus; s++) if ((int)subMenu(s).menu == m) subs++;
        CHECK(topRows[m] + subs <= kMaxMenuEntries, "menu %s shows %d rows", menuTitle((Menu)m), topRows[m] + subs);
    }
    for (int s = 0; s < kNumSubMenus; s++) {
        CHECK(*subMenu(s).title, "submenu %d has no title", s);
        CHECK(perSub[s] >= 1 && perSub[s] <= 9, "submenu %d (%s) has %d items", s, subMenu(s).title, perSub[s]);   // Station checks is 1 since 4.9 (My station only; the rest moved out)
    }
    CHECK(perSub[0] == 3 && perSub[1] == 2 && perSub[2] == 3 && perSub[3] == 6 && perSub[4] == 1 && perSub[5] == 3 && perSub[6] == 4 && perSub[7] == 2 && perSub[8] == 8, "submenu item counts");
    CHECK(matchesQuery("Interference hunter", "HUNT") && matchesQuery("Map", "") && !matchesQuery("Map", "zzz"), "search");
    // Alt accelerators: one letter per top-level menu, no two the same, anything else opens nothing
    CHECK(menuForAccelerator('f') == TopMenu::File && menuForAccelerator('F') == TopMenu::File, "Alt+F opens File");
    CHECK(menuForAccelerator('o') == TopMenu::Mode && menuForAccelerator('m') == TopMenu::None && menuForAccelerator('e') == TopMenu::Memory && menuForAccelerator('h') == TopMenu::Help, "Alt letters");
    CHECK(menuForAccelerator('t') == TopMenu::Receive && menuForAccelerator('d') == TopMenu::Decode && menuForAccelerator('a') == TopMenu::Analyse && menuForAccelerator('n') == TopMenu::Advanced, "Alt letters of the new menus");
    { std::set<int> used; int cnt = 0;
      for (char c = 'a'; c <= 'z'; c++) { const TopMenu m = menuForAccelerator(c); if (m != TopMenu::None) { cnt++; used.insert((int)m); } }
      CHECK(cnt == 11 && (int)used.size() == 11, "eleven letters, eleven distinct menus (%d, %d)", cnt, (int)used.size()); }
    CHECK(menuForAccelerator('x') == TopMenu::None && menuForAccelerator('1') == TopMenu::None, "unknown letter");
    CHECK((int)TopMenu::Memory == 5 && (int)TopMenu::Server == 6, "menuAccelOpen(5/6) in memory_ui.cpp and map_send.cpp");
    // chunks: any size from 1 to 400 is covered once, in order, within the limit
    for (int sz = 1; sz <= 400; sz++) {
        int next = 0;
        const int c = chunkCount(sz);
        for (int i = 0; i < c; i++) {
            int b, e; chunkRange(sz, i, b, e);
            CHECK(b == next && e > b && e - b <= kMaxPerSubmenu, "size %d chunk %d: [%d,%d)", sz, i, b, e);
            next = e;
        }
        CHECK(next == sz, "size %d: chunks end at %d", sz, next);
        CHECK(sz > kMaxPerSubmenu || c == 1, "size %d split without need", sz);
    }
    if (failures) { std::printf("%d failures\n", failures); return 1; }
    std::printf("menu groups OK: %d tools\n", n);
    return 0;
}
