// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "hunt_run.h"
#include "dect2/common/thread_name.h"
#include "dect2/fastscan/handoff.h"
#include "dect2/fastscan/hunt_ui.h"
#include "dect2/fastscan/preroll_feed.h"
#include "dect2/sweep/sweep.h"
#include "../general/general_panels.h"
#include "../ui/ui_common.h"
#include "imgui.h"
#include <GLFW/glfw3.h>
#include <atomic>
#include <mutex>
#include <thread>

namespace {
using namespace dect2;
using namespace dect2::fastscan;

struct St {
    int target = 0;
    char range[48] = "118-137";
    float bwKhz = 0;            // 0: the mode's own
    std::thread th;
    std::atomic<bool> cancel{false}, working{false}, active{false};
    std::mutex mu;
    HuntLock lock;
    bool haveLock = false;
    Handoff ho;
    FreqRange fr;
    HuntConfig cfg;
    DeviceInfo dev;
    TuneSettings tune;
    RadioProfile radio;
    std::string note;
    double parkedAt = 0;
    FoundList found;
} S;

void join() { if (S.th.joinable() && !S.working.load()) S.th.join(); }

void worker() {
    std::string err;
    sweep::IqSweepSource src(S.dev, S.tune);
    src.setFastReads(true);
    HuntLock lk;
    if (src.open(err)) {
        Hunter h(S.cfg, S.radio);
        if (h.run(src, &S.cancel, lk, err)) { std::lock_guard<std::mutex> l(S.mu); S.lock = std::move(lk); S.haveLock = true; }
        src.close();
    }
    std::lock_guard<std::mutex> l(S.mu);
    if (!err.empty()) S.note = err;
    S.working = false;
}

void begin(App& a) {   // sweep (again) from the start of the range
    join();
    if (S.th.joinable()) return;
    S.cancel = false; S.working = true;
    S.th = dect2::namedThread("onair-hunt", worker);
    (void)a;
}

bool start(App& a, const FreqRange& r) {
    if (a.devIdx < 0 || a.devIdx >= (int)a.devices.size() || !a.devices[a.devIdx].isRadio()) { S.note = tr("Pick a radio first."); return false; }
    S.dev = a.devices[a.devIdx];
    S.radio = profileForBoard(S.dev.board + " " + S.dev.name, S.dev.maxRateHz);
    if (a.engine.running()) a.engine.stop();
    S.tune = a.tune;
    S.tune.sampleRate = S.radio.rateHz;
    S.tune.centerHz = r.loHz;
    S.tune.bandwidthMhz = S.tune.sampleRate / 1e6;
    S.fr = r;
    S.cfg = HuntConfig();
    S.cfg.range = r;
    S.cfg.target = huntChoices()[S.target].id;
    S.cfg.bwHz = S.bwKhz * 1e3;
    S.cfg.maxSec = 1e9;
    S.cfg.calibrate = true;
    S.note.clear(); S.haveLock = false;
    S.ho = Handoff(); S.ho.start();
    S.active = true;
    begin(a);
    return true;
}
}  // namespace

namespace huntrun {

bool running() { return S.active.load(); }

void stop() {
    S.active = false; S.cancel = true; S.ho.stop();
    if (S.th.joinable()) S.th.join();
    S.working = false;
}

void tick(App& a) {
    if (!S.active.load()) return;
    const double now = glfwGetTime();
    bool got = false;
    HuntLock lk;
    { std::lock_guard<std::mutex> l(S.mu); if (S.haveLock) { lk = std::move(S.lock); S.haveLock = false; got = true; } }
    if (got) {   // proven: retune live, decoder of the mode, pre-roll first
        join();
        S.ho.candidate(now, lk.freqHz, 1.0);
        if (S.ho.proof(now, lk.mode, std::move(lk.preroll)) == Handoff::Park) {
            const std::string key = Handoff::decoderKey(lk.mode);
            const int mi = key.empty() ? -1 : scanModeIndex(key);
            if (mi >= 0 && !modeSelected(a, kModes[mi])) { if (a.engine.running()) a.engine.stop(); selectMode(a, kModes[mi].family, kModes[mi].subId); }
            a.freqMhz = lk.freqHz / 1e6;
            a.tune.centerHz = lk.freqHz;
            if (a.engine.running()) a.engine.retune(a.tune); else startReceiver(a);
            a.engine.primeIq(prerollForDecoder(S.ho.takePreroll(), lk.rateHz, lk.offHz, a.tune.sampleRate));
            S.parkedAt = now;
            S.found.seen(lk.mode, lk.freqHz, now);
        }
        return;
    }
    if (S.ho.state() == Handoff::Parked || S.ho.state() == Handoff::Hang) {
        bool sqOn = true, open = true, live = false; double step = 0;
        generalScanInfo(a, sqOn, open, live, step);
        const bool carrier = (!sqOn || !live || open) && now - S.parkedAt < 600;   // no squelch to read: stay until Stop (10 min at most)
        if (carrier && S.ho.state() == Handoff::Parked) S.found.seen(S.ho.mode(), S.ho.freqHz(), now);
        if (S.ho.tick(now, carrier) == Handoff::Resume) {   // the hang is over: the radio goes back to the sweep, nothing to click
            a.engine.stop();
            S.tune = a.tune; S.tune.sampleRate = S.radio.rateHz; S.tune.centerHz = S.fr.loHz; S.tune.bandwidthMhz = S.tune.sampleRate / 1e6;
            begin(a);
        }
    } else if (S.ho.state() == Handoff::Sweeping && !S.working.load() && !S.haveLock) {
        join();
        if (!S.th.joinable() && S.note.empty()) begin(a);
    }
}

void dropdown(App& a, double viewLoHz, double viewHiHz) {
    const bool run = S.active.load();
    if (ImGui::SmallButton(run ? tr("Scan: on") : tr("Scan \xE2\x96\xBE"))) ImGui::OpenPopup("##huntpop");
    if (!ImGui::BeginPopup("##huntpop")) return;
    ImGui::SetNextItemWidth(120 * gUi);
    ImGui::InputText(tr("Range MHz"), S.range, sizeof S.range);
    if (viewHiHz > viewLoHz) { ImGui::SameLine(); if (ImGui::SmallButton(tr("Visible"))) snprintf(S.range, sizeof S.range, "%.3f-%.3f", viewLoHz / 1e6, viewHiHz / 1e6); }
    ImGui::SetNextItemWidth(120 * gUi);
    if (ImGui::BeginCombo(tr("Target"), huntChoices()[S.target].label)) {
        for (int i = 0; i < (int)huntChoices().size(); i++) if (ImGui::Selectable(huntChoices()[i].label, i == S.target)) S.target = i;
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(120 * gUi);
    ImGui::InputFloat(tr("Bandwidth kHz"), &S.bwKhz, 0, 0, "%.1f");
    FreqRange r;
    const bool ok = huntRangeText(S.range, r);
    if (ok) {
        const RadioProfile rp = a.devIdx >= 0 && a.devIdx < (int)a.devices.size() ? profileForBoard(a.devices[a.devIdx].board + " " + a.devices[a.devIdx].name, a.devices[a.devIdx].maxRateHz) : radioProfile("rtlsdr");
        ImGui::BeginDisabled();
        ImGui::TextUnformatted(huntLine(huntSetup(r, *huntTarget(huntChoices()[S.target].id), S.bwKhz * 1e3, rp)).c_str());
        ImGui::EndDisabled();
    }
    ImGui::BeginDisabled(!ok && !run);
    if (ImGui::Button(run ? tr("Stop") : tr("Start"))) { if (run) stop(); else if (ok) start(a, r); }
    ImGui::EndDisabled();
    for (const Found& f : S.found.all()) ImGui::Text("%s  %.4f MHz  %.0f s ago", f.mode.c_str(), f.freqHz / 1e6, glfwGetTime() - f.lastSeenSec);
    if (!S.note.empty()) { ImGui::SameLine(); ImGui::TextUnformatted(S.note.c_str()); }
    ImGui::EndPopup();
}

}  // namespace huntrun
