// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// "Record on decode" and its list window "Triggered recordings". The rules and the clip planner are core/src/trigger; this file feeds them every decode
// event (the engine's trigger hook), saves the clip from the Rewind memory when a window has ended (so the seconds before the first match are in it and the
// post-trigger seconds keep extending while matches keep coming), adds the SigMF annotation, writes the audio around the event when the radio plays it,
// applies the disk limit and keeps the list (recordings/triggered/triggered.tsv). Off by default; it needs the Rewind memory on.
#include "../app.h"
#include "i18n/i18n.h"
#include "platform/platform.h"
#include "../state/recdir.h"
#include "../state/receivers.h"
#include "dect2/audio/clip_ring.h"
#include "dect2/automation/engine.h"
#include "dect2/common/diag.h"
#include "dect2/common/u8file.h"
#include "dect2/trigger/trigger.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace tg = dect2::trigger;
namespace au = dect2::automation;
namespace fs = std::filesystem;

namespace {

struct Entry { double time = 0; std::string mode, rule, text, path, audio; uint64_t bytes = 0; };

struct State {
    bool on = false, started = false, loaded = false;
    tg::Settings set;
    std::vector<tg::Rule> rules;
    std::mutex mu;                 // the decoder thread feeds the planner
    tg::Planner planner;
    std::deque<tg::Clip> pending;  // ended windows waiting for the Rewind save
    bool saving = false;
    tg::Clip cur; std::string curPath; double curAt = 0;
    std::vector<Entry> list;
    std::string msg;
    int sel = -1;
    tg::Rule edit; bool editing = false; int editIdx = -1;
} S;

std::string clean(std::string s) { for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' '; return s; }

std::string folder() { return recordingsDir() + "/triggered"; }

void persist() {
    plat::Prefs& d = plat::prefs();
    d.setB("trigOn", S.on); d.setD("trigPre", S.set.preSec); d.setD("trigPost", S.set.postSec); d.setI("trigMaxClips", S.set.maxClips); d.setI("trigMaxMB", (long)(S.set.maxBytes >> 20));
    std::string t;
    for (const tg::Rule& r : S.rules) t += clean(r.name) + "\t" + (r.enabled ? "1" : "0") + "\t" + tg::kindName(r.kind) + "\t" + clean(r.mode) + "\t" + clean(r.column) + "\t" + clean(r.pattern) + "\n";
    d.setS("trigRules", t);
}

void applyHook() {
    bool any = false;
    for (const tg::Rule& r : S.rules) if (r.enabled && tg::ruleProblem(r).empty()) any = true;
    if (S.on && any) {
        au::global().setTrigger([](const au::Event& e) {
            std::lock_guard<std::mutex> lk(S.mu);
            for (const tg::Rule& r : S.rules) {
                std::string m;
                if (tg::matchEvent(r, e, m)) S.planner.onMatch(e.time > 0 ? e.time : au::wallNow(), r.name, m, e.mode, e.freqHz);
            }
        }, au::kAllFamilies);
    } else au::global().setTrigger(nullptr, 0);
}

void load() {
    plat::Prefs& d = plat::prefs();
    S.on = d.getB("trigOn", false);
    S.set.preSec = std::max(0.0, std::min(600.0, d.getD("trigPre", 5)));
    S.set.postSec = std::max(0.0, std::min(600.0, d.getD("trigPost", 10)));
    S.set.maxClips = (int)std::max(0L, std::min(100000L, d.getI("trigMaxClips", 200)));
    S.set.maxBytes = (uint64_t)std::max(0L, d.getI("trigMaxMB", 0)) << 20;
    std::istringstream in(d.getS("trigRules", ""));
    std::string line;
    S.rules.clear();
    while (std::getline(in, line)) {
        std::vector<std::string> f; size_t p = 0;
        for (;;) { size_t q = line.find('\t', p); f.push_back(line.substr(p, q == std::string::npos ? q : q - p)); if (q == std::string::npos) break; p = q + 1; }
        if (f.size() < 6) continue;
        tg::Rule r; r.name = f[0]; r.enabled = f[1] == "1"; r.mode = f[3]; r.column = f[4]; r.pattern = f[5];
        if (!tg::kindFromName(f[2], r.kind)) continue;
        r.id = std::to_string(S.rules.size());
        S.rules.push_back(r);
    }
    std::ifstream tsv(dect2::u8file(folder() + "/triggered.tsv"));
    while (std::getline(tsv, line)) {
        std::vector<std::string> f; size_t p = 0;
        for (;;) { size_t q = line.find('\t', p); f.push_back(line.substr(p, q == std::string::npos ? q : q - p)); if (q == std::string::npos) break; p = q + 1; }
        if (f.size() < 7) continue;
        Entry e; e.time = atof(f[0].c_str()); e.mode = f[1]; e.rule = f[2]; e.text = f[3]; e.path = f[4]; e.audio = f[5]; e.bytes = strtoull(f[6].c_str(), nullptr, 10);
        std::error_code ec;
        if (fs::exists(dect2::u8file(e.path), ec)) S.list.push_back(e);
    }
    S.loaded = true;
}

void saveList() {
    std::error_code ec;
    fs::create_directories(dect2::u8file(folder()), ec);
    std::ofstream o(dect2::u8file(folder() + "/triggered.tsv"), std::ios::trunc);
    if (!o) { DIAG(528406, "The list of triggered recordings could not be written to %s, so it will be empty after a restart.", folder().c_str()); return; }
    for (const Entry& e : S.list) o << e.time << '\t' << clean(e.mode) << '\t' << clean(e.rule) << '\t' << clean(e.text) << '\t' << clean(e.path) << '\t' << clean(e.audio) << '\t' << e.bytes << '\n';
}

std::string stamp(double t) {
    time_t tt = (time_t)t; struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &tt);
#else
    gmtime_r(&tt, &tmv);
#endif
    char b[40]; strftime(b, sizeof b, "%Y%m%d-%H%M%S", &tmv); return b;
}

std::string localStamp(double t) {
    time_t tt = (time_t)t; struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    char b[40]; strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tmv); return b;
}

bool writeWav(const std::string& path, const std::vector<int16_t>& s, int rate) {
    FILE* f = fopen(dect2::u8file(path).string().c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    const uint32_t n = (uint32_t)(s.size() * 2);
    fwrite("RIFF", 1, 4, f); u32(36 + n); fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    fwrite("data", 1, 4, f); u32(n); fwrite(s.data(), 2, s.size(), f);
    return fclose(f) == 0;
}

void enforceLimit() {
    std::vector<tg::ClipFile> files;
    for (const Entry& e : S.list) files.push_back({e.path, e.bytes, e.time});
    for (const std::string& p : tg::planEviction(files, S.set.maxClips, S.set.maxBytes)) {
        std::error_code ec;
        for (const Entry& e : S.list) if (e.path == p) {
            fs::remove(dect2::u8file(p), ec);
            fs::remove(dect2::u8file(fs::path(p).replace_extension(".sigmf-meta").string()), ec);
            fs::remove(dect2::u8file(fs::path(p).replace_extension(".sigmf-data").string()), ec);
            if (!e.audio.empty()) fs::remove(dect2::u8file(e.audio), ec);
        }
        S.list.erase(std::remove_if(S.list.begin(), S.list.end(), [&](const Entry& e) { return e.path == p; }), S.list.end());
    }
}

void finish(App& a, const dect2::TimeMachineStats& st) {
    const tg::Clip& c = S.cur;
    Entry e; e.time = c.start; e.mode = c.mode; e.path = S.curPath;
    e.rule = c.matches.empty() ? "" : c.matches[0].rule; e.text = c.matches.empty() ? "" : c.matches[0].text;
    std::error_code ec;
    const uintmax_t sz = fs::file_size(dect2::u8file(S.curPath), ec);
    e.bytes = ec ? 0 : (uint64_t)sz;
    const std::string metaPath = fs::path(S.curPath).replace_extension(".sigmf-meta").string();
    std::ifstream mi(dect2::u8file(metaPath));
    if (mi) {   // the trigger goes into the SigMF annotations
        std::stringstream ss; ss << mi.rdbuf(); mi.close();
        const double rate = st.storedRateHz > 0 ? st.storedRateHz : 1;
        const std::string out = tg::sigmfAddTriggerAnnotations(ss.str(), c, rate, (uint64_t)std::max(0.0, st.lastSeconds * rate));
        std::ofstream mo(dect2::u8file(metaPath), std::ios::trunc);
        if (mo) mo << out; else DIAG(641027, "The SigMF file %s of a triggered recording could not be updated with the trigger, so the clip has no annotation.", metaPath.c_str());
    }
    dect2::AudioClipRing& ring = dect2::AudioClipRing::instance();
    if (ring.enabled() && ring.audioSeen()) {   // the sound around the event, when the radio plays it and the audio memory ("Radio clips") is on
        std::vector<int16_t> pcm; int rate = 0;
        const double now = au::wallNow();
        if (ring.snapshot(now - c.start, std::max(0.0, now - c.end), pcm, rate) && !pcm.empty()) {
            const std::string ap = fs::path(S.curPath).replace_extension(".wav").string();
            if (writeWav(ap, pcm, rate)) { e.audio = ap; e.bytes += pcm.size() * 2; }
        }
    }
    S.list.push_back(e);
    enforceLimit();
    saveList();
    a.engine.log("record on decode: saved " + S.curPath + (c.matches.empty() ? "" : " (" + c.matches[0].rule + ": " + c.matches[0].text + ")"));
}

}  // namespace

// every frame: finished windows are saved one at a time from the Rewind memory
void triggerTick(App& a) {
    if (!S.loaded) { load(); applyHook(); }
    if (a.rxId != 1) return;
    std::vector<tg::Clip> done;
    const dect2::TimeMachineStats st = a.engine.timeMachineStats();
    {
        std::lock_guard<std::mutex> lk(S.mu);
        S.planner.setSettings([&] { tg::Settings s = S.set; s.ringSec = st.enabled ? st.windowSeconds : 0; return s; }());
        done = S.planner.poll(au::wallNow());
    }
    for (tg::Clip& c : done) S.pending.push_back(std::move(c));
    if (S.saving && !st.saving) {
        S.saving = false;
        if (!st.error.empty()) { DIAG(795134, "A triggered recording could not be saved (%s), so that clip is missing.", st.error.c_str()); S.msg = st.error; }
        else finish(a, st);
    }
    if (!S.saving && !st.saving && !S.pending.empty()) {
        if (!S.on || !st.enabled) {
            DIAG(317662, "A decode matched a Record on decode rule but the Rewind memory is off, so no clip was saved. Switch the Rewind memory on.");
            S.msg = "the Rewind memory is off"; S.pending.clear(); return;
        }
        S.cur = S.pending.front(); S.pending.pop_front();
        const double now = au::wallNow();
        const std::string mode = clean(S.cur.mode.empty() ? "decode" : S.cur.mode);
        std::string safe; for (char ch : mode) safe += (isalnum((unsigned char)ch) ? ch : '-');
        S.curPath = folder() + "/trig-" + stamp(S.cur.start) + "-" + safe + ".cs8";
        std::error_code ec;
        fs::create_directories(dect2::u8file(folder()), ec);
        std::string note;
        if (a.engine.timeMachineSaveTo(S.curPath, std::max(0.0, now - S.cur.start), 0, note)) { S.saving = true; S.curAt = now; }
        else { DIAG(902741, "A triggered recording could not be started: %s.", note.c_str()); S.msg = note; }
    }
}

void triggerWindow(App& a) {
    if (a.rxId != 1) { if (App* f = receiverById(1)) { f->triggerOpen = a.triggerOpen; triggerWindow(*f); a.triggerOpen = f->triggerOpen; } return; }
    if (!a.triggerOpen) return;
    firstWindowSize(760 * gUi, 520 * gUi);
    if (!ImGui::Begin(trw("Triggered recordings"), &a.triggerOpen)) { ImGui::End(); return; }
    bool ch = false;
    if (ImGui::Checkbox(tr("Record when a decode matches a rule"), &S.on)) { ch = true; applyHook(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Saves the radio's samples (and the sound, when it plays) from a few seconds before to a few seconds after any decoded message that matches one of the rules below. Off until you switch it on."));
    const dect2::TimeMachineStats st = a.engine.timeMachineStats();
    if (S.on && !st.enabled) ImGui::TextColored(pal::warnAmber(), "%s", tr("The Rewind memory is off, so there are no seconds before the match to save. Switch it on in the Rewind window."));
    ImGui::SetNextItemWidth(160 * gUi);
    { float v = (float)S.set.preSec; if (ImGui::SliderFloat(tr("Before (s)"), &v, 0, 120, "%.0f")) { S.set.preSec = v; ch = true; } }
    ImGui::SameLine(); ImGui::SetNextItemWidth(160 * gUi);
    { float v = (float)S.set.postSec; if (ImGui::SliderFloat(tr("After (s)"), &v, 0, 300, "%.0f")) { S.set.postSec = v; ch = true; } }
    ImGui::SetNextItemWidth(120 * gUi);
    if (ImGui::InputInt(tr("Keep at most (clips)"), &S.set.maxClips)) { S.set.maxClips = std::max(0, S.set.maxClips); ch = true; }
    ImGui::SameLine(); ImGui::SetNextItemWidth(120 * gUi);
    { int mb = (int)(S.set.maxBytes >> 20); if (ImGui::InputInt(tr("or (MB, 0 = no limit)"), &mb)) { S.set.maxBytes = (uint64_t)std::max(0, mb) << 20; ch = true; } }
    ImGui::TextDisabled("%s", (std::string(tr("The oldest clips are deleted first. Folder:")) + " " + folder()).c_str());
    ImGui::Separator();
    ImGui::TextUnformatted(tr("Rules"));
    int del = -1;
    for (size_t i = 0; i < S.rules.size(); i++) {
        tg::Rule& r = S.rules[i];
        ImGui::PushID((int)i);
        if (ImGui::Checkbox("##on", &r.enabled)) { ch = true; applyHook(); }
        ImGui::SameLine();
        const std::string prob = tg::ruleProblem(r);
        ImGui::Text("%s  [%s%s%s]  %s", r.name.c_str(), tg::kindName(r.kind), r.mode.empty() ? "" : ", ", r.mode.c_str(), r.pattern.c_str());
        if (!prob.empty()) { ImGui::SameLine(); ImGui::TextColored(pal::badRed(), "%s", prob.c_str()); }
        ImGui::SameLine(); if (ImGui::SmallButton(tr("Edit"))) { S.edit = r; S.editing = true; S.editIdx = (int)i; }
        ImGui::SameLine(); if (ImGui::SmallButton(tr("Delete"))) del = (int)i;
        ImGui::PopID();
    }
    if (del >= 0) { S.rules.erase(S.rules.begin() + del); ch = true; applyHook(); }
    if (ImGui::SmallButton(tr("Add a rule"))) { S.edit = tg::Rule(); S.edit.name = tr("New rule"); S.editing = true; S.editIdx = -1; }
    if (S.editing) {
        ImGui::BeginChild("##trigedit", ImVec2(0, 130 * gUi), true);
        char nm[96], md[64], col[64], pt[256];
        snprintf(nm, sizeof nm, "%s", S.edit.name.c_str()); snprintf(md, sizeof md, "%s", S.edit.mode.c_str()); snprintf(col, sizeof col, "%s", S.edit.column.c_str()); snprintf(pt, sizeof pt, "%s", S.edit.pattern.c_str());
        if (ImGui::InputText(tr("Name"), nm, sizeof nm)) S.edit.name = nm;
        static const char* kinds[] = {"Any decode", "Text contains", "Regular expression", "Call sign", "ICAO / MMSI / talkgroup / capcode (equals)"};
        int k = (int)S.edit.kind;
        ImGui::SetNextItemWidth(320 * gUi);
        if (ImGui::Combo(tr("Match"), &k, kinds, 5)) S.edit.kind = (tg::Kind)k;
        if (S.edit.kind != tg::Kind::AnyDecode) { if (ImGui::InputText(tr("Look for"), pt, sizeof pt)) S.edit.pattern = pt; }
        if (ImGui::InputText(tr("Only in mode (empty = all)"), md, sizeof md)) S.edit.mode = md;
        if (S.edit.kind != tg::Kind::AnyDecode && ImGui::InputText(tr("Only in column (empty = usual ones)"), col, sizeof col)) S.edit.column = col;
        if (ImGui::Button(tr("Save rule"))) {
            if (S.editIdx >= 0) S.rules[S.editIdx] = S.edit; else { S.edit.id = std::to_string(S.rules.size()); S.rules.push_back(S.edit); }
            S.editing = false; ch = true; applyHook();
        }
        ImGui::SameLine(); if (ImGui::Button(tr("Cancel"))) S.editing = false;
        ImGui::EndChild();
    }
    ImGui::Separator();
    ImGui::Text("%s", tr("Triggered recordings"));
    if (!S.msg.empty()) { ImGui::SameLine(); ImGui::TextColored(pal::warnAmber(), "%s", S.msg.c_str()); }
    ImGui::SameLine(); if (ImGui::SmallButton(tr("Open folder"))) { std::error_code ec; fs::create_directories(dect2::u8file(folder()), ec); dect2::openUrl(folder()); }
    if (ImGui::BeginTable("##trigtab", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable, ImVec2(0, 0))) {
        ImGui::TableSetupColumn(tr("Time")); ImGui::TableSetupColumn(tr("Mode")); ImGui::TableSetupColumn(tr("Rule and match"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Size")); ImGui::TableSetupColumn(tr("Open"));
        ImGui::TableHeadersRow();
        for (int i = (int)S.list.size() - 1; i >= 0; i--) {
            const Entry& e = S.list[i];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(localStamp(e.time).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(e.mode.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted((e.rule + ": " + e.text).c_str());
            ImGui::TableNextColumn(); ImGui::Text("%.1f MB", e.bytes / 1048576.0);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton(tr("Folder"))) dect2::openUrl(e.path.substr(0, e.path.find_last_of("/\\")));
            if (!e.audio.empty()) { ImGui::SameLine(); if (ImGui::SmallButton(tr("Play"))) dect2::openUrl(e.audio); }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ch) persist();
    ImGui::End();
}
