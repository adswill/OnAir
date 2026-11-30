// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Signal check card (4.9): "Check signal" on the mode's action row takes a short capture from the running receiver and opens this card
// under the row: the verdict (app/ui/signal_check_logic.h) with one fix button, and Details with the measurements. The capture, the analysis
// and the fixes are copied from the Reception Doctor (app/panels/doctor_ui.cpp), which is removed in a later step.
#include "../app.h"
#include "../ui/signal_check_logic.h"
#include "../ui/theme.h"
#include "dect2/doctor/reception_doctor.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <mutex>
#include <vector>

using namespace dect2;
namespace dr = dect2::doctor;
namespace sc = signalcheck;

namespace {

struct State {
    bool capturing = false, have = false, drops = false;
    std::vector<std::complex<float>> buf;
    size_t want = 0;
    double rate = 0;
    std::mutex mu;
    dr::Report rep;
    sc::Verdict verdict;
    std::string note;
};
State S;

void startCapture(App& a) {
    if (!a.engine.running()) { S.note = tr("Start the receiver first: the check looks at the live signal."); return; }
    std::lock_guard<std::mutex> l(S.mu);
    S.buf.clear(); S.have = false; S.note.clear();
    S.want = (size_t)std::clamp(a.tune.sampleRate * 0.25, 65536.0, 4.0e6);   // a quarter of a second
    S.buf.reserve(S.want);
    S.capturing = true;
    a.engine.setIqTap([](const std::complex<float>* x, size_t n, double rate) {
        std::lock_guard<std::mutex> l(S.mu);
        if (!S.capturing) return;
        S.rate = rate;
        const size_t take = std::min(n, S.want - S.buf.size());
        S.buf.insert(S.buf.end(), x, x + take);
    });
}

void analyse(App& a) {
    dr::Context c;
    {
        std::lock_guard<std::mutex> l(S.mu);
        c.rateHz = S.rate;
    }
    const DeviceInfo& d = a.devices[(size_t)a.devIdx];
    c.live = d.isRadio();
    c.modeBwHz = a.tune.signalBwMhz() * 1e6;
    c.modeOffsetHz = (a.freqMhz - radioCenterMhz(a)) * 1e6;
    if (d.isGeneric()) { c.gainDb = a.tune.gainDb; c.gainMaxDb = d.gainMaxDb; }
    else { c.gainDb = a.tune.lnaDb + a.tune.vgaDb + (a.tune.ampOn ? 14 : 0); c.gainMaxDb = 104; }
    const SampleLoss l = a.engine.sampleLoss();
    c.deliveredPct = l.deliveredPct;
    c.radioDrops = l.live && ((l.sinceRadioSec >= 0 && l.sinceRadioSec < 10) || (l.sinceSourceLostSec >= 0 && l.sinceSourceLostSec < 10));
    c.cpuDrops = l.live && l.sinceCpuSec >= 0 && l.sinceCpuSec < 10 && l.cpuCause == OverflowCause::Cpu;   // only when the CPU is the limit
    c.modeId = rateModeId(a);
    c.rfHz = a.freqMhz * 1e6;
    std::vector<std::complex<float>> x;
    { std::lock_guard<std::mutex> l2(S.mu); x.swap(S.buf); }
    S.rep = dr::diagnose(x.data(), x.size(), c);
    S.verdict = sc::signalVerdict(S.rep, false);
    S.drops = c.radioDrops || c.cpuDrops;
    S.have = true;
}

void lowerGain(App& a, double db) {
    const DeviceInfo& d = a.devices[(size_t)a.devIdx];
    if (d.isGeneric()) a.tune.gainDb = std::max(d.gainMinDb, a.tune.gainDb - db);
    else {   // HackRF: the VGA first (2 dB steps), then the LNA (8 dB steps), then the amp
        int left = (int)std::lround(db);
        const int v = std::min(left, a.tune.vgaDb - a.tune.vgaDb % 2); a.tune.vgaDb -= v; left -= v;
        while (left > 0 && a.tune.lnaDb >= 8) { a.tune.lnaDb -= 8; left -= 8; }
        if (left > 0 && a.tune.ampOn) a.tune.ampOn = false;
    }
}

void raiseGain(App& a, double db) {
    const DeviceInfo& d = a.devices[(size_t)a.devIdx];
    if (d.isGeneric()) a.tune.gainDb = std::min(d.gainMaxDb, a.tune.gainDb + db);
    else { a.tune.vgaDb = std::min(62, a.tune.vgaDb + (int)std::lround(db)); a.tune.vgaDb -= a.tune.vgaDb % 2; }   // the amp is the user's own switch
}

void retuneLive(App& a) {
    if (!a.engine.running()) return;
    a.tune.centerHz = settingsRetuneCentreHz(a);
    a.engine.retune(a.tune);
}

// the fix button's label and what it does; true when it was pressed
bool fixButton(App& a, const dr::Finding& f) {
    char b[160];
    switch (f.fix) {
    case dr::Fix::LowerGain:
        snprintf(b, sizeof b, tr("Lower gain by %.0f dB"), f.value);
        if (ImGui::SmallButton(b)) { lowerGain(a, f.value); retuneLive(a); return true; }
        break;
    case dr::Fix::RaiseGain:
        snprintf(b, sizeof b, tr("Raise gain by %.0f dB"), f.value);
        if (ImGui::SmallButton(b)) { raiseGain(a, f.value); retuneLive(a); return true; }
        break;
    case dr::Fix::ApplyOffset:
        snprintf(b, sizeof b, tr("Tune %+.1f kHz"), f.value / 1e3);
        if (ImGui::SmallButton(b)) { a.freqMhz += f.value / 1e6; retuneLive(a); return true; }
        break;
    case dr::Fix::WidenRate:
        snprintf(b, sizeof b, tr("Set sample rate to %.1f Msps"), f.value / 1e6);
        if (ImGui::SmallButton(b)) { chooseSampleRate(a, f.value); return true; }
        break;
    case dr::Fix::SwitchMode:
        snprintf(b, sizeof b, tr("Switch to %s"), f.modeId.c_str());
        if (ImGui::SmallButton(b)) { selectModeById(a, f.modeId); return true; }
        break;
    default: break;
    }
    return false;
}

} // namespace

void signalCheckStart(App& a) {
    a.signalCheckOpen = true;
    startCapture(a);
}

void signalCheckCard(App& a) {
    if (S.capturing) {   // finished when the buffer is full
        bool done;
        { std::lock_guard<std::mutex> l(S.mu); done = S.buf.size() >= S.want; }
        if (done) { a.engine.setIqTap(nullptr); { std::lock_guard<std::mutex> l(S.mu); S.capturing = false; } analyse(a); }
    }
    if (!a.signalCheckOpen) return;
    ImGui::PushID("##signalcheck");
    ImGui::Separator();
    ImGui::TextUnformatted(tr("Signal check"));
    ImGui::SameLine();
    ImGui::BeginDisabled(S.capturing);
    if (ImGui::SmallButton(S.have ? tr("Check again") : tr("Check"))) startCapture(a);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Close"))) {
        a.signalCheckOpen = false;
        if (S.capturing) {
            a.engine.setIqTap(nullptr);
            std::lock_guard<std::mutex> l(S.mu);
            S.capturing = false;
        }
        ImGui::PopID();
        return;
    }
    if (S.capturing) { ImGui::SameLine(); ImGui::TextDisabled("%s", tr("Listening...")); }
    if (!S.note.empty()) ImGui::TextColored(pal::warnAmber(), "%s", S.note.c_str());
    if (sc::showsCard({a.signalCheckOpen, S.have})) {
        const sc::Verdict& v = S.verdict;
        const ImVec4 col = v.tone == sc::Tone::Good ? pal::okGreen() : v.tone == sc::Tone::Warn ? pal::warnAmber() : pal::badRed();
        const char* glyph = v.tone == sc::Tone::Good ? "+" : v.tone == sc::Tone::Warn ? "~" : "x";   // the mark goes with the colour, never colour alone
        ImGui::TextColored(col, "[%s] %s", glyph, tr(v.word.c_str()));
        ImGui::SameLine();
        ImGui::TextUnformatted(tr(v.cause.c_str()));   // English from the core; shown as is when no translation exists
        if (v.fix != dr::Fix::None) {
            dr::Finding f;
            f.code = v.code; f.fix = v.fix; f.value = v.value; f.modeId = v.modeId; f.subId = v.subId;
            if (fixButton(a, f)) { S.have = false; S.note = tr("Applied. Press Check again to see if it helped."); }
        }
        if (ImGui::TreeNode(trw("Details"))) {
            const sc::Details d = sc::details(S.rep, S.drops);
            ImGui::Text("%s: %.1f dBFS   %s: %.2f   %s: %.2f %%", tr("level"), d.levelDbfs, tr("peak"), d.peak, tr("at full scale"), d.clipPct);
            ImGui::Text("%s: %.1f dBFS per bin   %s: %.1f dB", tr("noise floor"), d.floorDbfs, tr("strongest over floor"), d.overFloorDb);
            ImGui::Text("%s: %+.1f kHz, %.1f kHz", tr("offset and bandwidth"), d.offsetKhz, d.bwKhz);
            ImGui::Text("%s: %s", tr("drops"), d.drops ? tr("yes") : tr("no"));
            ImGui::Text("%s: %.1f dB   %s: %.1f dB", tr("DC spike"), d.dcDb, tr("image rejection"), d.imageRejDb);
            ImGui::TreePop();
        }
    }
    ImGui::PopID();
}
