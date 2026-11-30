// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE Hi-Vision screens: the picture (16:9, the analogue TV video view), the lock, line and frame figures, and the receiver
// details. The receiver (MuseReceiver) makes the pictures; the telemetry carries the numbers.
#include "app.h"
#include "dect2/muse/muse_rx.h"
#include "dect2/muse/muse_tel.h"
#include "ui/kit/theme_tokens.h"
#include <cstdio>
#include <cstring>
#include <memory>

namespace {

struct State {
    gfx::Image* img = nullptr;
    int imgW = 0, imgH = 0;
    uint64_t frameSeq = 0;
    std::shared_ptr<const AtvFrame> frame;
};
State S;

bool live(const App& a) { return a.rx.standard == 909; }   // the active standard of MUSE (engine standard 910 minus one)

void kv(const App& a, const char* k, const std::string& v, float col = 130) {
    ImGui::TextDisabled("%s", k); kvColumn(col * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(v.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont();
}
std::string fmt(const char* f, double v) { char b[64]; snprintf(b, sizeof b, f, v); return b; }
std::string num(unsigned long long n) { return std::to_string(n); }

// ---------------------------------------------------------------- the picture
void uploadFrame(App& a) {
    if (!live(a) || !gGfx) return;
    a.engine.muse().setVolume(a.volume);
    a.engine.muse().setMuted(a.muted);
    auto f = a.engine.muse().frame(S.frameSeq);
    if (!f || f->width <= 0 || f->height <= 0 || f->rgba.size() < (size_t)f->width * f->height * 4) return;
    if (!S.img || S.imgW != f->width || S.imgH != f->height) {
        delete S.img;
        S.img = gGfx->createImage(f->width, f->height, 0xFF000000u);
        S.imgW = f->width; S.imgH = f->height;
    }
    std::vector<uint32_t> px((size_t)f->width * f->height);
    memcpy(px.data(), f->rgba.data(), px.size() * 4);
    S.img->update(0, 0, f->width, f->height, px.data());
    S.frame = f;
}

void picture(App& a, ImVec2 box) {
    const bool on = live(a);
    const dect2::MuseTelemetry& t = a.rx.muse;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##musepic", box);
    dl->AddRectFilled(p0, ImVec2(p0.x + box.x, p0.y + box.y), kit::u32(kit::tokens().bg0));
    const float ar = 16.f / 9.f;   // MUSE pictures are 16:9 (the decoder's 1122 x 1032 sample grid is shown at the full width)
    ImVec2 sz = box;
    if (box.x / box.y > ar) sz.x = box.y * ar; else sz.y = box.x / ar;
    const ImVec2 q0(p0.x + (box.x - sz.x) * 0.5f, p0.y + (box.y - sz.y) * 0.5f), q1(q0.x + sz.x, q0.y + sz.y);
    if (S.img && S.frame) {
        dl->AddImage(S.img->texture(), q0, q1);
        ImVec4 veil = kit::tokens().bg0; veil.w = 0.6f;   // dims the picture while it is not locked
        if (!on || t.state != 2) dl->AddRectFilled(q0, q1, kit::u32(veil));
    }
    std::string msg;
    if (!a.engine.running()) msg = "stopped";
    else if (!on) msg = "starting";
    else if (t.state == 0) msg = "no MUSE signal";
    else if (t.state == 1) msg = "line sync found, waiting for a frame";
    else if (!S.frame) msg = "waiting for a picture";
    if (!msg.empty()) {
        const ImVec2 ts = ImGui::CalcTextSize(msg.c_str());
        const ImVec2 at(p0.x + (box.x - ts.x) * 0.5f, p0.y + (box.y - ts.y) * 0.5f);
        dl->AddText(at, kit::u32(kit::tokens().textDim), msg.c_str());
    }
}

std::string caption(const App& a) {
    const dect2::MuseTelemetry& t = a.rx.muse;
    if (!live(a)) return a.engine.running() ? "starting" : "stopped";
    if (t.state == 0) return "searching for a MUSE signal";
    return t.state == 2 ? "MUSE Hi-Vision, 16:9, locked" : "MUSE Hi-Vision, line sync";
}

void tab(App& a) {
    uploadFrame(a);
    const bool on = live(a);
    const dect2::MuseTelemetry& t = a.rx.muse;
    const float W = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    {
        ImGui::PushFont(a.mono, 0);
        const std::string cap = caption(a), shown = ellipsize(cap, std::max(40 * gUi, W - 12 * gUi));
        ImGui::TextUnformatted(shown.c_str());
        ImGui::PopFont();
        if (shown != cap && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", cap.c_str());
    }
    const float rest = ImGui::GetContentRegionAvail().y;
    const bool side = W - rest * 16.f / 9.f > 260 * gUi;
    if (side) {
        const float sw = std::min(W * 0.36f, std::max(260.f * gUi, W - rest * 16.f / 9.f - 8 * gUi));
        picture(a, ImVec2(W - sw - 8 * gUi, rest));
        ImGui::SameLine(0, 8 * gUi);
        ImGui::BeginGroup();
        ImGui::TextDisabled("Lock");
        kv(a, "state", !on ? "-" : t.state == 2 ? "frame lock" : t.state == 1 ? "line sync" : "searching", 96);
        kv(a, "lines", on ? num(t.lines) : "-", 96);
        kv(a, "frames", on ? num(t.frames) : "-", 96);
        kv(a, "sync error", on && t.state ? fmt("%+.0f ppm", t.lineErrPpm) : "-", 96);
        ImGui::EndGroup();
    } else {
        picture(a, ImVec2(W, rest));
    }
}

// ---------------------------------------------------------------- the other hooks
void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const dect2::MuseTelemetry& t = a.rx.muse;
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp("Line sync", !on ? 0 : t.state >= 1 ? (t.syncQuality > 0.9f ? 1 : 2) : 0); flowNext(12 * gUi);
    lamp("Frame lock", !on ? 0 : t.state == 2 ? 1 : t.state == 1 ? 2 : 0); flowNext(12 * gUi);
    lamp("Picture", !on ? 0 : t.dataValid ? 1 : 2); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    auto ro = [&](const char* label, const std::string& val) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label); ImGui::SameLine(0, 5 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(val.c_str()); ImGui::PopFont();
        flowNext(15 * gUi);
    };
    if (!on) { ro("State", run ? "starting" : "stopped"); return; }
    ro("System", "MUSE");
    ro("Lines", num(t.lines));
    ro("Frames", num(t.frames));
    ro("Sync", fmt("%.0f %%", t.syncQuality * 100));
}

void summary(const App& a, std::string& l1, std::string& l2) {
    const dect2::MuseTelemetry& t = a.rx.muse;
    l1 = "MUSE";
    if (!live(a)) return;
    if (t.state == 0) { l2 = "searching"; return; }
    l1 = "MUSE Hi-Vision";
    l2 = std::string(t.state == 2 ? "locked" : "line sync") + "  " + fmt("%.0f %%", t.syncQuality * 100) + " sync";
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "stopped"); return; }
    const dect2::MuseTelemetry& t = a.rx.muse;
    char b[200];
    ImGui::BeginChild("##muse_kv", ImVec2(0, 0));
    if (ImGui::BeginTable("##musekv", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Signal");
        kv(a, "state", t.state == 2 ? "frame lock, decoding" : t.state == 1 ? "line sync" : "searching");
        kv(a, "picture quality", fmt("%.1f", t.snrDb));
        kv(a, "data valid", t.dataValid ? "yes" : "no");
        kv(a, "input", fmt("%.3f Msps", t.inputRate / 1e6));
        kv(a, "offset", fmt("%+.1f kHz", t.cfoHz / 1e3));
        ImGui::Spacing();
        ImGui::TextDisabled("Sync");
        kv(a, "line sync", fmt("%.0f %%", t.syncQuality * 100));
        snprintf(b, sizeof b, "%+.1f ppm", t.lineErrPpm); kv(a, "sync error", t.state ? b : "-");
        snprintf(b, sizeof b, "%llu of %llu", (unsigned long long)t.missed, (unsigned long long)t.lines); kv(a, "missed lines", b);
        kv(a, "locks", num(t.locks));
        kv(a, "re-anchors", num(t.reanchors));

        ImGui::TableNextColumn();
        ImGui::TextDisabled("Frames");
        kv(a, "frames", num(t.frames));
        snprintf(b, sizeof b, "%llu ok, %llu bad", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad); kv(a, "decoded", b);
        kv(a, "levels", t.levelsOk ? "ok" : "not found");
        kv(a, "frame pulse", t.pulseOk ? "ok" : "not found");
        kv(a, "sound", t.audioMode == 0 ? "none" : fmt("%.0f kHz", t.audioRate / 1e3) + ", " + std::to_string(t.audioChannels) + " ch (mode " + (t.audioMode == 1 ? "A" : "B") + "), " + num(t.audioErrors) + " errors");
        kv(a, "field motion", t.fieldMotion < 0 ? "-" : std::to_string(t.fieldMotion));
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

void list(App& a) {
    const dect2::MuseTelemetry& t = a.rx.muse;
    if (!live(a)) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(a.engine.running() ? "starting" : "start the receiver to see the picture"); ImGui::PopTextWrapPos(); return; }
    if (t.state == 0) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("searching for MUSE line sync"); ImGui::PopTextWrapPos(); return; }
    kv(a, "system", "MUSE Hi-Vision", 90);
    kv(a, "aspect", "16:9", 90);
    kv(a, "lines", num(t.lines), 90);
    kv(a, "frames", num(t.frames), 90);
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Tune the centre of the FM channel (about 32 Msps). The picture is decoded as moving video; the sound is not decoded.");
    ImGui::PopTextWrapPos();
}

void meters(const App& a, std::vector<ModeMeter>& out) {
    const bool on = live(a);
    const dect2::MuseTelemetry& t = a.rx.muse;
    out.push_back({"PICTURE  dB", "%.1f", on ? t.snrDb : 0, 0, 40, !on ? 0 : t.snrDb >= 25 ? 1 : t.snrDb >= 15 ? 2 : 3});
    out.push_back({"LINE SYNC  %", "%.0f", on ? t.syncQuality * 100 : 0, 0, 100, !on ? 0 : t.syncQuality > 0.95f ? 1 : t.syncQuality > 0.6f ? 2 : 3});
}

} // namespace

extern const ModeUi kMuseUi;
const ModeUi kMuseUi = {
    .sideTitle = "SIGNAL",
    .tabName = "Video",
    .tabIcon = Ic::Tv,
    .tab = tab,
    .receiver = receiver,
    .stream = false,
    .list = list,
    .status = status,
    .summary = summary,
    .meters = meters,
};
