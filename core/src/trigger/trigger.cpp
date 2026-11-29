// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/trigger/trigger.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <regex>

namespace dect2::trigger {

namespace {
std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string normId(const std::string& s) { std::string o; for (char c : s) if (c != ' ' && c != '-' && c != '_') o += (char)toupper((unsigned char)c); return o; }
const char* kIdFields[] = {"hex", "icao", "mmsi", "talkgroup", "tg", "capcode", "ric", "address", "id", "src_id", "dst_id", "tid"};
const char* kCallFields[] = {"callsign", "call", "from", "src", "ident", "sender"};
bool modeOk(const Rule& r, const automation::Event& ev) { return r.mode.empty() || r.mode == "*" || lower(r.mode) == lower(ev.mode); }
}  // namespace

const char* kindName(Kind k) {
    switch (k) { case Kind::AnyDecode: return "any"; case Kind::Text: return "text"; case Kind::Regex: return "regex"; case Kind::CallSign: return "callsign"; case Kind::Id: return "id"; }
    return "text";
}
bool kindFromName(const std::string& s, Kind& k) {
    for (Kind c : {Kind::AnyDecode, Kind::Text, Kind::Regex, Kind::CallSign, Kind::Id}) if (s == kindName(c)) { k = c; return true; }
    return false;
}

std::string ruleProblem(const Rule& r) {
    if (r.kind == Kind::AnyDecode) return "";
    if (r.pattern.empty()) return "the rule has nothing to look for";
    if (r.kind == Kind::Regex) {
        try { std::regex re(r.pattern, std::regex::ECMAScript); } catch (const std::regex_error& e) { return std::string("the regular expression is not valid: ") + e.what(); }
    }
    return "";
}

bool matchEvent(const Rule& r, const automation::Event& ev, std::string& matched) {
    if (!r.enabled || !ruleProblem(r).empty() || !modeOk(r, ev)) return false;
    if (r.kind == Kind::AnyDecode) { matched = ev.type; return true; }
    std::regex re;
    if (r.kind == Kind::Regex) re = std::regex(r.pattern, std::regex::ECMAScript | std::regex::icase);
    const std::string pat = lower(r.pattern);
    for (const auto& kv : ev.f) {
        const std::string& name = kv.first;
        const automation::Value& v = kv.second;
        if (v.null() || v.t == automation::Value::Bool) continue;
        const std::string text = v.text();
        bool hit = false;
        switch (r.kind) {
        case Kind::Text:
            if (v.t != automation::Value::Str || (!r.column.empty() && name != r.column)) break;
            hit = lower(text).find(pat) != std::string::npos; break;
        case Kind::Regex:
            if (v.t != automation::Value::Str || (!r.column.empty() && name != r.column)) break;
            hit = std::regex_search(text, re); break;
        case Kind::CallSign: {
            bool field = !r.column.empty() ? name == r.column : false;
            if (r.column.empty()) for (const char* f : kCallFields) if (name == f) field = true;
            if (!field) break;
            std::string p = normId(r.pattern);
            const std::string t = normId(text);
            if (!p.empty() && p.back() == '*') { p.pop_back(); hit = t.compare(0, p.size(), p) == 0; } else hit = t == p;
            break; }
        case Kind::Id: {
            bool field = !r.column.empty() ? name == r.column : false;
            if (r.column.empty()) for (const char* f : kIdFields) if (name == f) field = true;
            if (!field) break;
            hit = normId(text) == normId(r.pattern);
            break; }
        default: break;
        }
        if (hit) { matched = name + ": " + text; return true; }
    }
    return false;
}

double Planner::effectivePre() const { return s_.ringSec > 0 ? std::min(s_.preSec, s_.ringSec) : s_.preSec; }

void Planner::onMatch(double t, const std::string& rule, const std::string& text, const std::string& mode, double freqHz) {
    const double s = t - effectivePre(), e = t + s_.postSec;
    Match m; m.time = t; m.rule = rule; m.text = text;
    if (!open_.empty()) {
        Clip& w = open_[0];
        if (s <= w.end && t >= w.start) {
            if (e - w.start <= s_.maxClipSec) { w.end = std::max(w.end, e); w.matches.push_back(m); return; }
            w.end = std::max(w.start, std::min(w.end, w.start + s_.maxClipSec));   // too long: this clip ends here, a new one starts at the match
            done_.push_back(w); open_.clear();
            Clip c; c.start = std::max(s, w.end); c.end = e; c.mode = mode; c.freqHz = freqHz; c.matches.push_back(m);
            open_.push_back(c); return;
        }
        done_.push_back(w); open_.clear();
    }
    Clip c; c.start = s; c.end = e; c.mode = mode; c.freqHz = freqHz; c.matches.push_back(m);
    open_.push_back(c);
}

std::vector<Clip> Planner::poll(double now) {
    std::vector<Clip> out = std::move(done_);
    done_.clear();
    if (!open_.empty() && now >= open_[0].end) { out.push_back(open_[0]); open_.clear(); }
    return out;
}

std::vector<std::string> planEviction(std::vector<ClipFile> files, int maxClips, uint64_t maxBytes) {
    std::sort(files.begin(), files.end(), [](const ClipFile& a, const ClipFile& b) { return a.time < b.time; });
    uint64_t total = 0;
    for (const ClipFile& f : files) total += f.bytes;
    size_t count = files.size();
    std::vector<std::string> out;
    for (size_t i = 0; i + 1 < files.size(); i++) {
        const bool tooMany = maxClips > 0 && count > (size_t)maxClips;
        const bool tooBig = maxBytes > 0 && total > maxBytes;
        if (!tooMany && !tooBig) break;
        out.push_back(files[i].path);
        total -= std::min(total, files[i].bytes);
        count--;
    }
    return out;
}

std::string jsonEscape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}

std::string sigmfAddTriggerAnnotations(const std::string& meta, const Clip& clip, double rateHz, uint64_t totalSamples) {
    size_t first = meta.find_first_not_of(" \t\r\n"), last = meta.find_last_not_of(" \t\r\n");
    if (first == std::string::npos || meta[first] != '{' || meta[last] != '}' || clip.matches.empty()) return meta;
    std::string add;
    for (const Match& m : clip.matches) {
        double off = (m.time - clip.start) * rateHz;
        uint64_t st = off <= 0 ? 0 : (uint64_t)off;
        if (totalSamples > 0 && st >= totalSamples) st = totalSamples - 1;
        const uint64_t cnt = totalSamples > st ? totalSamples - st : 1;
        char b[160];
        snprintf(b, sizeof b, "{\"core:sample_start\":%llu,\"core:sample_count\":%llu,", (unsigned long long)st, (unsigned long long)cnt);
        if (!add.empty()) add += ",";
        add += b;
        add += "\"core:label\":\"trigger\",\"core:comment\":\"" + jsonEscape(m.rule + ": " + m.text) + "\",\"onair:rule\":\"" + jsonEscape(m.rule) + "\"}";
    }
    const size_t key = meta.find("\"annotations\"");
    const size_t br = key == std::string::npos ? key : meta.find('[', key);
    if (br != std::string::npos) {
        size_t k = br + 1;
        while (k < meta.size() && isspace((unsigned char)meta[k])) k++;
        const bool empty = k < meta.size() && meta[k] == ']';
        return meta.substr(0, br + 1) + add + (empty ? "" : ",") + meta.substr(br + 1);
    }
    std::string head = meta.substr(0, last);
    size_t e = head.find_last_not_of(" \t\r\n");
    const bool emptyObj = e != std::string::npos && head[e] == '{';
    return head.substr(0, e + 1) + (emptyObj ? "" : ",") + "\"annotations\":[" + add + "]" + meta.substr(last);
}

}  // namespace dect2::trigger
