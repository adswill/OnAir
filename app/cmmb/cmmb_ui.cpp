// CMMB screens (China Mobile Multimedia Broadcasting, GY/T 220.1-2006): the CmmbReceiver tab with what the
// broadcast channel receiver is doing (the beacon lock, the slot number, the transmission indication
// information, the codewords and the transport stream packets), the status bar and the options of the
// built-in test signal, and the analysis row (constellation, C/N and MER history, codeword loss).
// The TV tab, the services and the player are the shared ones.
#include "app.h"
#include "ui/kit/kit.h"
#include "dect2/cmmb/cmmb_rx.h"
#include "dect2/cmmb/cmmb_tel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <thread>
#include <utility>

namespace {

struct State {
    uint64_t lastSeq = 0;
    bool wasRunning = false;
    bool defaultsOk = false;                         // TEMPORARY: seed modeOpt for the verified IQ once
    int lastMod = -1, lastRate = -1, lastRs = -1;    // last values pushed to the receiver
    int threads = 0;                                 // LDPC workers: 0 = automatic
    int pushedThreads = -1;
    std::deque<float> cn, mer, loss;                 // a point per report (about 4 a second)
    std::deque<std::pair<uint64_t, uint64_t>> blocks; // cumulative good and bad codewords at the last reports
    // status-bar display snapshot (~4 Hz) so C/N / MER / CFO / counters do not rewrite every ImGui frame
    double dispAt = 0;
    double dSnr = 0, dMer = 0, dCfo = 0, dMbps = 0;
    uint64_t dOk = 0, dBad = 0, dRs = 0, dPkts = 0, dDrop = 0;
    int dSlot = -1, dMod = -1, dRate = -1, dRsCode = -1, dState = 0;
    bool dLocked = false, dValid = false;
};
State S;

bool live(const App& a) { return a.rx.standard == 902; }   // the engine reports the active standard

const char* kMod[3] = {"BPSK", "QPSK", "16QAM"};
const char* kRate[2] = {"1/2", "3/4"};
const char* kRs[4] = {"(240,240)", "(240,224)", "(240,192)", "(240,176)"};

const ImVec4 kDim(0.6f, 0.64f, 0.68f, 1), kGood(0.35f, 0.90f, 0.45f, 1), kWarn(0.95f, 0.60f, 0.25f, 1), kBad(0.95f, 0.45f, 0.30f, 1), kText(0.93f, 0.95f, 0.97f, 1);

void push(std::deque<float>& d, float v) { d.push_back(v); if (d.size() > 600) d.pop_front(); }

float recentLoss() {
    if (S.blocks.size() < 2) return -1;
    const auto& f = S.blocks.front(); const auto& b = S.blocks.back();
    const uint64_t ok = b.first - f.first, bad = b.second - f.second;
    return ok + bad ? 100.f * (float)bad / (float)(ok + bad) : -1.f;
}

template <size_t N> bool combo(const char* id, float w, int& v, const char* const (&names)[N]) {
    bool ch = false;
    ImGui::SetNextItemWidth(w * gUi);
    if (ImGui::BeginCombo(id, names[(size_t)v < N ? (size_t)v : 0])) {
        for (size_t i = 0; i < N; i++) if (ImGui::Selectable(names[i], (size_t)v == i)) { v = (int)i; ch = true; }
        ImGui::EndCombo();
    }
    return ch;
}

void receiver(App& a) {
    const dect2::cmmb::Telemetry& t = a.rx.cmmb;
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("CMMB (GY/T 220.1 / 220.2) receiver: OFDM slot → LDPC/RS → multiplex frames (MFS). Business frames are remuxed to MPEG-TS (H.264 + HE-AAC/AAC or DRA) for the shared TV player. COL_ORDER on by default. Synth defaults to QPSK / 1/2 / RS(240,240) for this IQ; pick BPSK for CLCH. Optional env CMMB_MF=<id>.");
    ImGui::TextDisabled("Only the 8 MHz channel is implemented (10 MHz sample rate, 4096 point transform); the 2 MHz variant of the standard is not. LDPC runs on the CPU (no GPU path for CMMB; DTMB/DVB-T2/S2 can use GPU).");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (!live(a)) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "Start the receiver with CMMB selected."); ImGui::PopTextWrapPos(); return; }
    auto kv = [&](const char* k, const char* fmt, auto... v) { ImGui::TextDisabled("%s", k); kvColumn(190 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, v...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv("state", "%s", t.state == 2 ? "locked, decoding" : t.state == 1 ? "beacon tracked" : "searching for the beacon");
    kv("slot number", "%d", t.slotNumber);
    kv("modulation", "%s", t.modulation >= 0 && t.modulation < 3 ? kMod[t.modulation] : "not known yet");
    kv("LDPC code rate", "%s", t.rate >= 0 && t.rate < 2 ? kRate[t.rate] : "not known yet");
    kv("RS code", "%s", t.rsCode >= 0 && t.rsCode < 4 ? kRs[t.rsCode] : "not known yet");
    kv("scrambler option", "%d", t.scramblerOption);
    kv("carrier offset", "%+.0f Hz", t.cfoHz);
    kv("signal to noise", "%.1f dB", t.snrDb);
    kv("modulation error", "%.1f dB", t.merDb);
    kv("LDPC iterations", "%d", t.ldpcIterations);
    kv("LDPC decoder", "%s", "CPU (no GPU for CMMB)");
    kv("codewords", "%llu ok, %llu bad, %llu dropped", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad, (unsigned long long)t.blocksDropped);
    kv("RS errors", "%llu", (unsigned long long)t.rsErrors);
    kv("upper layer (MFS→TS)", "%llu packets, %.3f Mbit/s", (unsigned long long)t.packets, t.netMbps);
    ImGui::Spacing();
    ImGui::TextDisabled("LDPC threads"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(90 * gUi);
    if (ImGui::SliderInt("##cmmbthr", &S.threads, 0, 8, S.threads ? "%d" : "auto")) {
        plat::prefs().setI("cmmbThreads", S.threads);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Worker threads of the CMMB LDPC decoder. Auto uses about half of the cores, at most 4. Takes effect on the next chain rebuild.");
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const dect2::cmmb::Telemetry& t = a.rx.cmmb;
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    // lamps stay live; numeric labels use a ~4 Hz snapshot (and refresh on discrete state changes)
    const double now = ImGui::GetTime();
    const bool force = !on || t.locked != S.dLocked || t.dataValid != S.dValid || t.state != S.dState
        || t.modulation != S.dMod || t.rate != S.dRate || t.rsCode != S.dRsCode;
    if (force || now >= S.dispAt) {
        S.dispAt = now + 0.25;   // 4 Hz
        S.dSnr = std::round(t.snrDb * 10.0) / 10.0;
        S.dMer = std::round(t.merDb * 10.0) / 10.0;
        S.dCfo = std::round(t.cfoHz);
        S.dMbps = std::round(t.netMbps * 1000.0) / 1000.0;
        S.dOk = t.blocksOk; S.dBad = t.blocksBad; S.dRs = t.rsErrors;
        S.dPkts = t.packets; S.dDrop = t.blocksDropped;
        S.dSlot = t.slotNumber; S.dMod = t.modulation; S.dRate = t.rate; S.dRsCode = t.rsCode;
        S.dState = t.state; S.dLocked = t.locked; S.dValid = t.dataValid;
    }
    const float loss = recentLoss();
    int ldpc = 0;
    if (on && t.locked) ldpc = (loss >= 0 && loss > 20) ? 3 : t.dataValid ? 1 : t.blocksBad > 0 ? 3 : 2;
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Beacon"), !on ? 0 : t.locked ? 1 : t.state >= 1 ? 2 : 0); flowNext(10 * gUi);
    lamp("LDPC", ldpc); flowNext(12 * gUi);
    lamp(tr("Stream"), !on ? 0 : t.dataValid ? 1 : t.locked ? 2 : 0, (int)Ic::Layers); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    auto ro = [&](const char* label, const std::string& val, ImVec4 col = kText) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label); ImGui::SameLine(0, 5 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::TextColored(col, "%s", val.c_str()); ImGui::PopFont();
        flowNext(15 * gUi);
    };
    char b[96];
    if (!run) ro("State", a.scanner.progress().running ? "channel scan has the radio" : "stopped", kDim);
    else if (a.engine.radioLost()) ro("State", "radio disconnected", kBad);
    else if (!on) ro("State", "starting", kDim);
    else if (S.dValid) ro("State", "Locked", kGood);
    else if (S.dLocked) ro("State", "Decoding", kit::tokens().warn);
    else if (S.dState >= 1) ro("State", "Syncing", kit::tokens().warn);
    else ro("State", "Searching", kDim);
    if (on && S.dMod >= 0 && S.dMod < 3) ro("Mod", kMod[S.dMod]);
    if (on && S.dRate >= 0 && S.dRate < 2) ro("Rate", kRate[S.dRate]);
    if (on && S.dRsCode >= 0 && S.dRsCode < 4) ro("RS", kRs[S.dRsCode]);
    if (on && S.dSlot >= 0) {
        snprintf(b, sizeof b, "%d", S.dSlot); ro("Slot", b);
    }
    flowBreak();
    if (on && S.dLocked) {
        snprintf(b, sizeof b, "%.1f dB", S.dSnr); ro("C/N", b);
        if (S.dMer > 0) { snprintf(b, sizeof b, "%.1f dB", S.dMer); ro("MER", b); }
        snprintf(b, sizeof b, "%+.0f Hz", S.dCfo); ro("CFO", b);
        snprintf(b, sizeof b, "%llu / %llu", (unsigned long long)S.dOk, (unsigned long long)S.dBad);
        ro("LDPC ok/bad", b, S.dBad && loss > 5 ? kWarn : kText);
        snprintf(b, sizeof b, "%llu", (unsigned long long)S.dRs); ro("RS", b);
        snprintf(b, sizeof b, "%llu", (unsigned long long)S.dPkts); ro("Packets", b);
        if (S.dMbps > 0) { snprintf(b, sizeof b, "%.3f Mbit/s", S.dMbps); ro("Bitrate", b); }
    }
    if (run) { snprintf(b, sizeof b, "%.3f Msps", a.engine.sampleRate() / 1e6); ro("fs", b); }
    ImGui::AlignTextToFramePadding();
    iconInline(Ic::Gauge, iconDim(), 0.9f); ImGui::SameLine(0, 4 * gUi); ImGui::TextDisabled("Level"); ImGui::SameLine(0, 5 * gUi);
    {
        const ImU32 col = adc == AdcStatus::Overload ? kit::u32(kit::tokens().error) : adc == AdcStatus::Good ? kit::u32(kit::tokens().ok) : kit::u32(kit::tokens().warn);
        snprintf(b, sizeof b, run ? "%.1f dBFS" : "-", st.rmsDbfs);
        gaugePill(130, run ? (st.rmsDbfs + 60.f) / 60.f : 0.f, col, b);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("ADC level of the whole captured band (rms). %s\npeak %.2f   clip %.3f%%   DC %+.3f / %+.3f", adcAdvice(adc).c_str(), st.peak, st.clipFraction * 100, st.dcI, st.dcQ);
    }
    flowNext(15 * gUi);
    if (run) { const SampleLoss l = a.engine.sampleLoss(); ro("dropped", lossText(l), lossColour(l)); lossTooltip(l); }
    if (on && S.dDrop) {
        snprintf(b, sizeof b, "%llu", (unsigned long long)S.dDrop);
        ro("cw dropped", b, kWarn);
    }
    if (run && a.devices[a.devIdx].kind != DeviceInfo::File) {
        ImGui::AlignTextToFramePadding();
        if (adc == AdcStatus::Overload) { ImGui::PushTextWrapPos(0); ImGui::TextColored(kit::tokens().error, "ADC OVERLOAD - %s", a.agcOn ? "AGC is lowering the gain" : "reduce the gain (or enable AGC)"); ImGui::PopTextWrapPos(); }
        else if (adc == AdcStatus::Low) { ImGui::PushTextWrapPos(0); ImGui::TextColored(kit::tokens().warn, "ADC level low - raise the gain"); ImGui::PopTextWrapPos(); }
        else if (adc == AdcStatus::NoSignal) { ImGui::PushTextWrapPos(0); ImGui::TextColored(kit::tokens().warn, "ADC sees almost nothing - antenna / gain?"); ImGui::PopTextWrapPos(); }
        else flowBreak();
    } else flowBreak();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    const dect2::cmmb::Telemetry& t = a.rx.cmmb;
    char b[128];
    l1 = "CMMB";
    if (!live(a)) return;
    if (t.locked && t.modulation >= 0 && t.rate >= 0) {
        snprintf(b, sizeof b, "%s %s  C/N %.0f dB  %s", kMod[t.modulation], kRate[t.rate], t.snrDb, t.dataValid ? "locked" : "decoding");
        l2 = b;
    } else if (t.state >= 1) {
        snprintf(b, sizeof b, "C/N %.0f dB  syncing", t.snrDb);
        l2 = b;
    } else l2 = dect2::cmmb::cmmbSummary(t);
}

// The channel: the CMMB service rides on the same channel plan as DTMB (the DS raster of GB 4943 / GY/T 106),
// and the standard fixes the width at 8 MHz.
void tuner(App& a, bool& retune) {
    ImGui::TextDisabled("Channel");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The CMMB service uses the same channel plan as DTMB (GB 4943 / GY/T 106, the DS raster).\nThe channel width is 8 MHz, as the standard fixes it.");
    sameLineIf(90 * gUi, 5 * gUi);
    if (tvChannelCombo(a)) retune = true;   // the numbered channels of the band plan (the China plan)
}

void synth(App& a, bool& changed) {
    SynthConfig& sc = a.tune.synth;
    if (combo("##cmm", 80, sc.modeOpt[0], kMod)) changed = true;
    flowNext(6 * gUi);
    if (combo("##cmr", 60, sc.modeOpt[1], kRate)) changed = true;
    flowNext(6 * gUi);
    if (combo("##cms", 96, sc.modeOpt[2], kRs)) changed = true;
    flowNext(8 * gUi);
    ImGui::TextDisabled("SNR"); ImGui::SameLine(0, 4 * gUi); ImGui::SetNextItemWidth(90 * gUi);
    float snr = (float)sc.snrDb; if (ImGui::SliderFloat("##cmmsnr", &snr, 0, 40, "%.0f dB")) { sc.snrDb = snr; changed = true; }
    flowNext(8 * gUi);
    ImGui::TextDisabled("CFO"); ImGui::SameLine(0, 4 * gUi); ImGui::SetNextItemWidth(100 * gUi);
    float cfo = (float)(sc.cfoHz / 1e3); if (ImGui::SliderFloat("##cmmcfo", &cfo, -40, 40, "%.2f kHz")) { sc.cfoHz = cfo * 1e3; changed = true; }
}

void meters(const App& a, std::vector<ModeMeter>& out) {
    const bool on = live(a);
    const dect2::cmmb::Telemetry& t = a.rx.cmmb;
    out.push_back({"C/N  dB", "%.1f", on ? (float)t.snrDb : 0, 0, 40, !on ? 0 : t.snrDb >= 20 ? 1 : t.snrDb >= 12 ? 2 : 3});
    out.push_back({"MER  dB", "%.1f", on && t.locked ? (float)t.merDb : 0, 0, 40, !on || !t.locked ? 0 : t.merDb >= 20 ? 1 : t.merDb >= 12 ? 2 : 3});
    out.push_back({"CFO  Hz", "%+.0f", on ? t.cfoHz : 0, -20000, 20000, 0});
    out.push_back({"PAYLOAD  Mbit/s", "%.3f", on && t.dataValid ? (float)t.netMbps : 0, 0, 16, 0});
}

// TEMPORARY: synth modeOpt also drives the live receiver (generator already used it).
void pushRxConfig(App& a) {
    SynthConfig& sc = a.tune.synth;
    // Zero-init modeOpt[0] is BPSK in the combo; the verified business IQ needs QPSK.
    // Seed once so the UI and RX match QPSK / 1/2 / RS(240,240). User can still pick BPSK for CLCH.
    if (!S.defaultsOk) {
        if (sc.modeOpt[0] == 0 && sc.modeOpt[1] == 0 && sc.modeOpt[2] == 0) sc.modeOpt[0] = 1;
        S.defaultsOk = true;
        S.threads = (int)plat::prefs().getI("cmmbThreads", 0);
        if (S.threads < 0 || S.threads > 8) S.threads = 0;
    }
    static const dect2::cmmb::Modulation kMods[3] = {
        dect2::cmmb::Modulation::Bpsk, dect2::cmmb::Modulation::Qpsk, dect2::cmmb::Modulation::Qam16};
    static const dect2::cmmb::LdpcRate kRates[2] = {dect2::cmmb::LdpcRate::Half, dect2::cmmb::LdpcRate::ThreeQuarters};
    static const dect2::cmmb::RsCode kRss[4] = {
        dect2::cmmb::RsCode::R240, dect2::cmmb::RsCode::R224, dect2::cmmb::RsCode::R192, dect2::cmmb::RsCode::R176};
    const int mi = std::max(0, std::min(2, sc.modeOpt[0]));
    const int ri = std::max(0, std::min(1, sc.modeOpt[1]));
    const int rsi = std::max(0, std::min(3, sc.modeOpt[2]));
    if (mi != S.lastMod || ri != S.lastRate || rsi != S.lastRs) {
        dect2::cmmb::TxConfig want = a.engine.cmmb().config();
        want.mod = kMods[mi];
        want.rate = kRates[ri];
        want.rs = kRss[rsi];
        a.engine.cmmb().setConfig(want);
        S.lastMod = mi; S.lastRate = ri; S.lastRs = rsi;
        char b[128];
        snprintf(b, sizeof b, "CMMB: RX config %s %s RS(240,%d)",
                 kMod[mi], kRate[ri], dect2::cmmb::rsInfoBytes(want.rs));
        a.engine.log(b);
    }
    if (S.pushedThreads != S.threads) {
        if (S.threads > 0) a.engine.cmmb().setDecoderThreads(S.threads);
        else a.engine.cmmb().setDecoderThreads(std::max(1, std::min(4, (int)std::thread::hardware_concurrency() / 2)));
        S.pushedThreads = S.threads;
    }
}

void tick(App& a) {
    const bool on = live(a) && a.engine.running();
    if (!on) { S.defaultsOk = false; S.lastMod = S.lastRate = S.lastRs = -1; S.pushedThreads = -1; }
    else pushRxConfig(a);
    const dect2::cmmb::Telemetry& t = a.rx.cmmb;
    if (t.seq == S.lastSeq) return;
    S.lastSeq = t.seq;
    push(S.cn, (float)t.snrDb);
    push(S.mer, (float)t.merDb);
    S.blocks.push_back({t.blocksOk, t.blocksBad});
    if (S.blocks.size() > 17) S.blocks.pop_front();
    const float loss = recentLoss();
    push(S.loss, loss >= 0 ? loss : 0.f);
}


void historyTwo(const char* id, const char* ylab, const std::deque<float>& a1, const std::deque<float>& a2, ImVec2 sz, bool fixed, double lo, double hi) {
    if (!plt::BeginPlot(id, sz, plt::Flags_NoLegend | plt::Flags_NoTitle)) return;
    plt::SetupAxes("reports (~4/s)", ylab, 0, fixed ? 0 : plt::AxisFlags_AutoFit);
    plt::SetupAxisLimits(plt::X1, 0, 600, plt::Cond_Always);
    if (fixed) plt::SetupAxisLimits(plt::Y1, lo, hi, plt::Cond_Always);
    if (!a1.empty()) { std::vector<float> v(a1.begin(), a1.end()); plt::Spec sp; sp.LineColor = pal::accent(); sp.LineWeight = 1.4f; plt::PlotLine("a", v.data(), (int)v.size(), sp); }
    if (!a2.empty()) { std::vector<float> v(a2.begin(), a2.end()); plt::Spec sp; sp.LineColor = kit::tokens().ok; sp.LineWeight = 1.4f; plt::PlotLine("b", v.data(), (int)v.size(), sp); }
    plt::EndPlot();
}

void panels(App& a) {
    const dect2::cmmb::Telemetry& t = a.rx.cmmb;
    const bool on = live(a);
    const float availW = ImGui::GetContentRegionAvail().x, availH = ImGui::GetContentRegionAvail().y;
    const float gap = 12 * gUi;
    const float plotH = std::max(90.f, availH - 26.f - ImGui::GetFrameHeight());
    const float sqW = std::min(plotH, std::max(120.f, availW * 0.25f));
    const float colW = std::max(120.f, (availW - 4 * gap - sqW) / 2.f);
    const ImVec2 sz(colW, plotH), sq(sqW, sqW);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gap);
    ImGui::BeginGroup();
    captionFit(sqW, "Constellation (%zu cells)", on && t.locked ? t.cells.size() : (size_t)0);
    scatter("##cmmbcon", on && t.locked ? t.cells : std::vector<cf32>(), sq, 1.7, pal::accent(0.40f));
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(colW, "C/N and MER (dB)");
    historyTwo("##cmmbcn", "dB", S.cn, S.mer, sz, false, 0, 0);
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(colW, "Codewords lost (%%)");
    historyTwo("##cmmbloss", "%", S.loss, std::deque<float>(), sz, true, 0, 100);
    ImGui::EndGroup();
}

} // namespace

extern const ModeUi kCmmbUi;
const ModeUi kCmmbUi = {
    .sideTitle = "SERVICES",
    .receiver = receiver,
    .stream = true,
    .panels = panels,
    .status = status,
    .summary = summary,
    .tuner = tuner,
    .synth = synth,
    .tick = tick,
    .meters = meters,
};
