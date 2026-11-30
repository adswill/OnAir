// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Scan alerts: matching (frequency, range, mode, tag, keyword, new frequency), keyword case-insensitivity, cooldown, JSON payload shape,
// the webhook URL check and the rule storage round trip (core/include/dect2/scan/alerts.h).
#include "dect2/scan/alerts.h"
#include <cstdio>
#include <cstring>
using namespace dect2::scan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static AlertRule freqRule(double hz) { AlertRule r; r.name = "f"; r.loHz = hz; r.actNotify = true; return r; }
static AlertHit hit(double hz, const char* mode = "dmr", const char* tag = "", const char* text = "", bool fresh = false) {
    AlertHit h; h.freqHz = hz; h.mode = mode; h.tag = tag; h.transcript = text; h.newFrequency = fresh; h.unixMs = 1700000000123LL; return h;
}

int main() {
    // no rules: nothing fires, whatever the hit
    {
        std::vector<AlertRule> none;
        CHECK(evaluateAlerts(none, hit(461.0375e6), 0).empty());
    }

    // frequency: within the tolerance only
    {
        AlertRule r = freqRule(461.0375e6);
        CHECK(alertRuleMatches(r, hit(461.0375e6)));
        CHECK(alertRuleMatches(r, hit(461.0375e6 + kAlertFreqTolHz)));
        CHECK(!alertRuleMatches(r, hit(461.0375e6 + kAlertFreqTolHz + 1)));
        CHECK(!alertRuleMatches(r, hit(461.0e6)));
    }

    // range: both ends inclusive, reversed bounds still work
    {
        AlertRule r; r.isRange = true; r.loHz = 462.5e6; r.hiHz = 462.0e6; r.actNotify = true;
        CHECK(alertRuleMatches(r, hit(462.0e6)) && alertRuleMatches(r, hit(462.25e6)) && alertRuleMatches(r, hit(462.5e6)));
        CHECK(!alertRuleMatches(r, hit(461.99e6)) && !alertRuleMatches(r, hit(462.51e6)));
    }

    // mode and tag: case-insensitive equality, empty means any
    {
        AlertRule r = freqRule(146.52e6);
        r.mode = "FM";
        CHECK(alertRuleMatches(r, hit(146.52e6, "fm")));
        CHECK(!alertRuleMatches(r, hit(146.52e6, "dmr")));
        AlertRule t = freqRule(146.52e6);
        t.tag = "Police";
        CHECK(alertRuleMatches(t, hit(146.52e6, "fm", "police")));
        CHECK(!alertRuleMatches(t, hit(146.52e6, "fm", "fire")));
        CHECK(!alertRuleMatches(t, hit(146.52e6, "fm", "")));
    }

    // transcript keyword: case-insensitive substring, a hit without text never matches a keyword rule
    {
        AlertRule r = freqRule(155.0e6);
        r.keyword = "Mayday";
        CHECK(alertRuleMatches(r, hit(155.0e6, "am", "", "MAYDAY MAYDAY, engine fire")));
        CHECK(alertRuleMatches(r, hit(155.0e6, "am", "", "we have a mayday call")));
        CHECK(!alertRuleMatches(r, hit(155.0e6, "am", "", "all clear")));
        CHECK(!alertRuleMatches(r, hit(155.0e6, "am", "", "")));
    }

    // first hit on the frequency only
    {
        AlertRule r = freqRule(433.92e6);
        r.newFrequencyOnly = true;
        CHECK(alertRuleMatches(r, hit(433.92e6, "ook", "", "", true)));
        CHECK(!alertRuleMatches(r, hit(433.92e6, "ook", "", "", false)));
    }

    // all conditions must hold together; a disabled rule never matches
    {
        AlertRule r = freqRule(446.0e6);
        r.mode = "fm"; r.keyword = "test";
        CHECK(!alertRuleMatches(r, hit(446.0e6, "dmr", "", "test")));   // mode wrong
        CHECK(!alertRuleMatches(r, hit(446.0e6, "fm", "", "hello")));   // keyword missing
        CHECK(alertRuleMatches(r, hit(446.0e6, "fm", "", "a TEST")));
        r.enabled = false;
        CHECK(!alertRuleMatches(r, hit(446.0e6, "fm", "", "test")));
    }

    // an enabled rule with no action switched on never fires
    {
        std::vector<AlertRule> rules{freqRule(100.0e6)};
        rules[0].actNotify = false;
        CHECK(evaluateAlerts(rules, hit(100.0e6), 0).empty());
    }

    // cooldown: a rule fires, stays quiet for its cooldown, then fires again; two rules cool down separately
    {
        std::vector<AlertRule> rules{freqRule(118.1e6), freqRule(118.1e6)};
        rules[0].cooldownSec = 60;
        rules[1].cooldownSec = 10;
        rules[1].actSound = true;
        auto a = evaluateAlerts(rules, hit(118.1e6), 0.0);
        CHECK(a.size() == 2 && a[0].rule == 0 && a[0].notify && !a[0].sound && a[1].rule == 1 && a[1].sound);
        auto b = evaluateAlerts(rules, hit(118.1e6), 30.0);            // rule 0 is still cooling down (60 s); rule 1 (10 s) fires again
        CHECK(b.size() == 1 && b[0].rule == 1);
    }
    {
        std::vector<AlertRule> rules{freqRule(118.1e6)};
        rules[0].cooldownSec = 60;
        CHECK(evaluateAlerts(rules, hit(118.1e6), 0.0).size() == 1);
        CHECK(evaluateAlerts(rules, hit(118.1e6), 59.9).empty());
        CHECK(evaluateAlerts(rules, hit(118.1e6), 60.0).size() == 1);   // the cooldown ends exactly at 60 s
        CHECK(evaluateAlerts(rules, hit(118.1e6), 61.0).empty());
    }
    {
        // a rule that did not match does not start a cooldown
        std::vector<AlertRule> rules{freqRule(118.1e6)};
        rules[0].cooldownSec = 60;
        CHECK(evaluateAlerts(rules, hit(120.0e6), 0.0).empty());
        CHECK(evaluateAlerts(rules, hit(118.1e6), 1.0).size() == 1);
    }

    // webhook: only when a URL is set; the fire carries the webhook flag
    {
        std::vector<AlertRule> rules{freqRule(99.5e6)};
        rules[0].actNotify = false; rules[0].actWebhook = true;            // webhook only, no URL yet: nothing to send
        CHECK(evaluateAlerts(rules, hit(99.5e6), 0.0).empty());
        rules[0].webhookUrl = "https://example.com/hook";
        auto f = evaluateAlerts(rules, hit(99.5e6), 1.0);
        CHECK(f.size() == 1 && f[0].webhook && !f[0].notify && !f[0].sound);
    }

    // JSON payload shape: keys present, values escaped, numbers unquoted
    {
        AlertRule r = freqRule(461.0375e6);
        r.name = "Dispatch \"A\"";
        AlertHit h = hit(461.0375e6, "dmr", "ops", "unit 12\nclear\\ok", true);
        const std::string j = alertPayloadJson(r, h);
        CHECK(j.rfind("{\"event\":\"scan_alert\",", 0) == 0);
        CHECK(j.find("\"rule\":\"Dispatch \\\"A\\\"\"") != std::string::npos);
        CHECK(j.find("\"freq_hz\":461037500,") != std::string::npos);
        CHECK(j.find("\"mode\":\"dmr\",\"tag\":\"ops\"") != std::string::npos);
        CHECK(j.find("\"transcript\":\"unit 12\\nclear\\\\ok\"") != std::string::npos);
        CHECK(j.find("\"new_frequency\":true,\"time_unix_ms\":1700000000123}") != std::string::npos);
        CHECK(j.back() == '}');
        CHECK(alertJsonEscape(std::string(1, '\x01')) == "\\u0001");
    }

    // webhook URL check
    {
        CHECK(alertWebhookUrlOk("https://example.com/x"));
        CHECK(alertWebhookUrlOk("http://192.168.1.5:8080/hook"));
        CHECK(!alertWebhookUrlOk("ftp://example.com"));
        CHECK(!alertWebhookUrlOk("example.com"));
        CHECK(!alertWebhookUrlOk("https://exa mple.com"));
    }

    // storage round trip (tabs, newlines and backslashes in text fields survive; a damaged line is skipped)
    {
        std::vector<AlertRule> rules;
        AlertRule a = freqRule(146.52e6);
        a.name = "Tab\tname\nline\\x";
        a.mode = "FM"; a.keyword = "fire"; a.newFrequencyOnly = true; a.actNotify = false;   // freqRule turns notify on; this rule's assertion expects it off
        a.actSound = true; a.actWebhook = true; a.webhookUrl = "https://h.example/p"; a.cooldownSec = 120; a.enabled = false;
        AlertRule b; b.name = "range"; b.isRange = true; b.loHz = 118.0e6; b.hiHz = 137.0e6; b.tag = "air"; b.actNotify = true;
        rules.push_back(a); rules.push_back(b);
        std::string text = encodeAlertRules(rules) + "broken line\n";
        auto back = decodeAlertRules(text);
        CHECK(back.size() == 2);
        if (back.size() == 2) {
            CHECK(back[0].name == a.name && back[0].enabled == false && back[0].loHz == a.loHz && back[0].mode == "FM");
            CHECK(back[0].keyword == "fire" && back[0].newFrequencyOnly && back[0].actSound && back[0].actWebhook && !back[0].actNotify);
            CHECK(back[0].webhookUrl == a.webhookUrl && back[0].cooldownSec == 120);
            CHECK(back[1].isRange && back[1].hiHz == 137.0e6 && back[1].tag == "air" && back[1].actNotify);
        }
    }

    if (gFail) { printf("%d alert check(s) failed\n", gFail); return 1; }
    printf("scan alerts: all checks passed\n");
    return 0;
}
