// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The screens of the 4.0 signal modes (families 881 - 885, docs/X40-4.0.md): one table of what was decoded, one Receiver page. One click: the mode tunes and needs no settings.
#include "app.h"
#include "../panels/automation_internal.h"
#include "dect2/common/diag.h"
#include "ui/kit/mode_export_ui.h"
#include "dect2/export/mode_exports.h"
#include "dect2/x40/x40_rx.h"
#include "dect2/x40/x40_tel.h"
#include "dect2/x40/mer_const.h"
#include "dect2/x40/ssb_limits.h"
#include "dect2/common/diag.h"
#include "dect2/x40/stl_cfg.h"
#include "dect2/x40/fskmodem_cfg.h"
#include "dect2/x40/obw_limit.h"
#include "dect2/x40/freqacc_ppm.h"
#include "dect2/selfcal/selfcal.h"
#include "dect2/x40/enr_table.h"
#include "dect2/x40/scada_proto.h"
#include "../ism/ook_scatter_ui.h"
#include "ui/theme.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

bool notchAdd(App& a, double rfHz);

// A row with a frequency: a click tunes the radio there and listens (the table is shown while the mode is live)
static void x40TuneRow(App& a, const dect2::X40Row& r) {
    const double mhz = (radioCenterMhz(a) * 1e6 + r.hz) / 1e6;
    a.freqMhz = mhz;
    if (a.engine.running()) { a.tune.centerHz = mhz * 1e6; a.engine.retune(a.tune); }
    else startReceiver(a);
}

void scadaTab(App& a);    // scada_ui.cpp: SCADA radio telemetry, the Messages and Devices tabs
void scadaList(App& a);

namespace {

using dect2::X40Plot;
using dect2::X40Row;
using dect2::X40Telemetry;

// The one plot helper of the measurement tools: every X40Plot (noise floor per band, Allan deviation, phase noise) is drawn here from the same data,
// with the axis labels and units it carries, log axes if it asks, and the accent colour (several series fade by their order).
void x40PlotDraw(const X40Plot& p, int id) {
    char lbl[96];
    ImGui::PushID(id);
    ImGui::TextDisabled("%s", tr(p.title.c_str()));
    if (plt::BeginPlot("##x40plot", ImVec2(-1, 150 * gUi), plt::Flags_NoLegend)) {
        auto lab = [&](const std::string& l, const std::string& u, char* o) { snprintf(o, 96, u.empty() ? "%s" : "%s (%s)", tr(l.c_str()), tr(u.c_str())); };
        char xl[96]; lab(p.xLabel, p.xUnit, xl); lab(p.yLabel, p.yUnit, lbl);
        plt::SetupAxes(xl, lbl, plt::AxisFlags_AutoFit, plt::AxisFlags_AutoFit);
        if (p.logX) plt::SetupAxisScale(plt::X1, plt::Scale_Log10);
        if (p.logY) plt::SetupAxisScale(plt::Y1, plt::Scale_Log10);
        const int n = (int)p.series.size();
        for (int i = 0; i < n; i++) {
            const auto& pts = p.series[(size_t)i].pts;
            std::vector<double> xs(pts.size()), ys(pts.size());
            for (size_t k = 0; k < pts.size(); k++) { xs[k] = pts[k].first; ys[k] = pts[k].second; }
            plt::Spec sp; sp.LineColor = pal::accent(n > 1 ? 0.35f + 0.65f * (float)(i + 1) / (float)n : 1.f); sp.LineWeight = 1.5f;
            if (n == 1) sp.Marker = plt::Marker_Circle;
            plt::PlotLine(p.series[(size_t)i].name.c_str(), xs.data(), ys.data(), (int)xs.size(), sp);
        }
        plt::EndPlot();
    }
    ImGui::PopID();
}

// SSB transmitter test: one limit per product (dBc, empty = no limit), saved with the other x40 settings. The limits stay in one text line (ssb_limits.h).
struct SsbForm {
    std::array<dect2::x40::SsbLimit, dect2::x40::kSsbProducts> lim{};
    char txt[dect2::x40::kSsbProducts][16]{};
    bool loaded = false;
};

SsbForm& ssbForm() {
    static SsbForm f;
    if (!f.loaded) {
        f.loaded = true;
        f.lim = dect2::x40::ssbLimitsFromText(plat::prefs().getS("x40SsbLimits", ""));
        for (int i = 0; i < dect2::x40::kSsbProducts; i++)
            if (f.lim[i].set) snprintf(f.txt[i], sizeof f.txt[i], "%g", f.lim[i].depthDb);
    }
    return f;
}

// The limit rows: IMD3, IMD5, carrier leak, opposite sideband. A limit field per row, the measured depth, PASS / FAIL (only while the test is live)
void ssbLimitTable(const App& a, bool on) {
    using namespace dect2::x40;
    SsbForm& f = ssbForm();
    const std::array<SsbReading, kSsbProducts> none{};
    const std::array<SsbReading, kSsbProducts>& rd = on ? a.rx.x40.ssb : none;
    static const SsbProduct order[4] = {SsbProduct::Imd3, SsbProduct::Imd5, SsbProduct::Carrier, SsbProduct::OppositeSideband};
    ImGui::TextDisabled("%s", tr("Limit check (dB under the reference)"));
    ImGui::SameLine(); ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("A row passes when its measured depth reaches the limit. Empty: no limit. Carrier leak and opposite sideband are under the tone; IMD under PEP."));
    if (!ImGui::BeginTable("##ssblim", 4)) return;
    ImGui::TableSetupColumn(tr("Product")); ImGui::TableSetupColumn(tr("Limit (dBc)")); ImGui::TableSetupColumn(tr("Measured")); ImGui::TableSetupColumn(tr("Result"));
    ImGui::TableHeadersRow();
    for (SsbProduct p : order) {
        const int i = (int)p;
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(tr(ssbProductName(p)));
        ImGui::TableSetColumnIndex(1);
        ImGui::PushID(i); ImGui::SetNextItemWidth(90 * gUi);
        if (ImGui::InputText("##ssblimit", f.txt[i], sizeof f.txt[i], ImGuiInputTextFlags_CharsDecimal)) {
            f.lim[i] = ssbLimitsFromText(std::string(ssbProductKey(p)) + "=" + f.txt[i])[i];
            plat::prefs().setS("x40SsbLimits", ssbLimitsToText(f.lim));
        }
        const SsbRowResult r = ssbCheck(f.lim, rd)[(size_t)i];
        ImGui::TableSetColumnIndex(2);
        if (!on) ImGui::TextDisabled("%s", "-");
        else if (!rd[i].present) ImGui::TextDisabled("%s", tr("not measured"));
        else {
            char m[48];
            snprintf(m, sizeof m, rd[i].floorOnly ? tr("under -%.0f dB") : tr("-%.1f dB"), rd[i].depthDb);
            ImGui::TextUnformatted(m);
        }
        ImGui::TableSetColumnIndex(3);
        if (!on || !r.checked) ImGui::TextDisabled("%s", "-");
        else if (r.pass) ImGui::TextColored(pal::okGreen(), "%s", tr("PASS"));
        else ImGui::TextColored(pal::badRed(), "%s", tr("FAIL"));
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// VLF MSK: a system notification for each on-air / off-air / bit-rate row of the monitor, once per row. Rows are newest first; the first look only syncs.
void vlfNotify(const X40Telemetry& t) {
    static double notedSec = 0; static bool synced = false;
    if (t.rows.empty()) return;
    const double newest = t.rows.front().timeSec;
    if (!synced || newest < notedSec) { synced = true; notedSec = newest; return; }
    std::vector<const X40Row*> fresh;
    for (const X40Row& r : t.rows) { if (r.timeSec <= notedSec) break; if (r.kind == "Transmitter") fresh.push_back(&r); }
    notedSec = newest;
    if (!plat::prefs().getB("notifySystem", true)) return;
    for (auto it = fresh.rbegin(); it != fresh.rend(); ++it) {
        const X40Row& r = **it;
        const std::string title = r.id == "on" ? tr("VLF transmitter on air") : r.id == "off" ? tr("VLF transmitter off air") : tr("VLF transmitter changed bit rate");
        plat::notify(title, tr(r.text.c_str()));
    }
}

template <int V> bool live(const App& a) { return a.rx.standard == dect2::x40::activeOfVariant(V); }

// The modulation quality meter: the last equalised symbols beside its numbers (the ideal points of the PSK order marked)
void evmPanel(const X40Telemetry& t) {
    if (t.evmM == 0 || t.evmSyms.empty()) return;
    const float side = 180 * gUi;
    ImGui::BeginGroup();
    for (const auto& f : t.facts) ImGui::Text("%s  %s", tr(f.first.c_str()), f.second.c_str());
    ImGui::EndGroup();
    ImGui::SameLine();
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + side, p0.y + side);
    ImGui::Dummy(ImVec2(side, side));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.f);
    const ImVec2 c((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
    const float scale = side * 0.5f / 1.6f;   // the plot spans -1.6 .. +1.6 around the unit amplitude
    const ImU32 grid = ImGui::GetColorU32(ImGuiCol_Separator), dot = ImGui::ColorConvertFloat4ToU32(pal::accent(0.6f)), ideal = ImGui::GetColorU32(ImGuiCol_Text);
    dl->AddLine(ImVec2(p0.x, c.y), ImVec2(p1.x, c.y), grid);
    dl->AddLine(ImVec2(c.x, p0.y), ImVec2(c.x, p1.y), grid);
    dl->AddCircle(c, scale, grid, 48);
    for (const auto& z : t.evmSyms) {
        const float x = std::clamp(z.real(), -1.6f, 1.6f), y = std::clamp(z.imag(), -1.6f, 1.6f);
        dl->AddRectFilled(ImVec2(c.x + x * scale - 1, c.y - y * scale - 1), ImVec2(c.x + x * scale + 1, c.y - y * scale + 1), dot);
    }
    for (const auto& q : dect2::x40::merIdealPsk(t.evmM)) dl->AddCircle(ImVec2(c.x + q.real() * scale, c.y - q.imag() * scale), 4 * gUi, ideal, 16);
    dl->AddRect(p0, p1, grid, 3.f);
}

template <int V> void tab(App& a) {
    if constexpr (V == dect2::x40::Scada) { scadaTab(a); return; }   // its stored messages stay readable while stopped
    if constexpr (V == dect2::x40::SsbTest) { ssbLimitTable(a, live<V>(a)); ImGui::Separator(); }
    if (!live<V>(a)) { ImGui::TextDisabled("%s", tr(a.engine.running() ? "starting" : "stopped")); return; }
    if constexpr (V == dect2::x40::VlfMsk) vlfNotify(a.rx.x40);
    const X40Telemetry& t = a.rx.x40;
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(t.headline.c_str()); ImGui::PopFont();
    if constexpr (V == dect2::x40::Evm) evmPanel(t);
    if constexpr (V == dect2::x40::OokPulse) {
        static OokScatterState scatter;
        std::vector<dect2::ookscatter::Burst> bs(t.ookBursts.begin(), t.ookBursts.end());
        ookScatterPanel(bs, (int)bs.size() - 1, scatter);
        ImGui::Separator();
    }
    { int pi = 0; for (const dect2::X40Plot& p : t.plots) x40PlotDraw(p, pi++); }
    if (t.rows.empty()) { ImGui::TextDisabled("%s", tr("nothing decoded yet")); return; }
    const bool notchCol = V == dect2::x40::Birdie;
    if (ImGui::BeginTable("##x40", notchCol ? 5 : 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn(tr("Time")); ImGui::TableSetupColumn(tr("Kind")); ImGui::TableSetupColumn(tr("ID")); ImGui::TableSetupColumn(tr("Decoded"), ImGuiTableColumnFlags_WidthStretch);
        if (notchCol) ImGui::TableSetupColumn(tr("Notch"), ImGuiTableColumnFlags_WidthFixed, 110 * gUi);
        ImGui::TableHeadersRow();
        int ri = 0;
        for (const X40Row& r : t.rows) {
            ImGui::PushID(ri++);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (r.hasHz) {
                if (ImGui::Selectable("##tune", false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) x40TuneRow(a, r);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Click to tune the radio to this frequency and listen."));
                ImGui::SameLine(0, 0);
            }
            ImGui::Text("%.1f", r.timeSec);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(tr(r.kind.c_str()));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.id.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.text.c_str());
            if (notchCol) {
                ImGui::TableNextColumn();
                if (r.hasHz && r.kind != "Gone" && ImGui::SmallButton(tr("Notch this carrier"))) {
                    if (!notchAdd(a, radioCenterMhz(a) * 1e6 + r.hz)) DIAG(740101, "The notch list is full; delete one first.");
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

template <int V> void receiver(App& a) {
    if (!live<V>(a)) { ImGui::TextDisabled("%s", tr(a.engine.running() ? "starting" : "stopped")); return; }
    const X40Telemetry& t = a.rx.x40;
    auto kv = [&](const char* k, const std::string& v) { ImGui::TextDisabled("%s", tr(k)); kvColumn(150 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(v.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    char b[160];
    kv(N_("state"), t.headline);
    snprintf(b, sizeof b, "%llu good, %llu bad", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad); kv(N_("frames"), b);
    snprintf(b, sizeof b, "%.1f dB", t.snrDb); kv(N_("signal"), b);
    snprintf(b, sizeof b, "%.0f Hz", t.cfoHz); kv(N_("offset"), b);
    snprintf(b, sizeof b, "%.3f Msps", t.inputRate / 1e6); kv(N_("input"), b);
    for (const auto& f : t.facts) kv(f.first.c_str(), f.second);
}

template <int V> void list(App& a) {
    if constexpr (V == dect2::x40::Scada) { scadaList(a); return; }
    if (!live<V>(a)) { ImGui::TextDisabled("%s", tr(a.engine.running() ? "starting" : "stopped")); return; }
    const X40Telemetry& t = a.rx.x40;
    int shown = 0;
    for (const X40Row& r : t.rows) { ImGui::Text("%s  %s", r.kind.c_str(), r.id.c_str()); if (++shown >= 40) break; }
    if (!shown) ImGui::TextDisabled("%s", tr("nothing yet"));
}

// STL link: the sound meters and the link settings (one click needs none of them: the defaults are a +-60 kHz composite link in a 250 kHz channel)
void stlControls() {
    dect2::StlConfig& c = dect2::stlConfig();
    const float pk = c.peakDbfs.load(), rms = c.rmsDbfs.load();
    ImGui::TextDisabled("%s", tr("Sound level"));
    char b[48];
    snprintf(b, sizeof b, "%.0f dBFS", pk); ImGui::ProgressBar(std::min(1.f, std::max(0.f, (pk + 60.f) / 60.f)), ImVec2(-1, 0), b);
    snprintf(b, sizeof b, "%.0f dBFS", rms); ImGui::ProgressBar(std::min(1.f, std::max(0.f, (rms + 60.f) / 60.f)), ImVec2(-1, 0), b);
    float vol = c.volume.load(); bool mute = c.muted.load();
    ImGui::SetNextItemWidth(140 * gUi);
    if (ImGui::SliderFloat("##stlvol", &vol, 0.f, 1.f, "%.2f")) c.volume = vol;
    ImGui::SameLine(); if (ImGui::Checkbox(tr("Mute"), &mute)) c.muted = mute;
    if (!ImGui::TreeNode(trw("Link settings (advanced)"))) return;
    float dev = (float)(c.deviationHz.load() / 1000), wid = (float)(c.channelWidthHz.load() / 1000);
    ImGui::TextDisabled("%s", tr("Deviation at 100 % (kHz)")); ImGui::SetNextItemWidth(140 * gUi);
    if (ImGui::DragFloat("##stldev", &dev, 1.f, 10.f, 300.f, "%.0f kHz")) c.deviationHz = (double)dev * 1000;
    bool autoW = c.autoWidth.load();
    if (ImGui::Checkbox(tr("Automatic channel width and centre"), &autoW)) c.autoWidth = autoW;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Follows the link: Carson's rule on the measured deviation and the multiplex content (RDS, SCA), or the occupied width, plus a margin; the carrier offset is removed first."));
    if (autoW) ImGui::TextDisabled("%.0f kHz", c.widthNowHz.load() / 1000);
    else {
        ImGui::TextDisabled("%s", tr("Channel width (kHz)")); ImGui::SetNextItemWidth(140 * gUi);
        if (ImGui::DragFloat("##stlwid", &wid, 5.f, 20.f, 1000.f, "%.0f kHz")) c.channelWidthHz = (double)wid * 1000;
    }
    static const int deemph[3] = {75, 50, 0};
    static const char* const deNames[3] = {N_("75 us (US)"), N_("50 us"), N_("Flat (no de-emphasis)")};
    int di = c.deemphasisUs.load() == 50 ? 1 : c.deemphasisUs.load() == 0 ? 2 : 0;
    ImGui::SetNextItemWidth(200 * gUi);
    if (ImGui::BeginCombo("##stlde", tr(deNames[di]))) {
        for (int i = 0; i < 3; i++) if (ImGui::Selectable(tr(deNames[i]), di == i)) c.deemphasisUs = deemph[i];
        ImGui::EndCombo();
    }
    static const char* const modeNames[3] = {N_("Automatic (stereo when the pilot is locked)"), N_("Composite stereo"), N_("Mono")};
    int mi = c.mode.load(); if (mi < 0 || mi > 2) mi = 0;
    ImGui::SetNextItemWidth(200 * gUi);
    if (ImGui::BeginCombo("##stlmode", tr(modeNames[mi]))) {
        for (int i = 0; i < 3; i++) if (ImGui::Selectable(tr(modeNames[i]), mi == i)) c.mode = i;
        ImGui::EndCombo();
    }
    static const char* const scaNames[3] = {N_("the programme"), "SCA 67 kHz", "SCA 92 kHz"};
    int si = c.scaListen.load(); if (si < -1 || si > 1) si = -1;
    ImGui::SetNextItemWidth(200 * gUi);
    if (ImGui::BeginCombo("##stlsca", tr(scaNames[si + 1]))) {
        for (int i = -1; i < 2; i++) if (ImGui::Selectable(tr(scaNames[i + 1]), si == i)) c.scaListen = i;
        ImGui::EndCombo();
    }
    static const char* const regNames[3] = {N_("Auto (RBDS on odd tenths)"), N_("RDS (Europe)"), N_("RBDS (US)")};
    int ri = c.rdsRegion.load(); if (ri < 0 || ri > 2) ri = 2;
    ImGui::SetNextItemWidth(200 * gUi);
    if (ImGui::BeginCombo("##stlreg", tr(regNames[ri]))) {
        for (int i = 0; i < 3; i++) if (ImGui::Selectable(tr(regNames[i]), ri == i)) c.rdsRegion = i;
        ImGui::EndCombo();
    }
    ImGui::TreePop();
}

// FSK modem: the standards tried (the four pairs automatically, or Custom alone at the baud rate and shift under Advanced); kept with the other x40 settings
void fskControls() {
    dect2::FskModemConfig& c = dect2::fskModemConfig();
    static bool loaded = false;
    plat::Prefs& p = plat::prefs();
    if (!loaded) { loaded = true; c.choice = (int)std::max(0L, std::min(1L, p.getI("x40FskChoice", 0))); c.baudHz = p.getD("x40FskBaud", 600); c.shiftHz = p.getD("x40FskShift", 400); }
    static const char* const names[2] = {N_("Standards: automatic (Bell 103, V.21, V.23, Bell 202)"), N_("Custom")};
    int ch = c.choice.load() == 1 ? 1 : 0;
    ImGui::SetNextItemWidth(320 * gUi);
    if (ImGui::BeginCombo("##fskstd", tr(names[ch]))) {
        for (int i = 0; i < 2; i++) if (ImGui::Selectable(tr(names[i]), ch == i)) { c.choice = i; p.setI("x40FskChoice", i); }
        ImGui::EndCombo();
    }
    if (!ImGui::TreeNode(trw("Custom baud and shift (advanced)"))) return;
    float baud = (float)c.baudHz.load(), shift = (float)c.shiftHz.load();
    ImGui::TextDisabled("%s", tr("Baud rate (10 - 9600)")); ImGui::SetNextItemWidth(140 * gUi);
    if (ImGui::DragFloat("##fskbaud", &baud, 5.f, 10.f, 9600.f, "%.0f Bd")) { c.baudHz = (double)baud; p.setD("x40FskBaud", baud); }
    ImGui::TextDisabled("%s", tr("Tone shift (10 - 2000 Hz)")); ImGui::SetNextItemWidth(140 * gUi);
    if (ImGui::DragFloat("##fskshift", &shift, 5.f, 10.f, 2000.f, "%.0f Hz")) { c.shiftHz = (double)shift; p.setD("x40FskShift", shift); }
    ImGui::TreePop();
}

// Occupied bandwidth meter: a limit on the 99 % bandwidth (kHz, 0 = none), kept with the other x40 settings; PASS or FAIL next to the measured value
static void obwLimitControls(App& a) {
    plat::Prefs& p = plat::prefs();
    static bool loaded = false;
    static double limitKhz = 0;
    if (!loaded) { loaded = true; limitKhz = p.getD("x40ObwLimitKhz", 0); }
    float v = (float)limitKhz;
    ImGui::TextDisabled("%s", tr("Limit, 99 % bandwidth (0 = none)")); ImGui::SetNextItemWidth(140 * gUi);
    if (ImGui::DragFloat("##obwlimit", &v, 0.5f, 0.f, 10000.f, "%.2f kHz")) { limitKhz = (double)v; p.setD("x40ObwLimitKhz", limitKhz); }
    const double obw = a.rx.x40.obwHz;
    const dect2::x40::ObwVerdict vd = dect2::x40::obwLimitVerdict(obw, limitKhz * 1e3);
    if (vd == dect2::x40::ObwVerdict::None) return;
    ImGui::SameLine();
    ImGui::Text("%.2f kHz", obw / 1e3);
    ImGui::SameLine();
    if (vd == dect2::x40::ObwVerdict::Pass) ImGui::TextColored(pal::okGreen(), "%s", tr("PASS"));
    else ImGui::TextColored(pal::badRed(), "%s", tr("FAIL"));
}

// Frequency meter: writes the measured error into the active radio's frequency correction (its "ppm" setting) once the reading has settled.
// After a write the next one waits for ppmapply::kMinReadings fresh readings, so a second click cannot apply the same error twice.
void freqAccUse(App& a) {
    static int atWrite = -1;   // the meter's reading count at the last write (-1 = none)
    const dect2::X40FreqAcc& f = a.rx.x40.freqAcc;
    if (atWrite > f.readings) atWrite = -1;   // the meter has restarted
    bool hasPpm = false;
    if (a.devIdx >= 0 && a.devIdx < (int)a.devices.size()) for (const auto& r : a.devices[(size_t)a.devIdx].settings) if (r.key == "ppm") hasPpm = true;
    const auto it = a.tune.radio.find("ppm");
    const double cur = it != a.tune.radio.end() ? atof(it->second.c_str()) : 0.0;
    double np = 0;
    const bool fresh = atWrite < 0 || f.readings - atWrite >= dect2::ppmapply::kMinReadings;
    const bool ok = hasPpm && fresh && dect2::ppmapply::settled(f.carrier, f.readings, f.scatterHz, f.centreHz) && dect2::ppmapply::correctionPpm(cur, f.offsetHz, f.centreHz, np);
    ImGui::BeginDisabled(!ok);
    if (ImGui::SmallButton(trw("Use as ppm correction"))) {
        selfcal::applyPpm(a.tune.radio, np);
        saveRadioSettings(a);   // kept with this radio's settings
        if (a.engine.running()) a.engine.retune(a.tune);
        atWrite = f.readings;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Writes the measured error, corrected for the setting in use, into this radio's frequency correction. Enabled once the reading has settled."));
    ImGui::EndDisabled();
    if (ok) { char b[64]; snprintf(b, sizeof b, tr("Sets %+.2f ppm"), np); ImGui::SameLine(); ImGui::TextDisabled("%s", b); }
}

// Noise source for the noise figure meter: its ENR (one value in dB, or MHz:dB pairs for a frequency table), saved by name; the meter then lists NF for it at the tuned frequency
void enrControls(App& a) {
    using namespace dect2::x40;
    static bool loaded = false;
    static std::vector<NamedEnr> saved;
    static int sel = -1;
    static char name[48] = "", pts[160] = "";
    plat::Prefs& p = plat::prefs();
    NoiseSourceConfig& ns = noiseSourceConfig();
    if (!loaded) { loaded = true; saved = parseNamedEnr(p.getS("x40EnrSources", "")); }
    auto apply = [&](const std::vector<EnrPoint>& v) { std::lock_guard<std::mutex> lk(ns.mu); ns.points = v; };
    { std::lock_guard<std::mutex> lk(ns.mu); ns.tunedMHz = a.freqMhz; }
    const std::vector<EnrPoint> typed = parseEnrPoints(pts);

    ImGui::TextDisabled("%s", tr("Noise source (ENR)"));
    ImGui::SetNextItemWidth(220 * gUi);
    if (ImGui::BeginCombo("##enrsrc", sel >= 0 ? saved[sel].name.c_str() : tr("Custom"))) {
        if (ImGui::Selectable(tr("Custom"), sel < 0)) sel = -1;
        for (int i = 0; i < (int)saved.size(); i++)
            if (ImGui::Selectable(saved[i].name.c_str(), sel == i)) {
                sel = i; snprintf(name, sizeof name, "%s", saved[i].name.c_str()); snprintf(pts, sizeof pts, "%s", formatEnrPoints(saved[i].points).c_str()); apply(saved[i].points);
            }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(220 * gUi);
    ImGui::InputTextWithHint("##enrname", tr("Name"), name, sizeof name);
    ImGui::SetNextItemWidth(220 * gUi);
    ImGui::InputTextWithHint("##enrpts", tr("15 or 144:5.2, 433:5.4"), pts, sizeof pts);
    if (ImGui::SmallButton(tr("Use")) && !typed.empty()) apply(typed);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Save")) && !typed.empty() && !cleanEnrName(name).empty()) {
        const std::string nm = cleanEnrName(name);
        auto it = std::find_if(saved.begin(), saved.end(), [&](const NamedEnr& n) { return n.name == nm; });
        if (it == saved.end()) { saved.push_back({nm, typed}); sel = (int)saved.size() - 1; }
        else { it->points = typed; sel = (int)(it - saved.begin()); }
        p.setS("x40EnrSources", formatNamedEnr(saved)); apply(typed);
    }
    if (sel >= 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Delete"))) { saved.erase(saved.begin() + sel); sel = -1; p.setS("x40EnrSources", formatNamedEnr(saved)); apply({}); }
    }
    std::vector<EnrPoint> act; double f = 0;
    { std::lock_guard<std::mutex> lk(ns.mu); act = ns.points; f = ns.tunedMHz; }
    if (!act.empty()) ImGui::TextDisabled(tr("Active: ENR %.2f dB at %.3f MHz"), enrAt(act, f), f);
}

template <int V> void decoder(App& a, bool&) {
    if (ImGui::SmallButton(trw("Clear"))) {
        a.engine.x40().clearResults(V);
        if constexpr (V == dect2::x40::Scada) { dect2::scada::Store& st = dect2::scada::store(); std::lock_guard<std::mutex> lk(st.mu); st.tr.clear(); st.phy.clear(); st.version++; }
    }
    {
        static std::string note;
        ImGui::SameLine();
        if (kit::exportButton(trw("Save CSV..."), trw("The decoded rows as a table"), "meters", ".csv", [&] { return dect2::xport::toCsv(dect2::xport::x40Table(a.rx.x40.rows)); }, note) < 0) DIAG(481211, "The meter table could not be written (%s).", note.c_str());
        kit::exportNote(note);
    }
    if constexpr (V == dect2::x40::Stl) stlControls();
    if constexpr (V == dect2::x40::FskModem) fskControls();
    if constexpr (V == dect2::x40::YFactor) enrControls(a);
    if constexpr (V == dect2::x40::OccBw) obwLimitControls(a);
    if constexpr (V == dect2::x40::FreqAcc) freqAccUse(a);
}

// UVB-76: a desktop alert when the buzz train stops or a voice message starts. The decoder writes these as rows; each row alerts once.
static void uvbAlerts(App& a, const X40Telemetry& t) {
    static double seen = -1;                                              // rows up to this time have been handled
    if (seen < 0 || t.timeSec < seen) { seen = t.timeSec; return; }       // first look, or a new run: start from the rows already there
    for (const X40Row& r : t.rows) {                                      // newest first
        if (r.timeSec <= seen) break;
        if (r.kind == "Buzz stopped") automationapp::alertNow(a, tr("UVB-76: buzz stopped"), tr(r.text.c_str()), false);
        else if (r.kind == "Voice started") automationapp::alertNow(a, tr("UVB-76: voice message"), tr("a voice message started (not decoded)"), true);
    }
    seen = t.timeSec;
}

template <int V> void status(App& a) {
    const bool run = a.engine.running(), on = live<V>(a);
    if constexpr (V == dect2::x40::Uvb76) { if (on) uvbAlerts(a, a.rx.x40); }
    lamp("Decode", !on ? 0 : a.rx.x40.state >= 2 ? 1 : 0);
    flowNext(10 * gUi);
    ImGui::TextUnformatted(!on ? tr(run ? "starting" : "stopped") : a.rx.x40.headline.c_str());
}

template <int V> void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = dect2::x40::variantName(V);
    if (live<V>(a)) l2 = a.rx.x40.headline;
}

template <int V> constexpr ModeUi makeUi() {
    ModeUi u{};
    u.sideTitle = "HEARD"; u.tabName = "Decoded"; u.tabIcon = Ic::Signal;
    u.tab = tab<V>; u.receiver = receiver<V>; u.list = list<V>; u.status = status<V>; u.summary = summary<V>; u.decoder = decoder<V>;
    return u;
}

} // namespace

extern const ModeUi kX40Ui[57];
const ModeUi kX40Ui[57] = {makeUi<0>(), makeUi<1>(), makeUi<2>(), makeUi<3>(), makeUi<4>(), makeUi<5>(), makeUi<6>(), makeUi<7>(), makeUi<8>(), makeUi<9>(), makeUi<10>(), makeUi<11>(), makeUi<12>(), makeUi<13>(), makeUi<14>(), makeUi<15>(), makeUi<16>(), makeUi<17>(), makeUi<18>(), makeUi<19>(), makeUi<20>(), makeUi<21>(), makeUi<22>(), makeUi<23>(), makeUi<24>(), makeUi<25>(), makeUi<26>(), makeUi<27>(), makeUi<28>(), makeUi<29>(), makeUi<30>(), makeUi<31>(), makeUi<32>(), makeUi<33>(), makeUi<34>(), makeUi<35>(), makeUi<36>(), makeUi<37>(), makeUi<38>(), makeUi<39>(), makeUi<40>(), makeUi<41>(), makeUi<42>(), makeUi<43>(), makeUi<44>(), makeUi<45>(), makeUi<46>(), makeUi<47>(), makeUi<48>(), makeUi<49>(), makeUi<50>(), makeUi<51>(), makeUi<52>(), makeUi<53>(), makeUi<54>(), makeUi<55>(), makeUi<56>()};
