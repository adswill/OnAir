// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// "RadioReference..." in the Memory panel: US lists by ZIP code through the RadioReference web service (the user's own account and key, kept in
// OnAir's settings on this computer, never in the program), UK lists from a CSV file. What comes back goes to the ordinary import preview
// (tick boxes, duplicates, merge rule) before anything is added. The names then show on the waterfall like any memory (autolabel.cpp).
#include "memory_ui.h"
#include "../ui/ui_common.h"
#include "../platform/platform.h"
#include "../ui/theme.h"
#include "dect2/channels/radioreference.h"
#include "dect2/common/u8file.h"
#include <atomic>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

namespace {
using dect2::Memory;

struct Job {                       // shared with the worker so a closed window never leaves it writing into freed memory
    std::atomic<bool> done{false};
    std::vector<Memory> mems;
    std::string error;
};

struct S {
    bool open = false, loaded = false;
    char user[96] = "", pass[96] = "", key[96] = "", zip[16] = "";
    std::shared_ptr<Job> job;
    std::string msg;
    bool msgBad = false;
} s;

void load() {
    if (s.loaded) return;
    s.loaded = true;
    plat::Prefs& p = plat::basePrefs();
    snprintf(s.user, sizeof s.user, "%s", p.getS("rr.user", "").c_str());
    snprintf(s.pass, sizeof s.pass, "%s", p.getS("rr.password", "").c_str());
    snprintf(s.key, sizeof s.key, "%s", p.getS("rr.appKey", "").c_str());
    snprintf(s.zip, sizeof s.zip, "%s", p.getS("rr.zip", "").c_str());
}
void save() {
    plat::Prefs& p = plat::basePrefs();
    p.setS("rr.user", s.user); p.setS("rr.password", s.pass); p.setS("rr.appKey", s.key); p.setS("rr.zip", s.zip);
    p.flush();
}

void fail(const std::string& m) { s.msg = m; s.msgBad = true; }

}  // namespace

namespace memui {

void radioReferenceButton() {
    if (ImGui::Button(tr("RadioReference..."))) { s.open = true; s.msg.clear(); }
    if (ImGui::IsItemHovered()) wrapTooltip(380 * gUi, tr("Brings in the frequencies of a US county (with your own RadioReference account) or a UK list from a CSV file. You see them in a list first and pick what to keep."));
}

void radioReferencePopup(dect2::MemoryBank& b) {
    if (s.open) { load(); ImGui::OpenPopup("##memrr"); s.open = false; }
    ImGui::SetNextWindowSize(ImVec2(520 * gUi, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("##memrr", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool busy = s.job && !s.job->done;
    if (s.job && s.job->done) {   // the worker is finished: take its result
        std::shared_ptr<Job> j = std::move(s.job);
        s.job.reset();
        if (!j->error.empty()) fail(j->error);
        else if (j->mems.empty()) fail(tr("Nothing found for that ZIP code."));
        else {
            const std::string zip = s.zip;
            previewMemories(b, j->mems, std::string("RadioReference ") + zip);
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
    }

    helpHint(tr("United States"), tr("Needs your own RadioReference premium account and your own application key from RadioReference. OnAir SDR does not include a key. They stay in OnAir SDR's settings on this computer and are sent only to RadioReference."));
    bool ch = false;
    ImGui::SetNextItemWidth(220 * gUi); ch |= ImGui::InputText(tr("User name"), s.user, sizeof s.user);
    ImGui::SetNextItemWidth(220 * gUi); ch |= ImGui::InputText(tr("Password"), s.pass, sizeof s.pass, ImGuiInputTextFlags_Password);
    ImGui::SetNextItemWidth(220 * gUi); ch |= ImGui::InputText(tr("Application key"), s.key, sizeof s.key, ImGuiInputTextFlags_Password);
    ImGui::SetNextItemWidth(100 * gUi); ch |= ImGui::InputText(tr("ZIP code"), s.zip, sizeof s.zip);
    if (ch) save();
    std::string zipNorm;
    const dect2::RrCredentials cred{s.user, s.pass, s.key};
    const bool can = cred.ready() && dect2::rrValidateUsZip(s.zip, zipNorm) && !busy;
    if (!can) ImGui::BeginDisabled();
    if (ImGui::Button(busy ? tr("Fetching...") : tr("Get the county's frequencies"))) {
        s.msg.clear();
        auto j = std::make_shared<Job>();
        s.job = j;
        std::thread([j, cred, zipNorm] {
            dect2::RrError err;
            if (!dect2::rrFetchUsZip(dect2::rrCurlTransport(), cred, zipNorm, j->mems, err)) j->error = err.text.empty() ? "RadioReference did not answer." : err.text;
            j->done = true;
        }).detach();
    }
    if (!can) ImGui::EndDisabled();

    ImGui::Separator();
    helpHint(tr("United Kingdom"), tr("Save the list from radioreferenceuk.co.uk as a CSV file, then load it here."));
    if (busy) ImGui::BeginDisabled();
    if (ImGui::Button(tr("Load CSV..."))) {
        const std::string p = openFileDialog();
        if (!p.empty()) {
            std::ifstream f(dect2::u8file(p), std::ios::binary);
            std::stringstream ss;
            ss << f.rdbuf();
            if (!f) fail(std::string(tr("Could not read ")) + p);
            else {
                dect2::MemoryLoadReport rep;
                std::vector<Memory> v = dect2::rrParseCsv(ss.str(), "RadioReference UK", rep);
                if (v.empty()) fail(rep.error.empty() ? tr("No frequencies found in that file.") : rep.error);
                else {
                    previewMemories(b, v, p);
                    ImGui::CloseCurrentPopup();
                }
            }
        }
    }
    if (busy) ImGui::EndDisabled();

    if (!s.msg.empty()) { ImGui::Spacing(); ImGui::TextColored(s.msgBad ? pal::badRed() : pal::okGreen(), "%s", s.msg.c_str()); }
    ImGui::Spacing();
    if (ImGui::Button(tr("Close")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

}  // namespace memui
