// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "hunt_run.h"
#include "dect2/common/thread_name.h"
#include "dect2/fastscan/handoff.h"
#include "dect2/fastscan/hunt_ui.h"
#include "dect2/audio/audio_rec.h"
#include "dect2/fastscan/preroll_feed.h"
#include "dect2/scan/hit_log.h"
#include "dect2/scan/lockout.h"
#include "dect2/scan/scan_lists.h"
#include "dect2/scan/two_radio.h"
#include "dect2/scan/spur_db.h"
#include "dect2/scan/trace.h"
#include "dect2/scan/learnwire.h"
#include "../platform/platform.h"
#include <ctime>
#include "dect2/sweep/sweep.h"
#include "hunt_vm.h"
#include "alerts_ui.h"
#include "../general/general_panels.h"
#include "../platform/platform.h"
#include "../state/recdir.h"
#include "../ui/ui_common.h"
#include "log_tab.h"
#include "imgui.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <chrono>
#include <cstdio>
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
    int scanIdx = -1;                      // the radio the hunt sweeps with: the main receiver's own index (one radio: it parks) or another radio
    TuneSettings tune;
    RadioProfile radio;
    std::string note;
    double parkedAt = 0;
    huntvm::FoundBook book;                // what the hunt heard (the Scan dropdown and the Hunt tab both read it)
    std::vector<FreqRange> ranges;         // more than one: the hunt takes them in turn, a pass each
    int cur = 0;
    bool held = false, skip = false;       // Hold keeps the parked channel; Skip goes back to the sweep now
    double hangEnd = 0, startedAt = 0, hopsPerSec = 0;
    std::atomic<int> passes{0}, learned{0};
    std::vector<HuntUnknown> unknowns;     // failed candidates from the worker, drained into the book by tick() (under mu)
    Handoff::State prevSt = Handoff::Idle;
    dect2::scan::PriorityClock prio;       // the Lists tab's priority channel: visited between two ranges, every prio.everySec() seconds
    FreqRange prioRange;
    dect2::scan::SpurDb viewSpurs;         // the Hunt tab's copy of learn.spurs, taken under learnMu in view()
    std::vector<std::shared_ptr<dect2::scan::SpectrumTrace>> traces;   // one per range, kept after the hunt; the Hunt tab draws them
    dect2::scan::ScanLearn learn;          // the hunt's learning: noise model, activity, steady carriers (ticks), lockouts; saved per location and radio
    std::mutex learnMu;                    // guards learn between the worker and the UI
    dect2::scan::OpenHit hit;              // the hit the radio is parked on: its log row, open until the hold ends
    bool hitRec = false;                   // this hit started the audio recording (stop it when the hit ends)
    std::string locKey;                    // the learned state's location key, taken at start so save() writes the same file
} S;

// the file key of the learned state: the receiver position, else the region setting (see scan/learnwire.h)
std::string learnLocation() {
    double lat = 0, lon = 0;
    receiverLocation(lat, lon);
    return dect2::scan::learnLocationKey(receiverLocationSet(), lat, lon, plat::prefs().getI("setupRegion", 0));
}

void join() { if (S.th.joinable() && !S.working.load()) S.th.join(); }

int64_t unixMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

// the radio is parked on a proven hit: its row opens, and with "Record hits" on its audio is recorded from here (the pre-roll is primed first).
// A recording that is already running is kept; the row then has no file.
void startHit(App& a, const HuntLock& lk) {
    dect2::scan::HitRecord h;
    h.atMs = unixMs(); h.freqHz = lk.freqHz; h.mode = lk.mode; h.proof = lk.proof;
    h.radio = a.devIdx; h.levelDb = lk.snrDb;
    if (plat::prefs().getB("scanRecordHits", false) && !dect2::AudioRecorder::instance().active()) {
        const std::string name = dect2::scan::hitFileName(h.atMs, h.freqHz, h.mode);
        dect2::AudioRecOptions o;
        char tag[96]; std::snprintf(tag, sizeof tag, "OnAir SDR scan %.3f MHz", h.freqHz / 1e6);
        o.tag = tag;
        std::string err;
        if (dect2::AudioRecorder::instance().start(recordingsDir() + "/" + name, o, err)) { h.recording = name; S.hitRec = true; }
        else a.engine.log("hit recording failed: " + err);
    }
    S.hit.start(h);
}

// the held hit ends (resume or stop): its recording stops and its row goes to the log
void finishHit() {
    if (S.hitRec) { dect2::AudioRecorder::instance().stop(); S.hitRec = false; }
    dect2::scan::HitRecord h;
    if (S.hit.finish(unixMs(), h)) scanLogHit(h);
}

void worker() {
    std::string err;
    sweep::IqSweepSource src(S.dev, S.tune);
    src.setFastReads(true);
    HuntLock lk;
    if (src.open(err)) {
        Hunter h(S.cfg, S.radio);
        std::shared_ptr<dect2::scan::SpectrumTrace> trace;   // held for the whole pass: a new Start may replace S.traces meanwhile
        { std::lock_guard<std::mutex> l(S.mu); if (!S.traces.empty()) trace = S.traces[(size_t)S.cur % S.traces.size()]; }
        if (trace) h.attachTrace(trace.get());
        const bool got = h.run(src, &S.cancel, lk, err);
        S.passes += h.stats().passes; S.learned += h.stats().learned;
        if (got) { std::lock_guard<std::mutex> l(S.mu); S.lock = std::move(lk); S.haveLock = true; }
        src.close();
    }
    std::lock_guard<std::mutex> l(S.mu);
    if (!err.empty()) S.note = err;
    S.working = false;
}

void begin(App& a, const FreqRange* only = nullptr) {   // sweep (again) from the start of the range; only: one window (a priority visit)
    join();
    if (S.th.joinable()) return;
    if (only) { S.fr = *only; S.cfg.range = S.fr; S.cfg.maxSec = 1; S.tune.centerHz = S.fr.loHz; }
    else if (!S.ranges.empty()) {   // the range of this pass
        S.fr = S.ranges[S.cur % S.ranges.size()];
        S.cfg.range = S.fr;
        S.cfg.maxSec = S.prio.everySec() > 0 ? S.prio.everySec() : (S.ranges.size() > 1 ? 20 : 1e9);   // a priority channel makes the sweep stop every N s
        S.tune.centerHz = S.fr.loHz;
    }
    S.cancel = false; S.working = true;
    S.th = dect2::namedThread("onair-hunt", worker);
    (void)a;
}

// the radio the hunt sweeps with: the one picked in the Hunt tab (kept by key), else the radio the app listens with
int sweepIdx(const App& a) {
    const std::string want = plat::prefs().getS("huntSweepDev", "");
    for (size_t i = 0; !want.empty() && i < a.devices.size(); i++) if (a.devices[i].isRadio() && huntrun::sweepKey(a.devices[i]) == want) return (int)i;
    return a.devIdx;
}

// two radios: the sweep worker ends at each proof; this starts its next pass at once, so the sweep never waits for the main receiver
void restartSweep(App& a) {
    if (S.th.joinable()) S.th.join();
    S.cur++;
    begin(a);
}

bool start(App& a, const std::vector<FreqRange>& rs, int target, double bwKhz) {
    if (rs.empty()) return false;
    const FreqRange& r = rs[0];
    S.target = target; S.bwKhz = (float)bwKhz;
    if (a.devIdx < 0 || a.devIdx >= (int)a.devices.size() || !a.devices[a.devIdx].isRadio()) {   // no radio picked yet: take the first one plugged in
        for (int i = 0; i < (int)a.devices.size(); i++) if (a.devices[i].isRadio()) { a.devIdx = i; break; }
    }
    if (a.devIdx < 0 || a.devIdx >= (int)a.devices.size() || !a.devices[a.devIdx].isRadio()) { S.note = tr("Pick a radio first."); return false; }
    S.scanIdx = sweepIdx(a);
    S.dev = a.devices[S.scanIdx];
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
    join();   // the old sweep stops writing to its traces first
    {   // the Hunt tab may still hold the old traces this frame: they are shared, so they stay alive until it lets go
        std::lock_guard<std::mutex> tl(S.mu);
        S.traces.clear();
        for (const FreqRange& fr : rs) S.traces.push_back(std::make_shared<dect2::scan::SpectrumTrace>(fr.loHz, fr.hiHz));
    }
    S.cfg.onUnknown = [](const HuntUnknown& u) {   // one entry per signal until tick() drains them (a sweep reports the same signals every pass)
        std::lock_guard<std::mutex> l(S.mu);
        for (HuntUnknown& x : S.unknowns)
            if (std::fabs(x.freqHz - u.freqHz) < std::max(4000.0, (x.bwHz + u.bwHz) * 0.5)) { if (u.snrDb > x.snrDb) x = u; return; }
        S.unknowns.push_back(u);
    };
    S.cfg.learn = &S.learn; S.cfg.learnMu = &S.learnMu; S.cfg.epochS = (double)std::time(nullptr);
    { std::lock_guard<std::mutex> g(S.learnMu); S.locKey = learnLocation(); S.learn.learn.clear(); S.learn.spurs.clear(); S.learn.load(plat::dataDir(), S.locKey, radioKeyOf(S.dev)); }
    S.ranges = rs; S.cur = 0; S.held = S.skip = false; S.passes = 0; S.learned = 0; S.startedAt = glfwGetTime();
    S.hopsPerSec = huntSetup(r, *huntTarget(S.cfg.target), S.bwKhz * 1e3, S.radio).hopsPerSec;
    S.note.clear(); S.haveLock = false;
    S.ho = Handoff(); S.ho.start();
    S.active = true;
    begin(a);
    return true;
}
}  // namespace

namespace huntrun {

std::string sweepKey(const DeviceInfo& d) { return d.name + "|" + d.serial; }

HuntView view(const App& a) {
    HuntView v;
    v.hasRadio = false;   // any radio plugged in: Start picks one when none is chosen yet
    for (const auto& d : a.devices) if (d.isRadio()) { v.hasRadio = true; break; }
    v.active = S.active.load();
    v.state = v.active ? S.ho.state() : Handoff::Idle;
    v.freqHz = S.ho.freqHz(); v.mode = S.ho.mode();
    v.hangSec = S.ho.hangSec; v.hangEnd = S.hangEnd; v.held = S.held;
    v.hopsPerSec = S.hopsPerSec; v.elapsedSec = v.active ? glfwGetTime() - S.startedAt : 0;
    for (const auto& t : S.traces) v.traces.push_back(t);
    if (v.active && !S.traces.empty()) { const double r = S.traces[(size_t)S.cur % S.traces.size()]->hopsPerSec(); if (r > 0) v.hopsPerSec = r; }
    {   // the worker writes learn during the hunt: the Hunt tab draws a copy taken under the lock
        std::lock_guard<std::mutex> g(S.learnMu);
        S.viewSpurs = S.learn.spurs;
    }
    v.passes = S.passes.load(); v.spursSkipped = (int)S.viewSpurs.spurs().size() + S.learned.load();
    v.ranges = S.ranges; v.book = &S.book; v.spurs = &S.viewSpurs; v.note = S.note;
    return v;
}
bool start(App& a, const std::vector<FreqRange>& ranges, int target, double bwKhz) { return ::start(a, ranges, target, bwKhz); }
void hold(bool on) { S.held = on; }
void skip() { S.skip = true; S.held = false; }
void lockOutCurrent() {
    const double f = S.ho.freqHz();
    if (f <= 0) return;
    { std::lock_guard<std::mutex> g(S.learnMu); S.learn.locks.lockPerm((int64_t)f); }
    if (huntvm::Row* r = S.book.find(f)) r->locked = true;
    skip();
}
void togglePriority(double freqHz) { if (huntvm::Row* r = S.book.find(freqHz)) r->star = !r->star; }
void setPriority(double freqHz, double everySec, double bwKhz) {
    S.prio.configure(freqHz > 0 ? everySec : 0, glfwGetTime());
    S.prioRange = {freqHz - std::max(bwKhz, 25.0) * 500, freqHz + std::max(bwKhz, 25.0) * 500};
}
const dect2::scan::LockoutBook& lockBook() { return S.learn.locks; }   // the book the sweep reads (#772)
void unlock(double freqHz) {
    { std::lock_guard<std::mutex> g(S.learnMu); S.learn.locks.unlock((int64_t)freqHz); }
    if (huntvm::Row* r = S.book.find(freqHz)) r->locked = false;
}
void lockOut(double freqHz) {
    { std::lock_guard<std::mutex> g(S.learnMu); S.learn.locks.lockPerm((int64_t)freqHz); }
    if (huntvm::Row* r = S.book.find(freqHz)) r->locked = !r->locked;
}

bool running() { return S.active.load(); }

void stop() {
    S.active = false; S.cancel = true; S.ho.stop();
    if (S.th.joinable()) S.th.join();
    S.working = false;
    std::lock_guard<std::mutex> g(S.learnMu);
    S.learn.save(plat::dataDir(), S.locKey, radioKeyOf(S.dev));
    finishHit();
}

void tick(App& a) {
    if (!S.active.load()) return;
    const double now = glfwGetTime();
    std::vector<HuntUnknown> unk;
    { std::lock_guard<std::mutex> l(S.mu); unk.swap(S.unknowns); }
    for (const HuntUnknown& u : unk) S.book.unknown(u.freqHz, u.guess, u.evidence, now, u.bwHz);
    bool got = false;
    HuntLock lk;
    { std::lock_guard<std::mutex> l(S.mu); if (S.haveLock) { lk = std::move(S.lock); S.haveLock = false; got = true; } }
    if (got) {   // proven: retune live, decoder of the mode, pre-roll first
        join();
        const dect2::scan::TwoRadioAct two = dect2::scan::twoRadioAct(S.scanIdx == a.devIdx, S.hit.open());
        if (two == dect2::scan::TwoRadioAct::LogOnly) {   // the main receiver holds a hit: this catch is logged only, the sweep goes on
            dect2::scan::HitRecord h;
            h.atMs = unixMs(); h.freqHz = lk.freqHz; h.mode = lk.mode; h.proof = lk.proof; h.radio = S.scanIdx; h.levelDb = lk.snrDb;
            scanLogHit(h);
            restartSweep(a);
            return;
        }
        S.ho.candidate(now, lk.freqHz, 1.0);
        if (S.ho.proof(now, lk.mode, std::move(lk.preroll)) == Handoff::Park) {
            finishHit();                       // a hit still open is logged before the new one
            const std::string key = Handoff::decoderKey(lk.mode);
            const int mi = key.empty() ? -1 : scanModeIndex(key);
            if (mi >= 0 && !modeSelected(a, kModes[mi])) { if (a.engine.running()) a.engine.stop(); selectMode(a, kModes[mi].family, kModes[mi].subId); }
            a.freqMhz = lk.freqHz / 1e6;
            a.tune.centerHz = lk.freqHz;
            if (a.engine.running()) a.engine.retune(a.tune); else startReceiver(a);
            a.engine.primeIq(prerollForDecoder(S.ho.takePreroll(), lk.rateHz, lk.offHz, a.tune.sampleRate));
            startHit(a, lk);
            S.parkedAt = now; S.held = S.skip = false;
            const bool firstHere = S.book.find(lk.freqHz) == nullptr;
            S.book.seen(lk.freqHz, lk.mode, lk.proof, now);
            alertsOnProvenHit(a, lk.freqHz, lk.mode, firstHere);
            if (two == dect2::scan::TwoRadioAct::TuneMain) restartSweep(a);   // the sweep radio never stopped: its next pass starts now
        }
        return;
    }
    if (S.ho.state() == Handoff::Parked || S.ho.state() == Handoff::Hang) {
        bool sqOn = true, open = true, live = false; double step = 0;
        generalScanInfo(a, sqOn, open, live, step);
        const bool carrier = S.held || ((!sqOn || !live || open) && now - S.parkedAt < 600);   // no squelch to read: stay until Stop (10 min at most)
        if (carrier) if (huntvm::Row* r = S.book.find(S.ho.freqHz())) r->lastSec = now;
        Handoff::Act act = S.ho.tick(now, carrier);
        if (S.skip) { S.skip = false; S.ho.start(); act = Handoff::Resume; }
        if (S.ho.state() == Handoff::Hang && S.prevSt != Handoff::Hang) S.hangEnd = now + S.ho.hangSec;
        S.prevSt = S.ho.state();
        if (act == Handoff::Resume) {   // the hang is over: the radio goes back to the sweep, nothing to click
            finishHit();
            a.engine.stop();
            if (S.scanIdx == a.devIdx) { S.tune = a.tune; S.tune.sampleRate = S.radio.rateHz; S.tune.centerHz = S.fr.loHz; S.tune.bandwidthMhz = S.tune.sampleRate / 1e6; }
            begin(a);   // two radios: the sweep never stopped, and begin() does nothing while its worker runs
        }
    } else if (S.ho.state() == Handoff::Sweeping && !S.working.load() && !S.haveLock) {
        join();
        if (!S.th.joinable() && S.note.empty()) {
            if (S.prio.due(now)) { S.prio.visited(now); begin(a, &S.prioRange); }   // priority visit: the range counter does not move
            else { S.cur++; begin(a); }   // next range
        }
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
    if (ImGui::Button(run ? tr("Stop") : tr("Start"))) { if (run) stop(); else if (ok) ::start(a, std::vector<FreqRange>{r}, S.target, S.bwKhz); }
    ImGui::EndDisabled();
    for (const huntvm::Row& f : S.book.rows()) ImGui::Text("%s  %.4f MHz  %.0f s ago", f.proven ? f.mode.c_str() : (f.guess.empty() ? "unknown" : f.guess.c_str()), f.freqHz / 1e6, glfwGetTime() - f.lastSec);
    if (!S.note.empty()) { ImGui::SameLine(); ImGui::TextUnformatted(S.note.c_str()); }
    ImGui::EndPopup();
}

}  // namespace huntrun
