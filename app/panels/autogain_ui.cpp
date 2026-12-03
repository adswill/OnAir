// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auto gain in the app (docs/AUTOGAIN.md): the "Auto gain" control on the gain row (Off / Auto / Optimise once / Safe start), the live meter
// strip (ADC headroom bar with a clip lamp, noise floor, plain-language warnings), the advanced popup (targets, limits, stages, metric, history
// graph, log, remembered gains, the radio's gain chain), and the glue that drives dect2::ag::AutoGainController (core/src/source/autogain.cpp)
// from the engine's spectrum, ADC statistics and the mode's telemetry.
//
// "Auto" is a.agcOn (so everything that turns the AGC off when the user touches a gain, the remote API's "agc", --agc, still works); Optimise
// once and Safe start run once and leave the result (with Undo). The amp and the antenna power are never switched unless the user allowed the
// amp in the popup ("Let auto gain switch the amp", saved per radio as before: agcamp.<radio>).
#include "../ui/kit/kit.h"
#include "../app.h"
#include "../ui/panel_layout.h"
#include "../ui/touch.h"
#include "../state/per_receiver.h"
#include "../state/receivers.h"
#include "dect2/source/autogain.h"
#include "dect2/source/gain_cal.h"
#include <cstdio>
#include <cmath>
#include <ctime>

using namespace dect2;
namespace ag = dect2::ag;

namespace {

// One user preference set, remembered gains and unit calibrations for the whole app; everything below it is per receiver (#450).
struct AgShared {
    ag::AgSettings set;
    ag::GainMemory mem;
    ag::GainCalStore cals;
    bool loaded = false;
};
AgShared& shared() { static AgShared s; return s; }

struct AgUi {
    ag::AutoGainController c;
    ag::AgSettings& set = shared().set;
    ag::GainMemory& mem = shared().mem;
    bool& loaded = shared().loaded;
    std::string ctx;                 // radio | mode | width | rate: a new one configures the controller afresh
    double ctxFreq = -1;
    ag::RadioProfile prof;
    ag::AgMode run = ag::AgMode::Off;    // the mode the controller runs now
    ag::AgMode oneShot = ag::AgMode::Off; // Optimise once / Safe start asked for (it ends by itself)
    // undo of the last one-shot
    bool undoable = false;
    ag::StagePlan undoPlan;
    TuneSettings undoTune;
    bool undoAgc = false;
    std::string result;
    double resultAt = -1e9;
    double lastClipAt = -1e9;
    bool popup = false;
    // the engine thread's GainMeter feed (drained once per frame; the last one is reused between 50 ms windows)
    ag::BlockStats mAdc; std::vector<float> mSpec; bool haveMeter = false;
    // per-unit gain-step calibration (docs/AUTOGAIN.md): the store per serial, the running calibrator
    ag::GainCalStore& cals = shared().cals;
    ag::GainCalibrator cal;
    bool calRun = false; TuneSettings calUndo; bool calUndoAgc = false; std::string calText;
    ag::StagePlan calStart;
    FILE* trace = nullptr; double traceAt = -1e9;
};
// A second receiver used to share this state with the first: every frame each one reconfigured the controller for its own radio, so gains
// (and retunes) alternated between the two and both ADC levels swung (#450). Keyed by receiver now.
AgUi& forRx(int rxId) { return perReceiver<AgUi, kMaxReceivers>(rxId); }
AgUi& S(const App& a) { return forRx(a.rxId); }

const char* kModeNames[] = {"Off", "Auto", "Optimise once", "Safe start"};
const char* kModeTips[] = {
    "The gain stays where you set it. The meters keep running.",
    "A slow continuous loop: keeps the ADC headroom the mode wants, cuts at once on an overload, raises the gain only while it buys sensitivity, "
    "holds still while a decoder is locked, undoes a step that made the decoder worse. Touching a gain control turns it off.",
    "Tries the gain range (and the stage splits) and keeps the gain with the best quality for this mode (MER / SNR while it locks, else the "
    "SNR in the channel) that does not overload or create intermodulation. About 15-40 s; Undo puts the old gain back.",
    "Starts at the lowest gain and ramps up until the noise floor rises (the antenna's noise is then above the radio's), stopping before "
    "the ADC clips or intermodulation appears. The safest first setting for an unknown antenna."};

std::string calKey(const DeviceInfo& d) { return d.serial.empty() ? d.name : d.serial; }
bool radioOk(const App& a) { return a.devIdx >= 0 && a.devIdx < (int)a.devices.size() && a.devices[(size_t)a.devIdx].isRadio() && !a.devices[(size_t)a.devIdx].gainIsDigital(); }
void loadSettings() {
    AgShared& s = shared();
    if (s.loaded) return;
    s.loaded = true;
    auto& p = plat::prefs();
    s.set.headroomDb = p.getD("ag.headroom", -1);
    s.set.maxGainDb = p.getD("ag.maxgain", 1e9);
    s.set.stepDb = p.getD("ag.step", 0);
    s.set.loopSpeed = p.getD("ag.speed", 1);
    s.set.settleSec = p.getD("ag.settle", 0.8);
    s.set.measureSec = p.getD("ag.measure", 1.2);
    s.set.safeRiseDb = p.getD("ag.saferise", -1);
    s.set.metric = (ag::Metric)p.getI("ag.metric", 0);
    s.set.imdProbeAuto = p.getB("ag.imdprobe", false);
    s.set.v2 = p.getB("ag.v2", true);
    s.mem.parse(p.getS("ag.mem", ""));
    s.cals.parse(p.getS("ag.cal", ""));
}
void saveSettings() {
    AgShared& s = shared();
    auto& p = plat::prefs();
    p.setD("ag.headroom", s.set.headroomDb);
    p.setD("ag.maxgain", s.set.maxGainDb);
    p.setD("ag.step", s.set.stepDb);
    p.setD("ag.speed", s.set.loopSpeed);
    p.setD("ag.settle", s.set.settleSec);
    p.setD("ag.measure", s.set.measureSec);
    p.setD("ag.saferise", s.set.safeRiseDb);
    p.setI("ag.metric", (long)s.set.metric);
    p.setB("ag.imdprobe", s.set.imdProbeAuto);
    p.setB("ag.v2", s.set.v2);
    p.setS("ag.mem", s.mem.serialise());
    p.setS("ag.cal", s.cals.serialise());
    p.flush();
}
std::string maskKey(const App& a) { return "ag.mask." + radioKeyOf(a.devices[(size_t)a.devIdx]); }

std::string memKey(const App& a) { return ag::GainMemory::key(radioKeyOf(a.devices[(size_t)a.devIdx]), engineStd(a), a.freqMhz); }

ag::AgInput input(App& a) {
    ag::AgInput in;
    in.now = ImGui::GetTime();
    AgUi& s = S(a);
    // the engine thread's meter (every sample, the radio's own rate; works with the window hidden); the display analyser only before it has data
    ag::BlockStats mb; std::vector<float> ms;
    int frames = 0;   // no new samples this frame: the spectrum is the one before
    if (a.engine.running() && a.engine.gainMeter().take(mb, ms)) { s.mAdc = mb; if (!ms.empty()) s.mSpec = ms; s.haveMeter = true; frames = a.engine.gainMeter().lastSpecFrames(); }
    if (s.haveMeter && !s.mSpec.empty()) {
        in.adc = s.mAdc;
        in.spectrum = &s.mSpec;
        in.spectrumFrames = frames;
        in.rateHz = a.engine.radioRate() > 0 ? a.engine.radioRate() : a.engine.sampleRate();
    } else {
        in.adc = ag::fromSignalStats(a.spec.stats);
        in.spectrum = &a.spec.dbfs;
        in.rateHz = a.engine.sampleRate() > 0 ? a.engine.sampleRate() : a.tune.sampleRate;
    }
    if (in.rateHz <= 0) in.rateHz = a.tune.sampleRate;
    in.chanBwHz = a.tune.signalBwMhz() * 1e6;
    in.offsetHz = (a.freqMhz - radioCenterMhz(a)) * 1e6;   // a mode tuned beside the DC spike listens off the centre
    in.q = ag::qualityFrom(a.rx);
    return in;
}

// the controller for the radio and mode in use (afresh when either changed)
void syncContext(App& a) {
    AgUi& s = S(a);
    loadSettings();
    const DeviceInfo& d = a.devices[(size_t)a.devIdx];
    const double fs = a.engine.sampleRate() > 0 ? a.engine.sampleRate() : a.tune.sampleRate;
    const std::string ctx = radioKeyOf(d) + "|" + std::to_string(engineStd(a)) + "|" + std::to_string((long)(a.tune.signalBwMhz() * 1e6)) + "|" + std::to_string((long)fs) + "|" + ag::bandIdFor(a.freqMhz * 1e6);
    s.set.ampAllowed = agcAmpAllowed(a);
    s.set.stageMask = (uint32_t)plat::prefs().getI(maskKey(a).c_str(), (long)0xffffffffL);
    if (ctx == s.ctx) { s.c.setSettings([&] { ag::AgSettings x = s.set; x.mode = s.run; return x; }()); return; }
    s.ctx = ctx;
    s.prof = ag::radioProfileFor(d);
    if (const ag::GainCal* gc = s.cals.find(calKey(d))) ag::applyCalibration(s.prof, *gc);   // this unit's measured steps instead of the table's
    ag::AgSettings x = s.set;
    x.mode = s.run;
    s.c.configure(s.prof, ag::modeTargetFor(engineStd(a), a.tune.signalBwMhz() * 1e6, fs, a.freqMhz * 1e6), x);
    if (s.run != ag::AgMode::Off) {
        const ag::StagePlan p = ag::planFromTune(s.prof, a.tune);
        s.c.start(ImGui::GetTime(), p.totalDb, p.ampOn, &p);
    }
    s.ctxFreq = a.freqMhz;
}

void startMode(App& a, ag::AgMode m) {
    AgUi& s = S(a);
    syncContext(a);
    if (s.run == ag::AgMode::Once || s.run == ag::AgMode::Safe) {   // a one-shot in progress: stopped, back to where it started
        if (s.c.active()) { ag::applyPlan(s.prof, s.c.startPlan(), a.tune); if (a.engine.running()) { a.tune.centerHz = settingsRetuneCentreHz(a); a.engine.retune(a.tune); } }
    }
    s.run = m;
    s.oneShot = (m == ag::AgMode::Once || m == ag::AgMode::Safe) ? m : ag::AgMode::Off;
    if (m == ag::AgMode::Once || m == ag::AgMode::Safe) {
        s.undoTune = a.tune; s.undoAgc = a.agcOn; s.undoable = false;
        a.agcOn = false;
    }
    ag::AgSettings x = s.set;
    x.mode = m;
    s.c.setSettings(x);
    if (m == ag::AgMode::Off) { s.c.stop(); return; }
    const ag::StagePlan p = ag::planFromTune(s.prof, a.tune);
    s.c.start(ImGui::GetTime(), p.totalDb, p.ampOn, &p);
    a.engine.log(std::string("auto gain: ") + ag::agModeName(m) + " on " + s.prof.name + " (" + ag::modeKindName(s.c.target().kind) + ")");
}

void applyCmd(App& a, const ag::AgCommand& cmd) {
    AgUi& s = S(a);
    const bool ampBefore = a.tune.ampOn;
    ag::applyPlan(s.prof, cmd.plan, a.tune);
    if (!s.set.ampAllowed) a.tune.ampOn = ampBefore;   // never the controller's to switch without permission (belt and braces)
}

void drawHeadroomBar(App& a, float w) {
    AgUi& s = S(a);
    const ag::AgMeters& m = s.c.meters();
    if (kit::dialsOn()) {   // the headroom dial: full scale at the right, the target as a mark; the clip lamp stays a lamp after it
        const double tgt = s.set.v2 ? s.c.target().minHeadroomDb : s.c.headroomTarget();
        const double head = m.valid ? std::max(0.0, std::min(48.0, m.headroomDb)) : 48;
        kit::DialSpec d; d.dim = !m.valid; d.mark = (float)(1.0 - std::min(48.0, tgt) / 48.0);
        d.warnAt = (float)(1.0 - (tgt - 3) / 48.0); d.errorAt = (float)(1.0 - 1.0 / 48.0);
        char tx[32]; snprintf(tx, sizeof tx, "%.0f dB", m.headroomDb);
        if (m.valid) d.text = tx;
        kit::dial("##aghd", (float)(1.0 - head / 48.0), ImVec2(std::min(w, 150 * gUi), 0), d);
        if (m.clipping) s.lastClipAt = ImGui::GetTime();
        const bool lamp = ImGui::GetTime() - s.lastClipAt < 2.0;
        ImGui::SameLine(0, 6 * gUi);
        ImGui::TextColored(lamp ? pal::badRed() : pal::grey(0.5f), "%s", lamp ? tr("CLIP") : "  ");
        ImGui::SameLine(0, 6 * gUi);
        return;
    }
    const float h = ImGui::GetFrameHeight() * 0.62f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##aghb", ImVec2(w, ImGui::GetFrameHeight()));
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float y0 = p.y + (ImGui::GetFrameHeight() - h) * 0.5f;
    dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + w, y0 + h), ImGui::GetColorU32(ImGuiCol_FrameBg), 3);
    // level: full scale at the right; 0..48 dB below it
    const double tgt = s.set.v2 ? s.c.target().minHeadroomDb : s.c.headroomTarget();   // v2: the headroom floor
    const double head = m.valid ? std::max(0.0, std::min(48.0, m.headroomDb)) : 48;
    const float fill = (float)(1.0 - head / 48.0);
    const ImVec4 col = m.clipping ? pal::badRed() : head < tgt - 3 ? pal::warnAmber() : head > tgt + 18 ? ImVec4(0.45f, 0.6f, 0.85f, 1) : pal::okGreen();
    dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + w * fill, y0 + h), ImGui::ColorConvertFloat4ToU32(col), 3);
    // the target mark
    const float tx = p.x + w * (float)(1.0 - std::min(48.0, tgt) / 48.0);
    dl->AddLine(ImVec2(tx, y0 - 2), ImVec2(tx, y0 + h + 2), ImGui::GetColorU32(ImGuiCol_Text), 1.5f);
    // the clip lamp, held for 2 s
    if (m.clipping) s.lastClipAt = ImGui::GetTime();
    const bool lamp = ImGui::GetTime() - s.lastClipAt < 2.0;
    const float r = h * 0.45f;
    dl->AddCircleFilled(ImVec2(p.x + w + r + 4, y0 + h * 0.5f), r, lamp ? ImGui::ColorConvertFloat4ToU32(pal::badRed()) : ImGui::GetColorU32(ImGuiCol_FrameBg));
    ImGui::SameLine(0, 2 * r + 8);
    if (hov) {
        ImGui::BeginTooltip();
        ImGui::Text(tr("ADC headroom %.1f dB (target %.0f dB): the robust peak is that far below full scale"), m.headroomDb, tgt);
        ImGui::Text(tr("Peak %.1f dBFS, rms %.1f dBFS, crest %.1f dB, clipped %.3f %%"), m.peakDbfs, m.rmsDbfs, m.crestDb, m.clipFraction * 100);
        if (m.floorValid) ImGui::Text(tr("Noise floor %.1f dBFS per bin, %.1f dB over the ADC's own noise; channel SNR %.1f dB"), m.floorDbfs, m.adcMarginDb, m.chanSnrDb);
        if (m.overloads) ImGui::Text(tr("Overloads: %d"), m.overloads);
        ImGui::TextDisabled("%s", tr("Red lamp: the ADC clipped in the last 2 s"));
        ImGui::EndTooltip();
    }
}

void historyGraph(App& a, float w, float h) {
    AgUi& s = S(a);
    const auto& hs = s.c.history();
    if (hs.size() < 2) { ImGui::TextDisabled("%s", tr("(no history yet)")); return; }
    std::vector<float> g, m;
    const size_t n = std::min<size_t>(hs.size(), 600);
    for (size_t i = hs.size() - n; i < hs.size(); i++) { g.push_back((float)hs[i].gainDb); m.push_back(hs[i].metricValid ? (float)hs[i].metric : NAN); }
    float lo = 1e9f, hi = -1e9f;
    for (float v : g) { lo = std::min(lo, v); hi = std::max(hi, v); }
    char ov[64];
    snprintf(ov, sizeof ov, "gain %.1f dB", g.back());
    ImGui::PlotLines("##aggain", g.data(), (int)g.size(), 0, ov, lo - 3, hi + 3, ImVec2(w, h));
    float ml = 1e9f, mh = -1e9f;
    bool any = false;
    for (float v : m) if (std::isfinite(v)) { ml = std::min(ml, v); mh = std::max(mh, v); any = true; }
    if (any) {
        for (auto& v : m) if (!std::isfinite(v)) v = ml;
        snprintf(ov, sizeof ov, "%s %.1f", ag::metricName(s.c.usedMetric() == ag::Metric::Auto ? s.c.target().metric : s.c.usedMetric()), m.back());
        ImGui::PlotLines("##agmetric", m.data(), (int)m.size(), 0, ov, ml - 2, mh + 2, ImVec2(w, h));
    }
}

void advancedPopup(App& a, bool running) {
    AgUi& s = S(a);
    if (!ImGui::BeginPopup("##agadv")) return;
    bool changed = false;
    const ag::RadioProfile& r = s.prof;
    ImGui::TextColored(pal::heading(), "%s", tr("Auto gain"));
    ImGui::SameLine();
    ImGui::TextDisabled("%s, %s", r.name.c_str(), ag::modeKindName(s.c.target().kind));
    ImGui::PushTextWrapPos(460 * gUi);
    ImGui::TextDisabled("%s", s.c.target().why);
    ImGui::TextDisabled(tr("Now: %s, %s, %.1f dB"), ag::agModeName(s.run), ag::phaseName(s.c.phase()), s.c.current().totalDb);
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    // the one-shot runs (they end by themselves; they need a running radio)
    ImGui::TextDisabled("%s", tr("Advanced"));
    for (int i = 2; i < 4; i++) {
        const bool on = i == 2 ? s.oneShot == ag::AgMode::Once : s.oneShot == ag::AgMode::Safe;
        ImGui::BeginDisabled(!running);
        if (ImGui::Selectable(tr(kModeNames[i]), on)) { startMode(a, i == 2 ? ag::AgMode::Once : ag::AgMode::Safe); savePrefs(a); }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr(kModeTips[i]));
    }
    ImGui::Separator();
    // targets and limits
    bool own = s.set.headroomDb >= 0;
    if (ImGui::Checkbox(tr("My own headroom target"), &own)) { s.set.headroomDb = own ? s.c.target().headroomDb : -1; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("Off: the mode's own (%.0f dB). How far the signal's peaks stay below the ADC's full scale."), s.c.target().headroomDb);
    if (own) { ImGui::SameLine(); ImGui::SetNextItemWidth(160 * gUi); float v = (float)s.set.headroomDb; if (ImGui::SliderFloat("##aghr", &v, 1, 30, "%.0f dB")) { s.set.headroomDb = v; changed = true; } }
    {
        const float lo = (float)r.minTotal(false), hi = (float)r.maxTotal(a.tune.ampOn);
        float v = (float)std::min(s.set.maxGainDb, (double)hi);
        ImGui::SetNextItemWidth(200 * gUi);
        if (ImGui::SliderFloat(tr("Max gain"), &v, lo, hi, "%.0f dB")) { s.set.maxGainDb = v >= hi - 0.01f ? 1e9 : v; changed = true; }
        float st = (float)s.set.stepDb;
        ImGui::SetNextItemWidth(200 * gUi);
        if (ImGui::SliderFloat(tr("Step size"), &st, 0, 12, st <= 0 ? "auto" : "%.0f dB")) { s.set.stepDb = st < 0.5f ? 0 : std::round(st); changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Optimise once: the spacing of the sweep (auto: about 10 steps over the range). Safe start: the ramp's step (auto: 3 dB)."));
        float sp = (float)s.set.loopSpeed;
        ImGui::SetNextItemWidth(200 * gUi);
        if (ImGui::SliderFloat(tr("Loop speed"), &sp, 0.25f, 4.f, "%.2fx", ImGuiSliderFlags_Logarithmic)) { s.set.loopSpeed = sp; changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("How quickly Auto reacts (hold and settle times are divided by it). Overloads are always acted on at once."));
        float se = (float)s.set.settleSec, me = (float)s.set.measureSec;
        ImGui::SetNextItemWidth(200 * gUi);
        if (ImGui::SliderFloat(tr("Settle time"), &se, 0.2f, 4.f, "%.1f s")) { s.set.settleSec = se; changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("Wait after each change before measuring, on top of the radio's own %.2f s (a decoder needs time to re-lock)."), r.settleSec);
        ImGui::SetNextItemWidth(200 * gUi);
        if (ImGui::SliderFloat(tr("Measure time"), &me, 0.3f, 6.f, "%.1f s")) { s.set.measureSec = me; changed = true; }
        bool ownRise = s.set.safeRiseDb >= 0;
        if (ImGui::Checkbox(tr("My own Safe start rise"), &ownRise)) { s.set.safeRiseDb = ownRise ? s.c.target().floorRiseDb : -1; changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("Safe start ramps up from the lowest gain until the noise floor has risen this much (the mode's: %.0f dB): the antenna's noise is then above the radio's."), s.c.target().floorRiseDb);
        if (ownRise) { ImGui::SameLine(); ImGui::SetNextItemWidth(140 * gUi); float v = (float)s.set.safeRiseDb; if (ImGui::SliderFloat("##agrise", &v, 1, 15, "%.0f dB")) { s.set.safeRiseDb = v; changed = true; } }
    }
    {
        static const char* kMetrics[] = {"Auto (the mode's)", "MER", "SNR", "BER", "Lock", "Channel SNR", "Sensitivity", "Headroom"};
        int m = (int)s.set.metric;
        ImGui::SetNextItemWidth(200 * gUi);
        if (ImGui::Combo(tr("Quality metric"), &m, kMetrics, 8)) { s.set.metric = (ag::Metric)m; changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("What Optimise once maximises. The mode's: %s. A decoder number (MER / SNR / BER / lock) is used only while it locks; else the channel SNR from the spectrum."), ag::metricName(s.c.target().metric));
    }
    if (ImGui::Checkbox(tr("Auto v2: climb the measured SNR / decoder quality (off: the old headroom loop)"), &s.set.v2)) changed = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Auto v2 tries a neighbouring gain now and then and keeps it when the decoder (or the SNR in the channel) gets better, with no clipping, headroom floor and no intermodulation. The old loop holds a fixed headroom."));
    if (ImGui::Checkbox(tr("Auto also checks for intermodulation (a short +3 dB step now and then)"), &s.set.imdProbeAuto)) changed = true;
    {   // one switch for the three clean-ups that go with a good gain: the DC spike, IQ imbalance and the radio's own spurs (each is also its own switch)
        bool on = a.engine.iqFix().dc.load() && a.engine.iqFix().iq.load() && a.engine.spurNotch();
        if (ImGui::Checkbox(tr("Clean the input: DC spike, IQ imbalance and the radio's own spurs"), &on)) {
            a.engine.iqFix().dc = on; a.engine.iqFix().iq = on; a.engine.setSpurNotch(on); savePrefs(a);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Measured from the signal itself, never the wanted channel: the DC spike and the IQ mirror image are skipped in the modes they would harm, and a spur inside the channel is cut only when it stays at the same place of the baseband after a retune (a real signal moves with the tuner)."));
        const int lines = a.engine.spurNotchLines();
        if (a.engine.spurNotch() && lines > 0) { char b[96]; snprintf(b, sizeof b, tr("%d spur(s) cut"), lines); ImGui::SameLine(); ImGui::TextDisabled("%s", b); }
    }
    ImGui::Spacing();
    notchPanel(a);
    ImGui::Separator();
    // stages
    ImGui::TextDisabled("%s", tr("Stages it may adjust"));
    uint32_t mask = s.set.stageMask;
    for (size_t i = 0; i < r.stages.size(); i++) {
        const ag::GainStage& st = r.stages[i];
        char lbl[96];
        const double now = i < s.c.current().db.size() ? s.c.current().db[i] : 0;
        if (st.userOnly) {
            if (agcAmpSwitchable(a)) {
                bool allow = agcAmpAllowed(a);
                if (ImGui::Checkbox(tr("Let auto gain switch the amp (default off)"), &allow)) {
                    a.agcAmpAllow = allow;
                    plat::prefs().setI(("agcamp." + radioKeyOf(a.devices[(size_t)a.devIdx])).c_str(), allow ? 1 : 0);
                    plat::prefs().flush();
                    a.agc.setAmpAllowed(allow);
                    changed = true;
                }
                if (allow) { ImGui::SameLine(); ImGui::TextColored(pal::warnAmber(), "(!) %s", tr("can be damaged by strong signals")); }
            } else ImGui::TextDisabled(tr("%s: only you switch it"), st.label.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", (st.note + (r.ampNote.empty() ? "" : "\n" + r.ampNote)).c_str());
            continue;
        }
        if (!st.settable) {
            ImGui::BulletText(tr("%s (set by the driver)"), st.label.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", st.note.c_str());
            continue;
        }
        snprintf(lbl, sizeof lbl, "%s  %.1f dB (%g..%g)##agst%zu", st.label.c_str(), now, st.minDb(), st.maxDb(), i);
        bool on = (mask & (1u << i)) != 0;
        if (ImGui::Checkbox(lbl, &on)) {
            mask = on ? (mask | (1u << i)) : (mask & ~(1u << i));
            if (mask == 0) mask = 1u << i;   // something must stay adjustable
            s.set.stageMask = mask;
            plat::prefs().setI(maskKey(a).c_str(), (long)mask);
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s", st.note.c_str(), st.reduction ? "\n(the driver counts it as a reduction; shown as gain)" : "");
    }
    if (!r.notes.empty()) { ImGui::PushTextWrapPos(460 * gUi); ImGui::TextDisabled("%s", r.notes.c_str()); ImGui::PopTextWrapPos(); }
    ImGui::Separator();
    ImGui::TextDisabled("%s", tr("History (gain, quality)"));
    historyGraph(a, 440 * gUi, 46 * gUi);
    if (ImGui::TreeNode(trw("Changes"))) {
        ImGui::BeginChild("##aglog", ImVec2(440 * gUi, 140 * gUi), true);
        const auto& lg = s.c.log();
        const double t = ImGui::GetTime();
        for (size_t i = lg.size(); i-- > 0 && lg.size() - i <= 60;) ImGui::Text("-%5.0fs  %5.1f > %5.1f dB  %s", t - lg[i].t, lg[i].fromDb, lg[i].toDb, lg[i].why.c_str());
        ImGui::EndChild();
        ImGui::TreePop();
    }
    if (ImGui::TreeNode(trw("Gain steps of this unit"))) {
        const std::string ck = calKey(a.devices[(size_t)a.devIdx]);
        const ag::GainCal* gc = s.cals.find(ck);
        ImGui::PushTextWrapPos(460 * gUi);
        ImGui::TextDisabled("%s", tr("The tables hold typical gain steps; a real tuner differs by several dB from unit to unit. This steps through every gain once (about 30 s, antenna disconnected or any steady noise), measures the real steps and keeps them for this unit. It also tells you when the gain control does not work."));
        ImGui::PopTextWrapPos();
        if (s.calRun) {
            ImGui::ProgressBar((float)s.cal.progress(), ImVec2(260 * gUi, 0));
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Cancel"))) { s.calRun = false; ag::AgCommand rc; rc.plan = s.calStart; applyCmd(a, rc); }
        } else {
            ImGui::BeginDisabled(!a.engine.running() || s.prof.singleControl() == false);
            if (ImGui::Button(tr("Measure my gain steps"))) {
                s.calStart = ag::planFromTune(s.prof, a.tune);
                s.cal.begin(s.prof, ck, ImGui::GetTime(), a.freqMhz * 1e6);
                s.calRun = !s.cal.done();
                s.calText.clear();
            }
            ImGui::EndDisabled();
            if (gc) {
                ImGui::SameLine();
                if (ImGui::SmallButton(tr("Forget"))) { s.cals.forget(ck); saveSettings(); s.ctx.clear(); }
                ImGui::TextDisabled(tr("Calibrated: %d steps, largest difference from the table %.1f dB"), (int)gc->nominal.size(), gc->worstStepErrDb);
                for (const auto& f : gc->flags) ImGui::TextColored(pal::warnAmber(), "(!) %s", f.c_str());
            }
            if (!s.calText.empty()) ImGui::TextWrapped("%s", s.calText.c_str());
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode(trw("Remembered gains"))) {
        const std::string rk = radioKeyOf(a.devices[(size_t)a.devIdx]) + "|";
        std::string forget;
        for (const auto& kv : s.mem.entries()) {
            if (kv.first.compare(0, rk.size(), rk) != 0) continue;
            ImGui::Text(tr("mode %s, from %s MHz: %.1f dB (%s %.1f)"), kv.first.substr(rk.size(), kv.first.find('|', rk.size()) - rk.size()).c_str(),
                        kv.first.substr(kv.first.rfind('|') + 1).c_str(), kv.second.plan.totalDb, kv.second.metricName.c_str(), kv.second.metric);
            ImGui::SameLine();
            ImGui::PushID(kv.first.c_str());
            if (ImGui::SmallButton(tr("Forget"))) forget = kv.first;
            ImGui::PopID();
        }
        if (!forget.empty()) { s.mem.forget(forget); changed = true; }
        if (const ag::GainMemoryEntry* e = s.mem.find(memKey(a))) {
            char b[96];
            snprintf(b, sizeof b, "%s (%.1f dB)", tr("Use the remembered gain"), e->plan.totalDb);
            if (ImGui::Button(b)) {
                ag::AgCommand cmd; cmd.plan = e->plan;
                if (cmd.plan.db.size() != s.prof.stages.size()) cmd.plan = ag::planStages(s.prof, e->plan.totalDb, s.c.target().policy, s.set.stageMask, {}, a.tune.ampOn);
                cmd.plan.ampOn = a.tune.ampOn;
                a.agcOn = false;
                applyCmd(a, cmd);
                if (a.engine.running()) { a.tune.centerHz = settingsRetuneCentreHz(a); a.engine.retune(a.tune); }
                savePrefs(a);
            }
        }
        ImGui::TreePop();
    }
    if (changed) { saveSettings(); ag::AgSettings x = s.set; x.mode = s.run; s.c.setSettings(x); }
    ImGui::EndPopup();
}

void gear() {
    const float sz = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##aggear", ImVec2(sz, sz))) ImGui::OpenPopup("##agadv");
    const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(hov ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const ImVec2 c(p.x + sz * 0.5f, p.y + sz * 0.5f);
    const float r = sz * 0.22f, t = std::max(1.5f, sz * 0.09f);
    for (int i = 0; i < 8; i++) {
        const float an = (float)i * 0.7853982f;
        dl->AddLine(ImVec2(c.x + std::cos(an) * r, c.y + std::sin(an) * r), ImVec2(c.x + std::cos(an) * r * 1.62f, c.y + std::sin(an) * r * 1.62f), col, t * 1.3f);
    }
    dl->AddCircle(c, r, col, 16, t);
    if (hov) ImGui::SetTooltip("%s", tr("Auto gain settings: targets, limits, stages, history, remembered gains"));
    ImGui::SetNextWindowPos(ImVec2(p.x, p.y + sz + 2 * gUi), ImGuiCond_Appearing);
}

} // namespace

const char* adcOverloadAdvice(const App& a, const char* byHand) {
    const bool dev = a.devIdx >= 0 && a.devIdx < (int)a.devices.size();
    if (dev && a.devices[(size_t)a.devIdx].gainIsDigital()) return N_("reduce the gain");
    return a.agcOn ? N_("AGC is lowering the gain") : byHand;
}


// ------------------------------------------------------------------------------------------------------------------------------ the API
void autogainSetTrace(const char* path) {
    AgUi& s = forRx(1);   // the debug trace follows the first receiver
    if (s.trace) { fclose(s.trace); s.trace = nullptr; }
    if (!path || !*path) return;
    s.trace = fopen(path, "w");
    if (s.trace) { fprintf(s.trace, "%s\n", ag::AutoGainController::traceHeader()); fflush(s.trace); }
}

bool autogainStep(App& a) {
    AgUi& s = S(a);
    bool forced = false;
    if (!radioOk(a) || !a.engine.running()) {
        if (s.oneShot != ag::AgMode::Off) { s.oneShot = ag::AgMode::Off; s.run = ag::AgMode::Off; s.c.stop(); }
        return false;
    }
    // what should run: Auto follows a.agcOn (turned off by a manual gain change); a one-shot until it ends
    ag::AgMode want = s.oneShot != ag::AgMode::Off ? s.oneShot : a.agcOn ? ag::AgMode::Auto : ag::AgMode::Off;
    if (a.dir.state() == DirectionFinder::State::Measuring || a.sweep.active() || s.calRun) want = ag::AgMode::Off;   // the gain must stay put
    syncContext(a);
    if (want != s.run) {
        if (want == ag::AgMode::Off) { s.run = ag::AgMode::Off; s.c.stop(); }
        else startMode(a, want);
    }
    if (std::fabs(a.freqMhz - s.ctxFreq) > 1e-9 && ag::retuneNeedsSearch((a.freqMhz - s.ctxFreq) * 1e6, a.engine.radioRate() > 0 ? a.engine.radioRate() : a.tune.sampleRate, false)) {   // a retune that matters (a VFO step inside the span changes nothing the radio sees): Auto acquires afresh; a one-shot is cancelled (it measured another channel)
        s.ctxFreq = a.freqMhz;
        if (s.run == ag::AgMode::Auto) {
            // the gain remembered for this radio, mode and band is applied at once (no search); otherwise the quick search runs
            const ag::GainMemoryEntry* me = s.mem.entries().count(memKey(a)) ? &s.mem.entries().at(memKey(a)) : nullptr;
            if (me && (!me->plan.ampOn || s.set.ampAllowed) && me->plan.db.size() == s.prof.stages.size()) {
                ag::AgCommand rc; rc.plan = me->plan; rc.why = "remembered gain for this band";
                applyCmd(a, rc);
                const ag::StagePlan p = ag::planFromTune(s.prof, a.tune);
                s.c.start(ImGui::GetTime(), p.totalDb, p.ampOn, &p);
                s.c.setPrior(p);   // a prior, not a skip: another antenna, place or hour changes what is best (+/-9 dB search around it)
                a.engine.log("auto gain: remembered gain for this band");
                forced = true;
            } else { const ag::StagePlan p = ag::planFromTune(s.prof, a.tune); s.c.start(ImGui::GetTime(), p.totalDb, p.ampOn, &p); }
        }
        else if (s.oneShot != ag::AgMode::Off) { startMode(a, ag::AgMode::Off); a.agcOn = s.undoAgc; s.result = "stopped: the frequency changed"; s.resultAt = ImGui::GetTime(); }
    }
    if (s.calRun) {   // "Measure my gain steps": step through the radio's gains while the noise is steady, then put the gain back
        ag::AgCommand cc;
        if (s.cal.tick(input(a), cc)) { applyCmd(a, cc); return true; }
        if (s.cal.done()) {
            const ag::GainCal& r = s.cal.result();
            s.calText = s.cal.text();
            for (const auto& f : r.flags) s.calText += "\n(!) " + f;
            if (r.valid()) { s.cals.put(r); saveSettings(); s.ctx.clear(); }   // the controller is configured afresh with the measured steps
            ag::AgCommand rc; rc.plan = s.calStart; rc.why = "calibration done";
            applyCmd(a, rc);
            s.calRun = false;
            a.engine.log("auto gain: gain-step calibration: " + s.cal.text());
            return true;
        }
        return false;
    }
    if (std::fabs(a.freqMhz - s.ctxFreq) > 1e-9) s.ctxFreq = a.freqMhz;   // the small step inside the span (above): noted, no search
    ag::AgCommand cmd;
    const bool ch = s.c.tick(input(a), cmd);
    if (ch) applyCmd(a, cmd);
    if (s.run == ag::AgMode::Auto && s.c.takeBracketDone()) {   // the quick search's result is remembered for this radio, mode and band
        ag::GainMemoryEntry e;
        e.plan = s.c.current(); e.metric = s.c.bestMetric(); e.metricName = "quick search"; e.when = (int64_t)time(nullptr);
        s.mem.put(memKey(a), e);
        saveSettings();
    }
    // a one-shot that finished: the result, undo, memory
    if (s.oneShot != ag::AgMode::Off && !s.c.active()) {
        s.result = s.c.resultText();
        s.resultAt = ImGui::GetTime();
        s.undoable = s.c.phase() == ag::Phase::Done && !(s.c.current() == s.c.startPlan());
        if (s.c.phase() == ag::Phase::Done && s.c.usedMetric() != ag::Metric::Auto) {
            ag::GainMemoryEntry e;
            e.plan = s.c.current(); e.metric = s.c.bestMetric(); e.metricName = ag::metricName(s.c.usedMetric()); e.when = (int64_t)time(nullptr);
            s.mem.put(memKey(a), e);
            saveSettings();
        }
        a.engine.log("auto gain: " + std::string(ag::agModeName(s.oneShot)) + ": " + s.result);
        s.oneShot = ag::AgMode::Off;
        s.run = ag::AgMode::Off;
        a.agcOn = s.undoAgc;   // Auto goes on again if it was on (it starts from the result)
    }
    if (ch && s.run == ag::AgMode::Auto && cmd.why.compare(0, 5, "probe") != 0) a.engine.log("auto gain: " + cmd.why);
    if (s.trace && s.run == ag::AgMode::Auto && ImGui::GetTime() - s.traceAt >= 1.0) { s.traceAt = ImGui::GetTime(); fprintf(s.trace, "%s\n", s.c.traceLine(ImGui::GetTime()).c_str()); fflush(s.trace); }
    return ch || forced;
}

void autogainMeterOnly(App& a) {   // Off: the meters still run
    AgUi& s = S(a);
    if (!radioOk(a) || !a.engine.running() || s.run != ag::AgMode::Off) return;
    syncContext(a);
    ag::AgCommand cmd;
    s.c.tick(input(a), cmd);
}

bool manualStageControls(App& a, bool vertical) {
    if (a.devIdx < 0 || a.devIdx >= (int)a.devices.size()) return false;
    const DeviceInfo& d = a.devices[(size_t)a.devIdx];
    // the profile of this radio, rebuilt only when another radio (or another list of its settings) is selected
    static std::string key;
    static ag::RadioProfile prof;
    const std::string k = d.name + "|" + d.board + "|" + std::to_string(d.settings.size());
    if (k != key) { key = k; prof = ag::radioProfileFor(d); }
    const std::vector<int> stages = ag::manualStages(prof);
    if (stages.empty()) return false;
    bool changed = false;
    ImGui::PushID("manualstages");
    panel::subHeading(tr("Stages"));
    for (int i : stages) {
        const ag::GainStage& st = prof.stages[(size_t)i];
        if (st.steps.empty()) continue;
        ImGui::PushID(i);
        const float w = panel::rowLabel(st.label.c_str(), st.note.empty() ? nullptr : st.note.c_str());
        ImGui::SetNextItemWidth(touch::on() ? -FLT_MIN : w);
        double v = 0;
        const bool by = ag::manualStageValue(prof, i, a.tune, v);
        int idx = by ? st.indexOf(v) : 0;
        char fmt[48];
        if (by) snprintf(fmt, sizeof fmt, "%g dB", st.steps[(size_t)idx]); else snprintf(fmt, sizeof fmt, "%s", tr("follows overall"));
        if (ImGui::SliderInt("##st", &idx, 0, (int)st.steps.size() - 1, fmt, ImGuiSliderFlags_NoInput)) {
            ag::setManualStage(prof, i, st.steps[(size_t)std::max(0, std::min(idx, (int)st.steps.size() - 1))], a.tune);
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            std::string tip = st.note.empty() ? st.label : st.note;
            tip += "\n\n";
            tip += tr("Steps (dB):");
            tip += " ";
            for (size_t j = 0; j < st.steps.size() && j < 40; j++) { char b[24]; snprintf(b, sizeof b, "%s%g", j ? ", " : "", st.steps[j]); tip += b; }
            if (st.steps.size() > 40) tip += " ...";
            tip += "\n";
            tip += tr("Set by hand it replaces what the overall gain gives this stage. Touching it turns Auto gain off.");
            ImGui::SetTooltip("%s", tip.c_str());
        }
        ImGui::PopID();
    }
    ImGui::BeginDisabled(!ag::anyManualStage(prof, a.tune));
    if (ImGui::SmallButton(tr("Reset to overall gain"))) {
        ag::resetManualStages(prof, a.tune);
        changed = true;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Every stage follows the overall gain again."));
    ImGui::PopID();
    if (changed) saveRadioSettings(a);   // remembered with this radio
    return changed;
}

void autogainControl(App& a, bool vertical, bool running) {
    AgUi& s = S(a);
    loadSettings();
    int cur = !radioOk(a) ? 0 : s.oneShot == ag::AgMode::Once ? 2 : s.oneShot == ag::AgMode::Safe ? 3 : a.agcOn ? 1 : 0;
    ImGui::AlignTextToFramePadding();
    if (vertical) {   // the label column of the gain rows; the box fills the row up to the settings cog
        const float w = panel::rowLabel(tr("Auto gain"));
        ImGui::SetNextItemWidth(std::max(80.f * gUi, w - ImGui::GetFrameHeight() - 4 * gUi));
    } else {
        ImGui::TextDisabled("%s", tr("Auto gain"));
        ImGui::SameLine(0, 4 * gUi);
        ImGui::SetNextItemWidth(120 * gUi);
    }
    ImGui::BeginDisabled(!radioOk(a));
    if (ImGui::BeginCombo("##agmode", tr(kModeNames[cur]))) {   // Off / Auto; Optimise once and Safe start are in the gear popup under Advanced
        for (int i = 0; i < 2; i++) {
            if (ImGui::Selectable(tr(kModeNames[i]), i == cur)) {
                if (i == 0) { if (s.oneShot != ag::AgMode::Off) startMode(a, ag::AgMode::Off); a.agcOn = false; agcReset(a); }
                else { if (s.oneShot != ag::AgMode::Off) startMode(a, ag::AgMode::Off); a.agcOn = true; agcReset(a); }
                savePrefs(a);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr(kModeTips[i]));
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 4 * gUi);
    gear();
    if (radioOk(a)) { syncContext(a); advancedPopup(a, running); }
    if (s.oneShot != ag::AgMode::Off && s.c.active()) {
        ImGui::SameLine(0, 6 * gUi);
        char ov[48];
        snprintf(ov, sizeof ov, "%.0f dB", s.c.current().totalDb);
        ImGui::ProgressBar((float)s.c.progress(), ImVec2(80 * gUi, 0), ov);
        ImGui::SameLine(0, 4 * gUi);
        if (ImGui::Button(tr("Stop"))) { startMode(a, ag::AgMode::Off); a.agcOn = s.undoAgc; s.result = "stopped: the gain was put back"; s.resultAt = ImGui::GetTime(); }
    } else if (s.undoable) {
        sameLineIf(ImGui::CalcTextSize(tr("Undo gain")).x + 2.f * ImGui::GetStyle().FramePadding.x, 6 * gUi);
        if (ImGui::Button(tr("Undo gain"))) {
            a.tune.lnaDb = s.undoTune.lnaDb; a.tune.vgaDb = s.undoTune.vgaDb; a.tune.gainDb = s.undoTune.gainDb; a.tune.radio = s.undoTune.radio;
            a.agcOn = s.undoAgc; agcReset(a);
            if (a.engine.running()) { a.tune.centerHz = settingsRetuneCentreHz(a); a.engine.retune(a.tune); }
            s.undoable = false;
            savePrefs(a);
            a.engine.log("auto gain: undone");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Back to the gain from before the last Optimise once / Safe start"));
    }
}

void autogainMeters(App& a) {
    AgUi& s = S(a);
    if (!radioOk(a) || !a.engine.running()) return;
    const ag::AgMeters& m = s.c.meters();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("ADC"));
    ImGui::SameLine(0, 4 * gUi);
    drawHeadroomBar(a, 110 * gUi);
    if (m.valid) {
        ImGui::SameLine(0, 6 * gUi);
        ImGui::TextDisabled(tr("%.0f dB headroom"), m.headroomDb);
        if (m.floorValid) {
            ImGui::SameLine(0, 8 * gUi);
            ImGui::TextDisabled(tr("floor %+.0f dB over ADC"), m.adcMarginDb);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("The noise floor is %.1f dB above the ADC's own noise (%.1f dBFS per bin). Below about %.0f dB more gain buys sensitivity; far above it, gain only costs headroom."),
                                                          m.adcMarginDb, m.floorDbfs, s.c.target().marginGoalDb);
        }
    }
    if (s.run == ag::AgMode::Auto && !s.c.explanation().empty()) {   // one line on why the gain is what it is, the reasons in the tooltip
        ImGui::SameLine(0, 8 * gUi);
        ImGui::TextColored(pal::heading(), "%s", s.c.bracketing() ? tr("Auto gain: searching ...") : s.c.explanation().c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(tr("Why this gain?"));
            ImGui::Separator();
            for (const auto& r : s.c.reasons()) ImGui::BulletText("%s", r.c_str());
            ImGui::TextDisabled("%s", tr(s.c.target().why));
            ImGui::EndTooltip();
        }
        ImGui::SameLine(0, 6 * gUi);
        if (ImGui::SmallButton(tr("Re-optimise"))) s.c.reoptimise();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Searches 4-6 gains again (about 3 s) and keeps the best one for this mode and band. Auto does this by itself at start, after a retune and in a new band."));
    }
    if (s.run == ag::AgMode::Auto && s.set.v2 && !s.c.status().empty()) {   // "why this gain": what it is, what limits it, what the loop is doing
        ImGui::TextDisabled("%s", s.c.status().c_str());
    }
    const auto adv = s.c.advice();
    if (!adv.empty()) {
        ImGui::SameLine(0, 8 * gUi);
        const bool bad = adv.front().kind == ag::Advice::Overload || adv.front().kind == ag::Advice::Intermod || adv.front().kind == ag::Advice::Compressed;
        ImGui::TextColored(bad ? pal::badRed() : pal::warnAmber(), "(!) %s", tr(adv.front().text.c_str()));
        if (ImGui::IsItemHovered() && adv.size() > 1) {
            ImGui::BeginTooltip();
            for (const auto& x : adv) ImGui::BulletText("%s", tr(x.text.c_str()));
            ImGui::EndTooltip();
        }
    }
}

bool autogainStatus(App& a) {
    AgUi& s = S(a);
    if (s.oneShot != ag::AgMode::Off && s.c.active()) {
        ImGui::TextColored(pal::heading(), tr("Auto gain: %s %.0f %% (%.1f dB) ..."), tr(s.oneShot == ag::AgMode::Once ? "optimising" : "safe start"), s.c.progress() * 100, s.c.current().totalDb);
        return true;
    }
    if (s.result.empty() || ImGui::GetTime() - s.resultAt > 25) return false;
    ImGui::TextColored(pal::okGreen(), tr("Auto gain: %s"), s.result.c_str());
    (void)a;
    return true;
}

bool autogainRun(App& a, int how) {
    if (!radioOk(a) || !a.engine.running()) return false;
    startMode(a, how == 3 ? ag::AgMode::Safe : how == 1 ? ag::AgMode::Auto : ag::AgMode::Once);
    if (how == 1) a.agcOn = true;
    return true;
}
bool autogainBusy(const App& a) { return S(a).oneShot != ag::AgMode::Off && S(a).c.active(); }
std::string autogainResult(const App& a) { return S(a).result; }
std::string autogainStatusJson(App& a) {
    (void)a;
    return ag::autogainJson(S(a).c, ImGui::GetTime());
}
