// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mode visibility rules: parse/join, hidden groups and modes, active mode, favourites, search, tree ticks, presets.
#include "../../app/ui/mode_visibility.h"
#include <cstdio>
static int fails = 0;
static void check(bool ok, const char* w) { if (!ok) { printf("FAIL: %s\n", w); fails++; } }
using namespace modevis;
int main() {
    check(parseList("a|b||c").size() == 3 && parseList("").empty(), "parse");
    check(joinList(parseList("b|a")) == "a|b", "join sorted");
    Rules r;
    check(!hidden(r, "G", "M", false), "default shows all");
    r.hiddenModes.insert("M");
    check(hidden(r, "G", "M", false) && !hidden(r, "G", "N", false), "single mode");
    check(!hidden(r, "G", "M", true), "active never hidden");
    check(listed(r, "G", "M", false, true) && !listed(r, "G", "M", false, false), "search lists hidden");
    Rules f;
    f.favsOnly = true; f.favs.insert("A");
    check(!hidden(f, "G", "A", false) && hidden(f, "G", "B", false) && !hidden(f, "G", "B", true), "favourites only");
    f.favsOnly = false;
    check(!hidden(f, "G", "B", false), "favourites off");

    const std::vector<std::string> mods = {"x", "y", "z"};
    Rules t;
    setGroupShown(t, "G", mods, false);
    check(groupState(t, "G", mods) == GroupState::Hidden && hidden(t, "G", "x", false), "group hidden");
    setModeShown(t, "G", "y", mods, true);
    check(!hidden(t, "G", "y", false) && hidden(t, "G", "x", false) && hidden(t, "G", "z", false), "tick one in hidden group");
    check(groupState(t, "G", mods) == GroupState::Mixed, "mixed");
    setGroupShown(t, "G", mods, true);
    check(groupState(t, "G", mods) == GroupState::Shown && isDefault(t), "group back");
    setModeShown(t, "G", "x", mods, false);
    check(groupState(t, "G", mods) == GroupState::Mixed && hidden(t, "G", "x", false), "untick one");
    hideAll(t, {"G", "H"});
    check(hidden(t, "H", "q", false) && t.hiddenModes.empty(), "hide all");
    showAll(t);
    check(isDefault(t), "show all");
    t.favs.insert("k"); t.favsOnly = true;
    reset(t);
    check(isDefault(t) && t.favs.empty(), "reset");

    const std::vector<std::string> gr = {"TV", "BROADCAST RADIO", "AVIATION", "MARITIME", "SATELLITE & NAVIGATION", "AMATEUR - DIGITAL", "AMATEUR - VOICE & PACKET", "GENERAL & TOOLS", "PLUGINS", "NEW THING"};
    auto h = presetHiddenGroups("Ham", gr);
    check(!h.count("AMATEUR - DIGITAL") && !h.count("AMATEUR - VOICE & PACKET") && !h.count("GENERAL & TOOLS") && !h.count("PLUGINS") && h.count("TV") && h.count("AVIATION") && h.count("NEW THING"), "ham");
    h = presetHiddenGroups("Aviation", gr);
    check(!h.count("AVIATION") && h.count("MARITIME") && !h.count("PLUGINS"), "aviation");
    h = presetHiddenGroups("Marine", gr);
    check(!h.count("MARITIME") && !h.count("SATELLITE & NAVIGATION") && h.count("TV"), "marine");
    h = presetHiddenGroups("Broadcast", gr);
    check(!h.count("TV") && !h.count("BROADCAST RADIO") && h.count("MARITIME"), "broadcast");
    {   // the 4.6 group names: the presets still keep and hide the right ones
        const std::vector<std::string> g6 = {"TV", "AIRCRAFT DATALINKS", "NAVAIDS & RADAR", "DRONES & LIGHT AVIATION", "RESCUE & TRACKING", "NAVIGATION", "CUBESATS & SMALL SATS", "WEATHER SATS - LOW RATE", "AMATEUR - WEAK SIGNAL",
                                             "AMATEUR - TEXT MODES", "HF DATA", "METERS", "RECEIVERS & ANALYSERS", "INTERFERENCE HUNTING", "PLUGINS"};
        auto a6 = presetHiddenGroups("Aviation", g6);
        check(!a6.count("AIRCRAFT DATALINKS") && !a6.count("NAVAIDS & RADAR") && !a6.count("DRONES & LIGHT AVIATION") && !a6.count("RECEIVERS & ANALYSERS") && !a6.count("METERS") && a6.count("HF DATA") && a6.count("TV"), "aviation, 4.6 names");
        auto m6 = presetHiddenGroups("Marine", g6);
        check(!m6.count("NAVIGATION") && !m6.count("CUBESATS & SMALL SATS") && !m6.count("WEATHER SATS - LOW RATE") && !m6.count("INTERFERENCE HUNTING") && m6.count("TV") && m6.count("AMATEUR - WEAK SIGNAL"), "marine, 4.6 names");
        auto h6 = presetHiddenGroups("Ham", g6);
        check(!h6.count("AMATEUR - WEAK SIGNAL") && !h6.count("AMATEUR - TEXT MODES") && !h6.count("METERS") && h6.count("HF DATA") && h6.count("NAVIGATION"), "ham, 4.6 names");
        Rules old; check(fromText("hiddenModes=\nhiddenGroups=HF UTILITY|TV\nfavs=\nfavsOnly=0\n", old) && old.hiddenGroups.count("HF DATA") && old.hiddenGroups.count("HF MONITORING") && old.hiddenGroups.count("TV") && !old.hiddenGroups.count("HF UTILITY"), "a saved file with 4.5 group names is moved");
    }
    check(presetHiddenGroups("Everything", gr).empty() && presetHiddenGroups("nope", gr).empty(), "everything");
    Rules p; p.favs.insert("F"); p.favsOnly = true; p.hiddenModes.insert("m");
    applyPreset(p, "Marine", gr);
    check(p.hiddenModes.empty() && p.favs.count("F") && p.favsOnly, "preset keeps favourites");
    check(containsNoCase("Aviation", "avi") && containsNoCase("x", ""), "search");
    {   // the saved copy: text round trip, the file on disk (a fresh "start" reads it back), the replace-refused path, a file that is not ours
        Rules a;
        a.hiddenModes = {"DVB-T2", "ADS-B", "FM (stereo)"}; a.hiddenGroups = {"AMATEUR - WEAK SIGNAL", "PLUGINS"}; a.favs = {"DAB+"}; a.favsOnly = true;
        Rules b;
        check(fromText(toText(a), b) && b.hiddenModes == a.hiddenModes && b.hiddenGroups == a.hiddenGroups && b.favs == a.favs && b.favsOnly, "text round trip");
        check(fromText(toText(Rules()), b) && isDefault(b), "default round trip");
        check(!fromText("hello\n", b) && !fromText("hiddenModes=a\n", b), "not ours / cut short");
        check(fromText("hiddenModes=x\r\nhiddenGroups=\r\nfavs=\r\nfavsOnly=0\r\n", b) && b.hiddenModes.count("x") == 1, "CRLF file (edited in Notepad)");
        namespace fs = std::filesystem;
        const std::string dir = (fs::temp_directory_path() / "onair_modevis_test").string(), path = dir + "/sub/modes-shown.txt";
        fs::remove_all(fs::path(dir));
        Rules c;
        check(!readFile(path, c), "no file yet");
        check(writeFile(path, a), "write creates the folder");
        check(readFile(path, c) && c.hiddenModes == a.hiddenModes && c.favsOnly, "read back after a restart");
        a.hiddenModes.erase("ADS-B"); a.favsOnly = false;
        check(writeFile(path, a) && readFile(path, c) && !c.hiddenModes.count("ADS-B") && !c.favsOnly, "a later change replaces the earlier");
        // a directory where the temp file goes: the temp write fails, nothing is claimed saved
        fs::create_directories(fs::path(dir + "/blocked/modes-shown.txt.tmp"));
        check(!writeFile(dir + "/blocked/modes-shown.txt", a), "unwritable target reports false");
        // the destination cannot be renamed over (a directory): the in-place write fails too and reports it
        fs::create_directories(fs::path(dir + "/dest/modes-shown.txt"));
        check(!writeFile(dir + "/dest/modes-shown.txt", a), "refused replace and in-place both fail: false");
        fs::remove_all(fs::path(dir));
    }
    {   // favourites starred in the picker (settings strings only) must reach modes-shown.txt, which wins at start; names hold " / "
        namespace fs = std::filesystem;
        const std::string dir = (fs::temp_directory_path() / "modevis_favs_test").string();
        fs::remove_all(fs::path(dir));
        Rules old; old.favs.insert("General receiver");
        check(writeFile(dir + "/modes-shown.txt", old), "favs: old file written");
        const std::string favs = joinList(parseList("DAB / DAB+|FM|General receiver"));
        check(syncFile(dir + "/modes-shown.txt", "", "", favs, false), "favs: sync");
        Rules back;
        check(readFile(dir + "/modes-shown.txt", back) && back.favs.size() == 3 && back.favs.count("DAB / DAB+") && back.favs.count("FM") && back.favs.count("General receiver"), "favs: all restored after a restart");
        fs::remove_all(fs::path(dir));
    }
    {   // upgrade: an old modes-shown.txt with only "General receiver" and settings.conf with all three: none lost at start
        Rules file; file.favs.insert("General receiver");
        check(mergeFavs(file, "DAB / DAB+|FM|General receiver") && file.favs.size() == 3 && file.favs.count("DAB / DAB+") && file.favs.count("FM"), "favs: settings.conf favourites kept on upgrade");
        check(!mergeFavs(file, "FM"), "favs: nothing new, no write");
    }
    if (!fails) printf("ok\n");
    return fails;
}
