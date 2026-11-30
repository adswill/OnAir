// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The classic interface's root: drawUI() runs one receiver's per-frame work and draws either the new interface (drawShell2)
// or the classic layout (top rows, status bar, main tabs, list, constellations), then the floating windows.
// Split from main.cpp.
#ifdef __linux__
#include <unistd.h>
#endif
#include "app.h"
#include "ui/ui2_internal.h"
#include "adsb/adsb_map.h"
#include "ui/contrast.h"
#include "ui/touch.h"
#include "ui/command_palette.h"
#include "clips/clips_ui.h"
#include "dect2/source/iq_file.h"
#include "panels/gallery.h"
#include "dect2/engine/crash_report.h"
#include "platform/discord_rpc.h"
#include "dect2/power/power.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#if defined(__linux__)
#include <dlfcn.h>
#endif
#include "../main_internal.h"
#include "top_row.h"
#include "dect2/codec/codec_guard.h"
#include "input_map.h"

bool gIdentifyDev = false;   // --identify

// the per-frame work of a receiver: ingest, the mode's tick, scans, EPG, gain control, the video and subtitles (drawn or not)
static void tickReceiver(App& a) {
    bbfSyncPrefs();
    ingestSpectrum(a);
    ingestRx(a);
    dabHistory(a);
    fmHistory(a);
    if (const ModeUi* mu = modeUi(a.family)) if (mu->tick) mu->tick(a);
    syncAdsbReference(a);
    wideSync(a);
    a.engine.monitor().setMuted(a.muted);   // every frame: the Source panel that configures the monitor is not always drawn
    secondModeTick(a);
    dabScanStep(a);
    fmScanStep(a);
    harvestScan(a);
    firstStartTick(a);
    scanDbTick(a);
    if (a.engine.running() && glfwGetTime() - a.epgT > 1.0) {
        a.epg = a.engine.epg();
        if (a.fakeEpg) {
            const int64_t base = (int64_t)time(nullptr) / 1800 * 1800 - 1800;
            static const char* titles[] = {"Morning News", "The Garden Show", "Football: Derby", "Documentary: Oceans", "Quiz Night", "Late Film"};
            for (auto& sv : a.ts.services) for (int k = 0; k < 8; k++) {
                EpgEvent e; e.eventId = k + 1; e.start = base + k * 3600; e.duration = 3600; e.running = k == 1 ? 4 : 0; e.genre = 1 + k % 5;
                e.title = std::string(titles[(k + sv.id) % 6]); e.text = "Short synopsis of " + e.title; e.extended = "A longer description of the programme, with details about the presenters, guests and what to expect during the hour.";
                a.epg[sv.id].push_back(e);
            }
        }
        a.epgT = glfwGetTime();
    }
    if (!a.engine.running()) { a.epg.clear(); }
    tvRecTick(a);
    audioCleanupTick(a);
    audioControlTick(a);
    voiceInversionTick(a);
    voiceKeysTick(a);
    timeMachineTick(a);
    triggerTick(a);
    gainControl(a);
    followBandwidth(a);
    feedDirection(a);
    a.video.update(a.engine.player());
    subsUpdate(a);   // subtitle services, the teletext / subtitle decoders' PIDs, the overlay
    if (a.playReq >= 0) for (auto& sv : a.ts.services) if (sv.id == a.playReq && sv.havePmt) { a.engine.player().select(sv.id); a.engine.player().setVolume(a.volume); a.playReq = -1; break; }
}

// analog TV (standard 9) and FPV (102): their pictures in the video-only view (#326)
bool atvFullPicture(App& a, ImVec2 disp); bool atvHasPicture();
bool fpvFullPicture(App& a, ImVec2 disp); bool fpvHasPicture();
bool analogFullPicture(App& a, ImVec2 disp) { return a.rx.standard == 9 ? atvFullPicture(a, disp) : a.rx.standard == 102 ? fpvFullPicture(a, disp) : false; }
bool analogHasPicture(const App& a) { return a.rx.standard == 9 ? atvHasPicture() : a.rx.standard == 102 ? fpvHasPicture() : false; }

// F toggles the video-only view; Escape leaves it
static void videoOnlyKeys(App& a) {
    clipsui::tick(a);   // radio clips: settings, the audio ring, the C key and the dialog
    ImGuiIO& io = ImGui::GetIO();
    // I toggles the Identify tool (a click or a drag on the spectrum identifies the signal), Escape leaves it
    if (inputmap::pressed(inputmap::Action::IdentifyTool)) a.identifyTool = !a.identifyTool;
    if (a.identifyTool && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) a.identifyTool = false;
    if (inputmap::pressed(inputmap::Action::VideoOnly)) {
        if (a.videoOnly) { a.videoOnly = false; if (glfwGetWindowMonitor(gWindow)) toggleFullscreen(); }
        else if (a.video.has() || analogHasPicture(a)) { a.videoOnly = true; if (!glfwGetWindowMonitor(gWindow)) toggleFullscreen(); }
    }
    if (a.videoOnly && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { a.videoOnly = false; if (glfwGetWindowMonitor(gWindow)) toggleFullscreen(); }
}

// the video over the whole window (video-only view)
static void videoOnlyWindow(App& a, ImVec2 disp) {
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(disp);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 1));
    ImGui::Begin("##vonly", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (a.video.has()) a.video.draw(disp); else if (analogFullPicture(a, disp)) {} else { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", tr("no picture - press Esc")); ImGui::PopTextWrapPos(); }
    if (ImGui::IsWindowHovered() && ImGui::IsMouseDoubleClicked(0)) { a.videoOnly = false; if (glfwGetWindowMonitor(gWindow)) toggleFullscreen(); }
    ImGui::End();
    ImGui::PopStyleColor();
}

// the classic interface in TX view: the guided transmit panel fills the window
static void classicTx(App& a, ImVec2 disp) {
    (void)disp;
    standardSwitch(a);
    ImGui::Separator();
    txPanel(a);
    ImGui::End();
}

void clearAllButtonAt(App& a, bool sameLine);   // update_ui.cpp: Clear all, without its own SameLine

// the classic top rows: the toolbar, source options, the mode selector and the right-aligned buttons
static void classicTopBar(App& a, ImVec2 disp) {
    (void)disp;
    const ImVec2 tb0 = ImGui::GetCursorScreenPos();
    toolbar(a);
        if (sourceOptionsOpen(a)) sourceOptions(a);
    a.tgMin[TgToolbar] = ImVec2(tb0.x - 4, tb0.y - 3); a.tgMax[TgToolbar] = ImVec2(tb0.x + ImGui::GetContentRegionAvail().x + 4, ImGui::GetCursorScreenPos().y);
    const ImVec2 sw0 = ImGui::GetCursorScreenPos();
    // the right-hand buttons: laid out by toprow::layout (ui/top_row.h) from the widths they had last frame, never on top of the mode
    // selector or of each other (a button drawn over another gets no clicks: #139, #424)
    enum { BRadio, BSupport, BUpdate, BClear, BLang, BServer, BNewUi, BTouch, BTour, BCount };
    static float sW[BCount] = {};   // each button's width as drawn last frame
    static float sRowW = 0;         // all of them with their spacing: the mode selector keeps that much room
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    ImGui::BeginGroup();
    modePickerButton(a);   // the Mode Browser (mode_picker.cpp)
    ImGui::SameLine(0, 6 * gUi);
    standardSwitch(a, sRowW + 12 * gUi);
    ImGui::EndGroup();
    const float winX = ImGui::GetWindowPos().x - ImGui::GetScrollX();
    const float leftEnd = ImGui::GetItemRectMax().x - winX;
    const float lineStart = ImGui::GetCursorPosX();                       // the cursor is at the start of the next line
    const float right = lineStart + ImGui::GetContentRegionAvail().x;
    const bool radio = a.devIdx >= 0 && a.devIdx < (int)a.devices.size() && a.devices[a.devIdx].isRadio();
    int nl = 0;
    const i18n::Language* L = i18n::languages(nl);
    const char* langName = L[0].name;
    for (int i = 0; i < nl; i++) if (!strcmp(i18n::current(), L[i].code)) langName = L[i].name;
    auto est = [&](const char* t) { return ImGui::CalcTextSize(t, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2; };
    const float guess[BCount] = {est(tr("Radio settings*")), est(tr("Support")), est("v" ONAIR_VERSION), est(tr("Clear all##clearall")), est(langName),
                                 est(tr("Server")), est(tr("New interface")), est(tr("Touch")), est(tr("Tour"))};
    std::vector<int> ids;
    std::vector<float> w;
    for (int k = 0; k < BCount; k++) { if (k == BRadio && !radio) continue; ids.push_back(k); w.push_back(sW[k] > 0 ? sW[k] : guess[k]); }
    const std::vector<toprow::Place> pl = toprow::layout(w, leftEnd, lineStart, right, sp, 12 * gUi);
    float rowW = 0;
    for (size_t i = 0; i < ids.size(); i++) {
        if (pl[i].newLine) ImGui::SetCursorPosX(pl[i].x); else ImGui::SameLine(pl[i].x);
        ImGui::BeginGroup();
        switch (ids[i]) {
        case BRadio: radioSettingsUi(a, false); break;
        case BSupport: supportButton(); break;
        case BUpdate: updateButton(a); break;
        case BClear: clearAllButtonAt(a, false); break;
        case BLang: languageButton(a); break;
        case BServer: mapSendButton(a); break;
        case BNewUi:
            if (ImGui::SmallButton(tr("New interface"))) { a.newUi = true; savePrefs(a); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Try the new interface. You can switch back at any time."));
            break;
        case BTouch:
            if (ImGui::SmallButton(tr("Touch"))) { a.touchUi = true; savePrefs(a); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Switch to the touch interface (big buttons, on-screen keypad). You can switch back at any time."));
            break;
        case BTour:
            if (ImGui::SmallButton(tr("Tour"))) tourStart(a);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Take the guided tour"));
            break;
        }
        ImGui::EndGroup();
        sW[ids[i]] = ImGui::GetItemRectSize().x;
        rowW += sW[ids[i]] + (i ? sp : 0);
    }
    sRowW = rowW;
    a.tgMin[TgSwitch] = ImVec2(sw0.x - 2, sw0.y - 2); a.tgMax[TgSwitch] = ImVec2(sw0.x + gSwitchWidth + 20, ImGui::GetCursorScreenPos().y);
}

// the classic interface in RX view: top rows, status bar, main tabs, the list on the right and the constellations
static void classicRx(App& a, ImVec2 disp) {

    classicTopBar(a, disp);
    ImGui::Separator();
    statusBar(a);
    ImGui::Separator();

    float logH = (a.atsc3Mode ? 0 : std::min(250.f * gUi, std::max(170.f * gUi, ImGui::GetContentRegionAvail().y * 0.32f))), rightW = 350 * gUi;   // a short window gives the main area more   // ATSC 3.0 has no constellation panels yet
    float mainH = ImGui::GetContentRegionAvail().y - logH - 6;
    ImGui::BeginChild("main", ImVec2(disp.x - rightW - 16 * gUi, mainH));
    a.tgMin[TgMain] = ImGui::GetWindowPos(); a.tgMax[TgMain] = ImVec2(a.tgMin[TgMain].x + ImGui::GetWindowSize().x, a.tgMin[TgMain].y + ImGui::GetWindowSize().y);
    mainTabs(a);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("right", ImVec2(0, mainH));
    a.tgMin[TgRight] = ImGui::GetWindowPos(); a.tgMax[TgRight] = ImVec2(a.tgMin[TgRight].x + ImGui::GetWindowSize().x, a.tgMin[TgRight].y + ImGui::GetWindowSize().y);
    rightPanel(a);
    ImGui::EndChild();

    if (!a.atsc3Mode) {
        ImGui::Separator();
        ImGui::BeginChild("constellations", ImVec2(0, 0));
        a.tgMin[TgConst] = ImGui::GetWindowPos(); a.tgMax[TgConst] = ImVec2(a.tgMin[TgConst].x + ImGui::GetWindowSize().x, a.tgMin[TgConst].y + ImGui::GetWindowSize().y);
        constellationsTab(a);
        ImGui::EndChild();
    } else a.tgMin[TgConst] = a.tgMax[TgConst] = ImVec2(0, 0);
    ImGui::End();
}

// the classic interface's root window
static void classicShell(App& a, ImVec2 disp) {
    const float menuH = ui2::menuBar(a);   // File / Mode / View ... stay on screen in the classic interface too: the menu cannot be lost
    ImGui::SetNextWindowPos(ImVec2(0, menuH));
    ImGui::SetNextWindowSize(ImVec2(disp.x, disp.y - menuH));
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
    txViewSwitch(a);   // RX / TX, top left
    if (hamViewFlag()) { ImGui::BeginChild("##hambody", ImVec2(0, 0)); hamPanel(a); ImGui::EndChild(); }
    else if (scanViewFlag()) { ImGui::BeginChild("##scanbody", ImVec2(0, 0)); scanPanel(a); ImGui::EndChild(); }
    else if (txViewFlag()) classicTx(a, disp);
    else classicRx(a, disp);
}

// the windows over the interface (passes, images, scanner, tours, feeds, map, rotator) and the per-frame ticks of the shared services
static void floatingWindows(App& a, ImVec2 disp) {
    passesWindow(a);
    soundCuesTick(a);
    schedulerWindow(a);
    recmgrWindow(a);
    satnogsWindow(a);
    dfWindow(a);
    passiveRadarWindow(a);
    rfiWindow(a);
    galleryWindow(a);
    scannerWindow(a);
    scanViewWindow(a);
    voiceScoutWindow(a);
    sweepWindow(a);
    stationHealthWindow(a);
    stationWindow(a);
    heardWindow(a);
    insightWindow(a);
    receptionDoctorWindow(a);
    rfFingerprintWindow(a);
    wideAllWindow(a);
    trunkPoolWindow(a);
    calibrateFrequencyDraw(a);
    memoryWindow(a);
    freqdbWindow(a);
    packsWindow(a);
    datasetsWindow(a);
    // the "add a radio" windows: here, not with the source controls, so they open whichever layout is up and from the setup wizard too
    netRadioWindow(a);
    synthGroupWindow(a);
    kiwiFindWindow(a);
    hamlibRigWindow(a);
    setupWizard(a, disp);
    listenWizard(a, disp);
    wizard(a, disp);
    lessonsUi(a, disp);
    starCard(a, disp);
    if (gIdentifyDev && a.engine.running() && ImGui::GetFrameCount() > 120) { gIdentifyDev = false; identifyStart(a, radioCenterMhz(a) * 1e6, 0, 0, radioCenterMhz(a) * 1e6); }
    identifyWindow(a);
    generalAutoFrame(a);
    vfoSync(a);
    vfoPanelWindow(a);
    dect2::PskReporter::get().setDialHz(a.freqMhz * 1e6);
    dect2::WsprNet::get().setDialHz(a.freqMhz * 1e6);
    a.engine.setWideDecode(a.wideDecode && modeSupportsWideHf(a.family));
    a.engine.setMultiChannel(a.mtvOn && wholeSpanTvOffered(a), a.mtvMax, a.mtvGrid);
    feedsWindow(a);
    if (a.rxId == 1) echolinkWindow(a);   // one EchoLink client for the program
    wiresharkWindow(a);
    swarmWindow(a);
    automationWindow(a);
    protolabWindow(a);
    signallabWindow(a);
    esp32Window(a);
    modeBuilderFrame(a);
    modeBuilderWindow(a);
    txStudioWindow(a);
    videoGenWindow(a);
    pluginFrame(a);
    pluginManagerWindow(a);
    msgdbWindow(a);
    watchlistWindow(a);
    triggerWindow(a);
    ssbConvWindow(a);
    integrationsWindow(a);
    txTick(a);
    autodetTick(a);
    shareTick(a);
    midiTick(a);
    remoteApiTick(a);
    mapWindow(a);
    propagationWindow(a);
    antennaDesignerWindow(a);
    rotatorTick(a);
    rotatorWindow(a);
}

// a voice codec (plug-in, mbelib or mbelib-neo) crashed or hung and the codec guard disabled it: said once, in plain words
static void codecNotePopup(ImVec2 disp) {
    static std::string note;
    if (note.empty()) note = dect2::codec::guardTakeNotice();
    if (note.empty() || !gCrashNote.empty()) return;   // one modal at a time
    if (!ImGui::IsPopupOpen(trw("Voice codec disabled")) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        ImGui::OpenPopup(trw("Voice codec disabled"));
    ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(trw("Voice codec disabled"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(520 * gUi);
        ImGui::TextUnformatted(note.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button(tr("OK"))) { note.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

// a modal note once per start when the last run crashed or the startup guard acted
static void crashNotePopup(ImVec2 disp) {
    if (!gCrashNote.empty()) {   // once per start; the same text is in the log panel
        // asked again until OK is pressed: another popup opened at the same level (the data-sharing consent) closes this one unanswered,
        // so it only opens while nothing else is up and the two dialogs take turns
        if (!ImGui::IsPopupOpen(trw("OnAir crashed")) &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
            ImGui::OpenPopup(trw("OnAir crashed"));
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(420 * gUi, 0), ImVec2(560 * gUi, 400 * gUi));
        if (ImGui::BeginPopupModal(trw("OnAir crashed"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::PushTextWrapPos(520 * gUi);
            ImGui::TextUnformatted(gCrashNote.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::Button(tr("OK"))) { gCrashNote.clear(); ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
    }
}

// --hidden: the pop-out video is a panel inside the main window (popout.cpp makes the real window otherwise)
static void hiddenPopOut(App& a) {
    if (a.popOut && gNoOsWindows) {   // --hidden: no OS window, the pop-out is a panel (popout.cpp makes the real window)
        firstWindowSize(640 * gUi, 380 * gUi);
        ImGui::SetNextWindowPos(ImVec2(200, 160), ImGuiCond_FirstUseEver);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 1));
        if (ImGui::Begin(trw("Video"), &a.popOut)) {
            if (a.video.has()) a.video.draw(ImGui::GetContentRegionAvail()); else ImGui::TextDisabled("%s", tr("no picture"));
            if (ImGui::IsWindowHovered() && ImGui::IsMouseDoubleClicked(0)) { a.videoOnly = true; if (!glfwGetWindowMonitor(gWindow)) toggleFullscreen(); }
        }
        ImGui::End();
        ImGui::PopStyleColor();
    }
}

void drawUI(App& a, ImVec2 disp, bool draw) {
    modeBuilderRegister(a);   // before the toolbar: it reads the tuning of the mode on screen, and a saved or --pick mode is on screen from the first frame (#465)
    pluginRegister(a);
    {   // the user's power choices (View > Power) to the policy the engine and the background threads read
        dect2::power::Settings ps;
        ps.lowPower = (dect2::power::LowPowerMode)std::clamp(a.powerLowMode, 0, 2);
        ps.saveWhenHidden = (dect2::power::HiddenPolicy)std::clamp(a.powerHidden, 0, 2);
        dect2::power::setSettings(ps);
    }
    tickReceiver(a);
    if (!draw) return;   // a receiver whose tab is not shown: ticked above, not drawn
    dockFrameBegin(a);   // View > Docking: the placement hook (ui2_dock.cpp)
    videoOnlyKeys(a);
    if (a.videoOnly) { videoOnlyWindow(a, disp); return; }
    applyUiTheme(a);
    if (modeacFullMap(a, disp) || adsbFullMap(a, disp)) return;   // the ADS-B map popped out over the whole window (in Mode A/C too, #235)
    if (adsbmap::fullDraw(&a, a.family, disp)) return;   // any other map screen: the tab it is on over the whole window (the "full screen" button on the map)
    {   // Ctrl+Shift+M (Cmd+Shift+M): the default view back, from any interface (also Settings > Appearance > Restore the default view)
        ImGuiIO& io = ImGui::GetIO();
        if (inputmap::pressed(inputmap::Action::RestoreView)) ui2::restoreDefaultView(a);
        (void)io;
    }
    if (a.touchUi) touch::shell(a, disp);   // the touch interface (ui/touch_shell.cpp) over either interface's panels
    else if (a.newUi) drawShell2(a, disp);
    else classicShell(a, disp);
    if (a.lookNotice && !a.touchUi) {   // one-time, non-blocking: the look changed to Dev A in 3.2
        ImGui::SetNextWindowPos(ImVec2(disp.x - 12 * gUi, disp.y - 48 * gUi), ImGuiCond_Always, ImVec2(1, 1));
        ImGui::SetNextWindowBgAlpha(0.95f);
        if (ImGui::Begin("##looknotice", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
            ImGui::TextUnformatted(tr("OnAir now uses the new Dev A look. You can switch back in View > Theme."));
            if (ImGui::Button(tr("Switch back to Classic"))) { a.uiTheme = 1; a.lookNotice = false; plat::prefs().setB("lookNoticeDone", true); savePrefs(a); }
            ImGui::SameLine();
            if (ImGui::Button(tr("Dismiss"))) { a.lookNotice = false; plat::prefs().setB("lookNoticeDone", true); }
        }
        ImGui::End();
    }
    floatingWindows(a, disp);
    commandPalette(a);   // Ctrl+K (ui/command_palette.h)
    modePicker(a);       // the Mode Browser: M key and the window (ui/mode_picker.cpp)
    crashNotePopup(disp);
    codecNotePopup(disp);
    hiddenPopOut(a);
    if (a.dabMode) dabSlideWindow(a);
    dockFrameEnd(a);
}
