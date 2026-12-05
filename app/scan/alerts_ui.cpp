// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan alerts UI: the rule list and editor in the Learn tab, and the run of the rules when the Hunt proves a hit. Matching, cooldown and the
// payload are in core/include/dect2/scan/alerts.h. Actions: system notification, sound (the cue tone), webhook POST (off the UI thread).
#include "alerts_ui.h"
#include "../app.h"
#include "../panels/automation_internal.h"
#include "../platform/platform.h"
#include "dect2/audio/sound_cues.h"
#include "dect2/scan/alerts.h"
#include "hunt_vm.h"
#include <chrono>
#include <cstdio>
#include <thread>

using dect2::scan::AlertFire;
using dect2::scan::AlertHit;
using dect2::scan::AlertRule;

namespace {

constexpr const char* kPrefKey = "scanAlerts";

std::vector<AlertRule>& rules() {
    static std::vector<AlertRule> v;
    static bool loaded = false;
    if (!loaded) { loaded = true; v = dect2::scan::decodeAlertRules(plat::prefs().getS(kPrefKey, "")); }
    return v;
}
void saveRules() { plat::prefs().setS(kPrefKey, dect2::scan::encodeAlertRules(rules())); }

// the form state: one rule being added or edited (gEdit: index, -1 = a new rule)
bool gOpen = false;
int gEdit = -1;
AlertRule gDraft;
double gLoMhz = 0, gHiMhz = 0;
int gCooldown = 60;
std::string gErr;

void textField(const char* label, std::string& s) {
    char buf[2048];
    std::snprintf(buf, sizeof buf, "%s", s.c_str());
    if (ImGui::InputText(label, buf, sizeof buf)) s = buf;
}

void openDraft(int idx) {
    gOpen = true;
    gEdit = idx;
    gErr.clear();
    gDraft = idx >= 0 ? rules()[idx] : AlertRule();
    if (idx < 0) { gDraft.name = "Alert " + std::to_string(rules().size() + 1); gDraft.actNotify = true; }
    gLoMhz = gDraft.loHz / 1e6;
    gHiMhz = gDraft.hiHz / 1e6;
    gCooldown = (int)gDraft.cooldownSec;
}

// one line for the list: "461.0375 MHz  mode dmr  tag ops  "keyword""
std::string summary(const AlertRule& r) {
    char b[64];
    if (r.isRange) std::snprintf(b, sizeof b, "%.4f-%.4f MHz", r.loHz / 1e6, r.hiHz / 1e6);
    else std::snprintf(b, sizeof b, "%.4f MHz", r.loHz / 1e6);
    std::string s = b;
    if (!r.mode.empty()) s += "  " + r.mode;
    if (!r.tag.empty()) s += "  tag " + r.tag;
    if (!r.keyword.empty()) s += "  \"" + r.keyword + "\"";
    if (r.newFrequencyOnly) s += "  new";
    return s;
}

// Save: checks the draft first; the message stays on the form when something is missing.
void saveDraft() {
    if (gDraft.isRange ? (gLoMhz <= 0 || gHiMhz <= 0) : gLoMhz <= 0) { gErr = tr("Enter a frequency above 0"); return; }
    if (!gDraft.actNotify && !gDraft.actSound && !gDraft.actWebhook) { gErr = tr("Pick at least one action"); return; }
    if (gDraft.actWebhook && !dect2::scan::alertWebhookUrlOk(gDraft.webhookUrl)) { gErr = tr("Webhook URL must start with http:// or https://"); return; }
    gDraft.loHz = gLoMhz * 1e6;
    gDraft.hiHz = gHiMhz * 1e6;
    gDraft.cooldownSec = gCooldown < 0 ? 0 : gCooldown;
    if (gDraft.name.empty()) gDraft.name = "Alert";
    if (gEdit < 0) rules().push_back(gDraft);
    else { gDraft.lastFiredSec = rules()[gEdit].lastFiredSec; rules()[gEdit] = gDraft; }
    saveRules();
    gOpen = false;
}

void form() {
    ImGui::Separator();
    textField(tr("Name"), gDraft.name);
    ImGui::Checkbox(tr("Frequency range"), &gDraft.isRange);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Off: one frequency (within 4 kHz). On: a range of frequencies."));
    if (gDraft.isRange) {
        ImGui::InputDouble(tr("From MHz"), &gLoMhz, 0, 0, "%.4f");
        ImGui::InputDouble(tr("To MHz"), &gHiMhz, 0, 0, "%.4f");
    } else {
        ImGui::InputDouble(tr("Frequency MHz"), &gLoMhz, 0, 0, "%.4f");
    }
    textField(tr("Mode (any)"), gDraft.mode);
    textField(tr("Tag (any)"), gDraft.tag);
    textField(tr("Transcript keyword"), gDraft.keyword);
    ImGui::Checkbox(tr("First hit on this frequency only"), &gDraft.newFrequencyOnly);
    ImGui::Checkbox(tr("Notify"), &gDraft.actNotify);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Sound"), &gDraft.actSound);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Webhook"), &gDraft.actWebhook);
    if (gDraft.actWebhook) textField(tr("Webhook URL"), gDraft.webhookUrl);
    ImGui::InputInt(tr("Cooldown (s)"), &gCooldown);
    if (!gErr.empty()) ImGui::TextUnformatted(gErr.c_str());
    if (ImGui::Button(tr("Save"))) saveDraft();
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel"))) gOpen = false;
    if (gEdit >= 0) {
        ImGui::SameLine();
        if (ImGui::Button(tr("Delete"))) {
            rules().erase(rules().begin() + gEdit);
            saveRules();
            gOpen = false;
        }
    }
}

}  // namespace

void alertsSection(App& a) {
    (void)a;
    std::vector<AlertRule>& rs = rules();
    ImGui::TextUnformatted(tr("Alerts"));
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Runs when the Hunt proves a hit that matches a rule. Nothing is sent unless a rule is here."));
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Add rule"))) openDraft(-1);
    for (size_t i = 0; i < rs.size(); i++) {
        ImGui::PushID((int)i);
        bool on = rs[i].enabled;
        if (ImGui::Checkbox("##on", &on)) { rs[i].enabled = on; saveRules(); }
        ImGui::SameLine();
        ImGui::TextUnformatted(rs[i].name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", summary(rs[i]).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Edit"))) openDraft((int)i);
        ImGui::PopID();
    }
    if (gOpen) form();
}

void alertsOnProvenHit(App& a, double freqHz, const std::string& mode, bool newFrequency) {
    if (rules().empty()) return;
    AlertHit h;
    h.freqHz = freqHz;
    h.mode = mode;
    h.newFrequency = newFrequency;
    h.unixMs = (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    for (const AlertFire& f : dect2::scan::evaluateAlerts(rules(), h, ImGui::GetTime())) {
        const AlertRule& r = rules()[f.rule];
        if (f.notify) plat::notify(std::string(tr("Scan alert")), r.name + "  " + huntvm::mhzText(freqHz, 4) + " MHz  " + mode);
        if (f.sound) automationapp::playCue(a, dect2::cues::tune(dect2::cues::Cue::SignalFound, 48000), 0.5f);
        if (f.webhook) {
            const std::string url = r.webhookUrl, body = dect2::scan::alertPayloadJson(r, h);
            std::thread([url, body] { plat::postJson(url, body, "OnAir SDR (scan alerts)"); }).detach();
        }
    }
}
