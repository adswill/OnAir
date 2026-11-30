// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan alerts (4.9): rules that fire when the scan hears what the user asked for. Pure logic, no UI and no network: the caller carries out
// the actions (system notification, sound, webhook). Nothing fires unless a rule was added.
//  - A rule has one match (a frequency within kAlertFreqTolHz, or a range) and optional conditions that must all hold: mode, tag,
//    transcript keyword (case-insensitive substring), first hit ever on that frequency.
//  - Each rule has its own cooldown: after it fires it stays quiet for cooldownSec, however busy the channel is.
//  - alertPayloadJson() is the body of the webhook POST.
//  - encodeRules()/decodeRules() keep the rules in one preference string (runtime state such as the cooldown is not kept).
// Tests: tests/scan/test_scan_alerts.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace dect2::scan {

constexpr double kAlertFreqTolHz = 4000;   // a frequency rule matches a hit this close to its frequency (the Hunt list merges within 4 kHz too)

struct AlertRule {
    std::string name;
    bool enabled = true;
    bool isRange = false;              // false: frequency loHz; true: loHz..hiHz
    double loHz = 0, hiHz = 0;
    std::string mode;                  // empty: any mode (case-insensitive)
    std::string tag;                   // empty: any tag (case-insensitive)
    std::string keyword;               // empty: no keyword; else a case-insensitive substring of the transcript
    bool newFrequencyOnly = false;     // only the first hit ever on the frequency
    bool actNotify = false, actSound = false, actWebhook = false;
    std::string webhookUrl;
    double cooldownSec = 60;
    double lastFiredSec = -1e18;       // runtime only: when the rule last fired
};

struct AlertHit {
    double freqHz = 0;
    std::string mode, tag, transcript;
    bool newFrequency = false;
    int64_t unixMs = 0;
};

struct AlertFire {
    size_t rule = 0;                   // index into the rules
    bool notify = false, sound = false, webhook = false;
};

inline std::string alertLowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}
inline bool alertEqualCI(const std::string& a, const std::string& b) { return alertLowerAscii(a) == alertLowerAscii(b); }
inline bool alertContainsCI(const std::string& hay, const std::string& needle) {
    return alertLowerAscii(hay).find(alertLowerAscii(needle)) != std::string::npos;
}

inline bool alertFreqMatches(const AlertRule& r, double hz) {
    if (r.isRange) return hz >= std::min(r.loHz, r.hiHz) && hz <= std::max(r.loHz, r.hiHz);
    return std::fabs(hz - r.loHz) <= kAlertFreqTolHz;
}

// True when the rule is enabled and every condition it has holds for the hit.
inline bool alertRuleMatches(const AlertRule& r, const AlertHit& h) {
    if (!r.enabled || !alertFreqMatches(r, h.freqHz)) return false;
    if (!r.mode.empty() && !alertEqualCI(r.mode, h.mode)) return false;
    if (!r.tag.empty() && !alertEqualCI(r.tag, h.tag)) return false;
    if (!r.keyword.empty() && !alertContainsCI(h.transcript, r.keyword)) return false;
    if (r.newFrequencyOnly && !h.newFrequency) return false;
    return true;
}

// The rules that fire for this hit at nowSec, in rule order. A rule that fires starts its cooldown; a rule still cooling down does not fire.
// A rule with no action switched on never fires.
inline std::vector<AlertFire> evaluateAlerts(std::vector<AlertRule>& rules, const AlertHit& h, double nowSec) {
    std::vector<AlertFire> out;
    for (size_t i = 0; i < rules.size(); i++) {
        AlertRule& r = rules[i];
        const bool webhook = r.actWebhook && !r.webhookUrl.empty();
        if (!r.actNotify && !r.actSound && !webhook) continue;
        if (!alertRuleMatches(r, h)) continue;
        if (nowSec - r.lastFiredSec < r.cooldownSec) continue;
        r.lastFiredSec = nowSec;
        AlertFire f;
        f.rule = i; f.notify = r.actNotify; f.sound = r.actSound; f.webhook = webhook;
        out.push_back(f);
    }
    return out;
}

inline std::string alertJsonEscape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o += (char)c;
        }
    }
    return o;
}

// The webhook body: one JSON object per fired alert.
inline std::string alertPayloadJson(const AlertRule& r, const AlertHit& h) {
    char freq[32], t[32];
    std::snprintf(freq, sizeof freq, "%.0f", h.freqHz);
    std::snprintf(t, sizeof t, "%lld", (long long)h.unixMs);
    std::string j = "{\"event\":\"scan_alert\",\"rule\":\"" + alertJsonEscape(r.name) + "\",\"freq_hz\":" + freq;
    j += ",\"mode\":\"" + alertJsonEscape(h.mode) + "\",\"tag\":\"" + alertJsonEscape(h.tag) + "\"";
    j += ",\"transcript\":\"" + alertJsonEscape(h.transcript) + "\",\"new_frequency\":" + (h.newFrequency ? "true" : "false");
    j += ",\"time_unix_ms\":" + std::string(t) + "}";
    return j;
}

// http:// or https:// followed by a host, no spaces, not too long.
inline bool alertWebhookUrlOk(const std::string& u) {
    const bool scheme = u.rfind("https://", 0) == 0 || u.rfind("http://", 0) == 0;
    return scheme && u.size() <= 2048 && u.find(' ') == std::string::npos && u.find('\t') == std::string::npos;
}

// ---- storage: one rule per line, 14 tab-separated fields; text fields escape \ tab and newline
inline std::string alertEscapeField(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\t') o += "\\t";
        else if (c == '\n') o += "\\n";
        else o += c;
    }
    return o;
}
inline std::string alertUnescapeField(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char n = s[++i];
            o += n == 't' ? '\t' : n == 'n' ? '\n' : n;
        } else o += s[i];
    }
    return o;
}
inline std::string encodeAlertRules(const std::vector<AlertRule>& rules) {
    std::string out;
    char num[2][32];
    for (const AlertRule& r : rules) {
        std::snprintf(num[0], sizeof num[0], "%.17g", r.loHz);
        std::snprintf(num[1], sizeof num[1], "%.17g", r.hiHz);
        char cool[32];
        std::snprintf(cool, sizeof cool, "%.17g", r.cooldownSec);
        const std::string f[14] = {alertEscapeField(r.name), r.enabled ? "1" : "0", r.isRange ? "1" : "0", num[0], num[1],
                                   alertEscapeField(r.mode), alertEscapeField(r.tag), alertEscapeField(r.keyword),
                                   r.newFrequencyOnly ? "1" : "0", r.actNotify ? "1" : "0", r.actSound ? "1" : "0",
                                   r.actWebhook ? "1" : "0", alertEscapeField(r.webhookUrl), cool};
        for (int i = 0; i < 14; i++) { out += f[i]; out += i < 13 ? "\t" : "\n"; }
    }
    return out;
}
inline std::vector<AlertRule> decodeAlertRules(const std::string& text) {
    std::vector<AlertRule> rules;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        const std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        std::vector<std::string> f;
        size_t s = 0;
        for (;;) {
            const size_t tab = line.find('\t', s);
            f.push_back(line.substr(s, tab == std::string::npos ? std::string::npos : tab - s));
            if (tab == std::string::npos) break;
            s = tab + 1;
        }
        if (f.size() != 14) continue;   // a damaged line is skipped, the others still load
        AlertRule r;
        r.name = alertUnescapeField(f[0]);
        r.enabled = f[1] == "1";
        r.isRange = f[2] == "1";
        r.loHz = std::strtod(f[3].c_str(), nullptr);
        r.hiHz = std::strtod(f[4].c_str(), nullptr);
        r.mode = alertUnescapeField(f[5]);
        r.tag = alertUnescapeField(f[6]);
        r.keyword = alertUnescapeField(f[7]);
        r.newFrequencyOnly = f[8] == "1";
        r.actNotify = f[9] == "1";
        r.actSound = f[10] == "1";
        r.actWebhook = f[11] == "1";
        r.webhookUrl = alertUnescapeField(f[12]);
        r.cooldownSec = std::strtod(f[13].c_str(), nullptr);
        rules.push_back(r);
    }
    return rules;
}

}  // namespace dect2::scan
