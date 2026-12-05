// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What Settings does outside its own window (4.0, docs/SETTINGS-4.0.md): the start-up frequency and mode, starting the receiver at launch,
// the crash-restore choice, Confirm before quitting, the IQ recording's split size and free-space guard, and the Record IQ key.
// Every value is read from the preferences keys of the Settings rows (settings_table.h), so nothing here has a switch of its own.
#include "a11y_options.h"
#include "../app.h"
#include "../i18n/i18n.h"
#include "../platform/platform.h"
#include "../state/recdir.h"
#include "../state/workspace.h"
#include "../panels/automation_internal.h"
#include "dect2/source/iq_record.h"
#include "scale.h"
#include "a11y_speech.h"
#include "a11y_tree.h"
#include "dect2/a11y/screen_reader.h"
#include "kit/kit.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {
bool gPendingMode = false, gPendingStart = false, gPendingOpen = false, gExitAsk = false, gExitOk = false, gRestoreDone = false;
double gLastRecCheck = 0;

// the IQ file of the radio, as the Record IQ button names it (diag_ui.cpp)
bool startIq(App& a, std::string& err) {
    const dect2::FileFormat f = (dect2::FileFormat)recFileFormatOf(a.recFormat);
    const std::string name = a.engine.recordingName(f);
    const std::string path = recordingsDir() + "/" + (a.recFormat == 2 ? dect2::blueRecordingName(name) : name);
    if (!a.engine.startRecording(path, f, err)) return false;
    a.recDonePath.clear();
    return true;
}

std::string folderOf(const std::string& path) {
    const size_t s = path.find_last_of("/\\");
    return s == std::string::npos ? std::string(".") : path.substr(0, s);
}

bool busy(App& a) { return a.engine.running() || a.engine.recordingStats().active || a.engine.player().recording().active; }

// Confirm before quitting: the window's close (button, Alt+F4, the menu) is held back and asked about
void exitGuard(App& a) {
    const int when = (int)plat::prefs().getI("confirmExit", 0);
    if (gWindow && glfwWindowShouldClose(gWindow) && !gExitOk && (when == 2 || (when == 1 && busy(a)))) {
        glfwSetWindowShouldClose(gWindow, GLFW_FALSE);
        gExitAsk = true;
    }
    const char* id = trw("Quit OnAir SDR?##exitask");
    if (gExitAsk) { ImGui::OpenPopup(id); gExitAsk = false; }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (a.engine.recordingStats().active || a.engine.player().recording().active) ImGui::TextUnformatted(tr("A recording is running: it ends when OnAir SDR quits."));
        else if (a.engine.running()) ImGui::TextUnformatted(tr("The receiver is running."));
        ImGui::TextUnformatted(tr("Quit OnAir SDR?"));
        ImGui::TextDisabled("%s", tr("Settings > General > Confirm before quitting"));
        if (ImGui::Button(tr("Quit"), ImVec2(110 * gUi, 0))) { gExitOk = true; ImGui::CloseCurrentPopup(); if (gWindow) glfwSetWindowShouldClose(gWindow, GLFW_TRUE); }
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"), ImVec2(110 * gUi, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// the IQ recording's split size and the free-space guard, every 2 s
void recordingGuard(App& a) {
    const double now = ImGui::GetTime();
    if (now - gLastRecCheck < 2.0) return;
    gLastRecCheck = now;
    const dect2::RecordingStats st = a.engine.recordingStats();
    if (!st.active) return;
    const long guardMb = plat::prefs().getI("recMinFreeMb", 200), splitMb = plat::prefs().getI("recSplitMb", 0);
    if (guardMb > 0) {
        const unsigned long long fb = recdir::freeBytes(folderOf(st.path));
        if (fb != UINT64_MAX && fb < (unsigned long long)guardMb * 1024ull * 1024ull) {
            a.engine.stopRecording();
            const std::string msg = std::string(tr("IQ recording stopped: the disk is almost full")) + " (" + folderOf(st.path) + ")";
            a.engine.log(msg);
            automationapp::alertNow(a, "OnAir SDR", msg, false);
            return;
        }
    }
    if (splitMb > 0 && st.bytes >= (uint64_t)splitMb * 1024ull * 1024ull) {
        a.engine.stopRecording();
        std::string err;
        if (!startIq(a, err)) a.engine.log("recording: the next part could not start: " + err);
        else a.engine.log("recording: next part " + a.engine.recordingStats().path);
    }
}
}  // namespace

int sessionRestoreChoice() { return (int)std::max(0L, std::min(2L, plat::prefs().getI("sessionRestore", 0))); }

void settingsStartup(App& a, bool plainStart) {
    dect2::setRecordingNamePattern(plat::prefs().getS("recNamePattern", ""));
    if (!plainStart) return;   // a start with flags (--device, a file, a test run) keeps what the flags say
    if (plat::prefs().getI("startFreqMode", 0) == 1) {
        const double f = plat::prefs().getD("startFreqMhz", 100);
        if (f > 0) { a.freqMhz = f; a.tune.centerHz = f * 1e6; }
    }
    gPendingMode = plat::prefs().getI("startFamily", -1) >= 0;
    gPendingStart = plat::prefs().getB("autoStartRx", false);
    gPendingOpen = true;   // 4.9: Settings > General > Open in, applied at the first frame (startOpenFrame)
}

// Screen reader support (#667): the keyboard-focused item, the mode and the frequency are spoken through the system voice. The ImGui hook fills gFocus
// while the focused item is drawn; the frame function speaks it when the focus moved.
namespace {
struct A11yFocus { ImGuiID id = 0; std::string label; int flags = 0; };
A11yFocus gFocus, gSpokenFocus;
void a11yHook(ImGuiID id, const char* label, int flags) { gFocus.id = id; gFocus.label = label ? label : ""; gFocus.flags = flags; }
a11y::RateLimit gA11yRate;
int gA11yFamily = -1;
double gA11yFreq = -1, gA11yFreqChangedAt = 0, gA11yFreqSpoken = -1;
}

static void screenReaderFrame(App& a) {
    // 4.9 (#667): until the user sets the switch, a running screen reader turns it on (and the switch then shows it on)
    static const bool sysOn = a11y::systemScreenReaderRunning();
    const bool userSet = plat::prefs().has("screenReader");
    if (!userSet && sysOn) plat::prefs().setB("screenReader", true);
    const bool on = dect2::screen_reader::screenReaderOn(userSet, plat::prefs().getB("screenReader", false), sysOn);
    ImGuiA11yHook = on ? a11yHook : nullptr;
    // keyboard navigation (Tab, arrows, Space, Enter) and a visible focus ring only while the screen reader support is on, or a screen reader reads the tree (a11y_tree.h)
    ImGuiIO& io = ImGui::GetIO();
    const bool nav = a11y::keyboardNav((int)plat::prefs().getI("a11yKeyboard", 0), on || a11y::treeActive());   // Settings > Accessibility > Keyboard control
    if (nav) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; else io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigNavCursorVisibleAlways = nav;
    ImGuiNavCursorThickness = a11y::focusRingThickness((int)plat::prefs().getI("a11yFocusRing", 0), gUi);
    a11y::setSpeech((float)plat::prefs().getD("a11ySpeechSpeed", 1.0), (float)plat::prefs().getD("a11ySpeechVolume", 100.0));
    if (!on) { gFocus = A11yFocus(); gSpokenFocus = A11yFocus(); gA11yFamily = -1; a11y::messageQueue().pending.clear(); return; }
    const double now = ImGui::GetTime();
    // the focus: the hook of the last frame saw the focused item (gFocus.id != 0)
    if (gFocus.id && gFocus.id != gSpokenFocus.id && a11y::speakFocus(on, plat::prefs().getB("a11ySpeakFocus", true))) {
        using K = a11y::Kind;
        const int f = gFocus.flags;
        K k = (f & (1 << 22)) ? K::Checkbox : (f & (1 << 20)) ? K::Tree : (f & (1 << 24)) ? K::Input : K::Button;   // ImGuiItemStatusFlags_Checkable / Openable / Inputable
        a11y::Words w;
        w.button = tr("button"); w.checkbox = tr("checkbox"); w.input = tr("edit"); w.tree = tr("group"); w.checked = tr("checked"); w.unchecked = tr("not checked");
        w.expanded = tr("expanded"); w.collapsed = tr("collapsed"); w.unlabelled = tr("unlabelled");
        std::string name = gFocus.label;
        if (a11y::visibleLabel(name).empty()) name = a11y::idName(name);   // an icon-only item: its hidden "##" name
        a11y::speak(a11y::announcement(name, "", k, (f & ((1 << 23) | (1 << 21))) != 0, w), true);
    }
    if (gFocus.id) gSpokenFocus = gFocus;
    gFocus = A11yFocus();
    // the mode
    if (a.family != gA11yFamily) {
        if (gA11yFamily >= 0)
            for (const auto& m : allModes()) if (m.family == a.family) { if (gA11yRate.allow(now, m.name, 0.0)) a11y::speak(std::string(tr("Mode")) + ", " + tr(m.name), false); break; }
        gA11yFamily = a.family;
    }
    // the frequency, once it has been still for a moment
    if (a.freqMhz != gA11yFreq) { gA11yFreq = a.freqMhz; gA11yFreqChangedAt = now; }
    else if (gA11yFreq != gA11yFreqSpoken && now - gA11yFreqChangedAt > 0.7) {
        if (gA11yFreqSpoken >= 0) a11y::speak(a11y::spokenFrequency(gA11yFreq), true);
        gA11yFreqSpoken = gA11yFreq;
    }
    // read-out keys (#667): Ctrl+Alt+F the frequency, Ctrl+Alt+M the mode, Ctrl+Alt+R the last decoded message (not while typing in a field)
    if (!io.WantTextInput) {
        const ImGuiKeyChord mods = ImGuiMod_Ctrl | ImGuiMod_Alt;
        if (ImGui::IsKeyChordPressed(mods | ImGuiKey_F)) a11y::speak(a11y::spokenFrequency(a.freqMhz), true);
        if (ImGui::IsKeyChordPressed(mods | ImGuiKey_M)) {
            std::string nm = tr("unknown");
            for (const auto& m : allModes()) if (m.family == a.family) { nm = tr(m.name); break; }
            a11y::speak(std::string(tr("Mode")) + ", " + nm, true);
        }
        if (ImGui::IsKeyChordPressed(mods | ImGuiKey_R)) {
            const std::string& l = a11y::messageQueue().last;
            a11y::speak(l.empty() ? std::string(tr("No message decoded yet")) : l, true);
        }
    }
    // the newest decoded message, at most one per 3 s (msglog_ui::bar offers them)
    std::string msg;
    if (a11y::messageQueue().due(now, msg) && plat::prefs().getB("a11ySpeakDecodes", true)) a11y::speak(msg, false);
}

void settingsFrame(App& a) {
    screenReaderFrame(a);
    const int frame = ImGui::GetFrameCount();
    pal::reduceMotion() = plat::prefs().getB("reduceMotion", false);
    kit::dialsOn() = plat::prefs().getI("meterStyle", 0) == 1;   // Settings > Appearance > Meters
    ImGuiSliderWheel = plat::prefs().getB("sliderWheel", true);
    if (gPendingMode && frame >= 2) {
        gPendingMode = false;
        const int fam = (int)plat::prefs().getI("startFamily", -1);
        const std::string sub = plat::prefs().getS("startSub", "");
        bool known = false;
        for (const auto& m : allModes()) if (m.family == fam) known = true;
        if (known) {
            selectMode(a, fam, sub.empty() ? nullptr : sub.c_str());
            if (plat::prefs().getI("startFreqMode", 0) == 1) {   // the fixed frequency wins over the mode's own
                const double f = plat::prefs().getD("startFreqMhz", 100);
                if (f > 0) { a.freqMhz = f; a.tune.centerHz = f * 1e6; }
            }
        }
    }
    if (gPendingOpen && frame >= 2) { gPendingOpen = false; startOpenFrame(a); }
    if (gPendingStart && frame >= 30 && !gPendingMode) {   // after the radio list and the mode have settled
        gPendingStart = false;
        if (!a.engine.running() && a.devIdx >= 0 && a.devIdx < (int)a.devices.size() && a.devices[a.devIdx].isRadio()) {
            a.engine.log("Settings: starting the receiver at launch");
            startReceiver(a);
        }
    }
    if (!gRestoreDone && frame >= 3) {
        gRestoreDone = true;
        if (sessionRestoreChoice() == 1 && workspaceRestorePending()) {
            std::string why;
            workspaceRestoreAnswer(a, true, why);
            if (!why.empty()) a.engine.log("restore last session: " + why);
        }
    }
    exitGuard(a);
    recordingGuard(a);
}

void toggleIqRecording(App& a) {
    if (a.engine.recordingStats().active) { a.engine.stopRecording(); return; }
    if (!a.engine.running()) { a.engine.log("Record IQ: start the radio first"); return; }
    if (a.devIdx >= 0 && a.devIdx < (int)a.devices.size() && a.devices[a.devIdx].kind == DeviceInfo::File) { a.engine.log("Record IQ: a file playback is already a recording"); return; }
    std::string err;
    if (!startIq(a, err)) a.engine.log("recording failed: " + err);
}
