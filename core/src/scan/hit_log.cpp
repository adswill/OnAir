// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/hit_log.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace dect2::scan {
namespace {

struct Civil { int y, mo, d, h, mi, s, ms; };

// Calendar fields (UTC) of a unix time in milliseconds (days-from-civil algorithm, no libc time calls).
Civil civilOf(int64_t atMs) {
    int64_t days = atMs / 86400000;
    int64_t rem = atMs % 86400000;
    if (rem < 0) { rem += 86400000; days -= 1; }
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y += 1;
    Civil c;
    c.y = (int)y; c.mo = (int)m; c.d = (int)d;
    c.h = (int)(rem / 3600000); c.mi = (int)(rem / 60000 % 60); c.s = (int)(rem / 1000 % 60); c.ms = (int)(rem % 1000);
    return c;
}

std::string num(double v) {
    if (!std::isfinite(v)) return "0";
    char b[40];
    snprintf(b, sizeof b, "%.17g", v);
    return b;
}

void jsonEscape(const std::string& in, std::string& out) {
    out += '"';
    for (unsigned char c : in) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", (unsigned)c); out += b; }
            else out += (char)c;
        }
    }
    out += '"';
}

// A small reader for the objects hitToJsonLine writes (and plain JSON of the same shape).
struct Json {
    const std::string& s;
    size_t i = 0;

    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++; }
    bool eat(char c) { ws(); if (i < s.size() && s[i] == c) { i++; return true; } return false; }

    bool str(std::string& out) {
        ws();
        if (i >= s.size() || s[i] != '"') return false;
        i++;
        out.clear();
        while (i < s.size()) {
            const char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) return false;
            const char e = s[i++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                if (i + 4 > s.size()) return false;
                unsigned cp = 0;
                for (int k = 0; k < 4; k++) {
                    const char h = s[i++];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                    else return false;
                }
                if (cp < 0x80) out += (char)cp;
                else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool number(double& v) {
        ws();
        const size_t b = i;
        while (i < s.size() && (std::isdigit((unsigned char)s[i]) || s[i] == '-' || s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E')) i++;
        if (i == b) return false;
        const std::string t = s.substr(b, i - b);
        char* end = nullptr;
        v = std::strtod(t.c_str(), &end);
        return end && *end == '\0';
    }

    // skips one value of any kind (keys this reader does not use)
    bool skip() {
        ws();
        if (i >= s.size()) return false;
        if (s[i] == '"') { std::string t; return str(t); }
        if (s[i] == '[' || s[i] == '{') {
            int depth = 0;
            while (i < s.size()) {
                const char c = s[i];
                if (c == '"') { std::string t; if (!str(t)) return false; continue; }
                i++;
                if (c == '[' || c == '{') depth++;
                else if (c == ']' || c == '}') { if (--depth == 0) return true; }
            }
            return false;
        }
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') i++;
        return true;
    }
};

std::string csvField(const std::string& f) {
    if (f.find_first_of(",\"\n\r") == std::string::npos) return f;
    std::string o = "\"";
    for (char c : f) { if (c == '"') o += "\"\""; else o += c; }
    return o + "\"";
}

std::vector<std::string> csvSplit(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); i++) {
        const char c = line[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; i++; }
                else quoted = false;
            } else cur += c;
        } else if (c == '"') quoted = true;
        else if (c == ',') { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

bool parseDouble(const std::string& t, double& v) {
    if (t.empty()) return false;
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end && *end == '\0';
}

std::string joinTags(const std::vector<std::string>& tags) {
    std::string o;
    for (size_t k = 0; k < tags.size(); k++) {
        if (k) o += ';';
        for (char c : tags[k]) o += (c == ';' || c == '\n' || c == '\r') ? ' ' : c;
    }
    return o;
}

}  // namespace

std::string hitTimeUtc(int64_t atMs) {
    const Civil c = civilOf(atMs);
    char b[48];
    snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", c.y, c.mo, c.d, c.h, c.mi, c.s, c.ms);
    return b;
}

std::string hitFileName(int64_t atMs, double freqHz, const std::string& mode) {
    const Civil c = civilOf(atMs);
    std::string m;
    for (unsigned char ch : mode) m += std::isalnum(ch) ? (char)std::tolower(ch) : '-';
    if (m.empty()) m = "unknown";
    char prefix[80];
    snprintf(prefix, sizeof prefix, "hit_%04d%02d%02d-%02d%02d%02d_%.3fMHz_", c.y, c.mo, c.d, c.h, c.mi, c.s, freqHz / 1e6);
    return std::string(prefix) + m + ".wav";
}

std::string hitToJsonLine(const HitRecord& h) {
    std::string o = "{\"time_ms\":" + std::to_string(h.atMs) + ",\"freq_hz\":" + num(h.freqHz) + ",\"mode\":";
    jsonEscape(h.mode, o);
    o += ",\"proof\":";
    jsonEscape(h.proof, o);
    o += ",\"duration_ms\":" + std::to_string(h.durationMs) + ",\"radio\":" + std::to_string(h.radio) + ",\"level_db\":" + num(h.levelDb) + ",\"tags\":[";
    for (size_t k = 0; k < h.tags.size(); k++) {
        if (k) o += ',';
        jsonEscape(h.tags[k], o);
    }
    o += "],\"recording\":";
    jsonEscape(h.recording, o);
    o += "}";
    return o;
}

bool hitFromJsonLine(const std::string& line, HitRecord& out) {
    Json j{line};
    if (!j.eat('{')) return false;
    HitRecord h;
    if (j.eat('}')) { j.ws(); if (j.i != line.size()) return false; out = h; return true; }
    for (;;) {
        std::string key, sv;
        double v = 0;
        if (!j.str(key) || !j.eat(':')) return false;
        if (key == "mode" || key == "proof" || key == "recording") {
            if (!j.str(sv)) return false;
            if (key == "mode") h.mode = sv;
            else if (key == "proof") h.proof = sv;
            else h.recording = sv;
        } else if (key == "tags") {
            if (!j.eat('[')) return false;
            h.tags.clear();
            if (!j.eat(']')) {
                do {
                    std::string t;
                    if (!j.str(t)) return false;
                    h.tags.push_back(t);
                } while (j.eat(','));
                if (!j.eat(']')) return false;
            }
        } else if (key == "time_ms" || key == "freq_hz" || key == "duration_ms" || key == "radio" || key == "level_db") {
            if (!j.number(v)) return false;
            if (key == "time_ms") h.atMs = (int64_t)std::llround(v);
            else if (key == "freq_hz") h.freqHz = v;
            else if (key == "duration_ms") h.durationMs = (int64_t)std::llround(v);
            else if (key == "radio") h.radio = (int)std::llround(v);
            else h.levelDb = v;
        } else if (!j.skip()) return false;
        if (j.eat(',')) continue;
        if (j.eat('}')) break;
        return false;
    }
    j.ws();
    if (j.i != line.size()) return false;
    out = h;
    return true;
}

std::string hitCsvHeader() { return "time_utc,time_ms,freq_hz,mode,proof,duration_ms,radio,level_db,tags,recording"; }

std::string hitToCsvRow(const HitRecord& h) {
    std::string proof = h.proof;
    for (char& c : proof) if (c == '\n' || c == '\r') c = ' ';
    return hitTimeUtc(h.atMs) + "," + std::to_string(h.atMs) + "," + num(h.freqHz) + "," + csvField(h.mode) + "," + csvField(proof) + "," +
           std::to_string(h.durationMs) + "," + std::to_string(h.radio) + "," + num(h.levelDb) + "," + csvField(joinTags(h.tags)) + "," +
           csvField(h.recording);
}

std::string hitsToCsv(const std::vector<HitRecord>& hits) {
    std::string o = hitCsvHeader() + "\n";
    for (const HitRecord& h : hits) o += hitToCsvRow(h) + "\n";
    return o;
}

std::vector<HitRecord> hitsFromCsv(const std::string& text) {
    std::vector<HitRecord> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("time_utc,", 0) == 0) continue;
        const std::vector<std::string> f = csvSplit(line);
        if (f.size() != 10) continue;
        double ms = 0, freq = 0, dur = 0, radio = 0, lvl = 0;
        if (!parseDouble(f[1], ms) || !parseDouble(f[2], freq) || !parseDouble(f[5], dur) || !parseDouble(f[6], radio) || !parseDouble(f[7], lvl)) continue;
        HitRecord h;
        h.atMs = (int64_t)std::llround(ms);
        h.freqHz = freq;
        h.mode = f[3];
        h.proof = f[4];
        h.durationMs = (int64_t)std::llround(dur);
        h.radio = (int)std::llround(radio);
        h.levelDb = lvl;
        size_t t0 = 0;
        while (!f[8].empty() && t0 <= f[8].size()) {
            size_t t1 = f[8].find(';', t0);
            if (t1 == std::string::npos) t1 = f[8].size();
            h.tags.push_back(f[8].substr(t0, t1 - t0));
            t0 = t1 + 1;
        }
        h.recording = f[9];
        out.push_back(h);
    }
    return out;
}

void HitIndex::add(const HitRecord& h) {
    const size_t i = rows_.size();
    rows_.push_back(h);
    byMode_.emplace(h.mode, i);
    byFreq_.emplace(h.freqHz, i);
}

void HitIndex::clear() {
    rows_.clear();
    byMode_.clear();
    byFreq_.clear();
}

std::vector<HitRecord> HitIndex::byMode(const std::string& mode) const {
    std::vector<HitRecord> out;
    const auto r = byMode_.equal_range(mode);   // equal keys keep their insertion order
    for (auto it = r.first; it != r.second; ++it) out.push_back(rows_[it->second]);
    return out;
}

std::vector<HitRecord> HitIndex::nearFreq(double freqHz, double tolHz) const {
    std::vector<size_t> idx;
    for (auto it = byFreq_.lower_bound(freqHz - tolHz); it != byFreq_.end() && it->first <= freqHz + tolHz; ++it) idx.push_back(it->second);
    std::sort(idx.begin(), idx.end());
    std::vector<HitRecord> out;
    for (size_t i : idx) out.push_back(rows_[i]);
    return out;
}

bool OpenHit::finish(int64_t atMs, HitRecord& out) {
    if (!open_) return false;
    rec_.durationMs = std::max<int64_t>(0, atMs - rec_.atMs);
    out = rec_;
    open_ = false;
    return true;
}

std::string hitLogRotatedName(const std::string& path, int n) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    const std::string suffix = "." + std::to_string(n);
    if (dot == std::string::npos || dot == 0 || (slash != std::string::npos && dot < slash)) return path + suffix;
    return path.substr(0, dot) + suffix + path.substr(dot);
}

bool HitLogFile::append(const HitRecord& h, std::string& err) const {
    namespace fs = std::filesystem;
    const std::string line = hitToJsonLine(h) + "\n";
    const fs::path p(path);
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);   // a failure shows up when the file is opened
    ec.clear();
    uintmax_t size = 0;
    if (fs::exists(p, ec) && !ec) size = fs::file_size(p, ec);
    if (ec) size = 0;
    ec.clear();
    if (maxBytes > 0 && size > 0 && size + line.size() > maxBytes) {
        if (keep <= 0) fs::remove(p, ec);
        else {
            fs::remove(hitLogRotatedName(path, keep), ec);
            for (int n = keep - 1; n >= 1; n--) {
                const std::string from = hitLogRotatedName(path, n);
                if (fs::exists(from, ec)) fs::rename(from, hitLogRotatedName(path, n + 1), ec);
            }
            fs::rename(p, hitLogRotatedName(path, 1), ec);
        }
        if (ec) { err = "cannot rotate " + path + ": " + ec.message(); return false; }
    }
    std::ofstream f(p, std::ios::binary | std::ios::app);
    if (!f) { err = "cannot open " + path; return false; }
    f << line;
    f.flush();
    if (!f) { err = "cannot write " + path; return false; }
    return true;
}

std::vector<HitRecord> HitLogFile::readAll() const {
    namespace fs = std::filesystem;
    std::vector<HitRecord> out;
    auto readOne = [&out](const std::string& file) {
        std::ifstream f(file, std::ios::binary);
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            HitRecord h;
            if (!line.empty() && hitFromJsonLine(line, h)) out.push_back(h);
        }
    };
    for (int n = std::max(keep, 0); n >= 1; n--) {
        std::error_code ec;
        const std::string old = hitLogRotatedName(path, n);
        if (fs::exists(old, ec)) readOne(old);
    }
    readOne(path);
    return out;
}

}  // namespace dect2::scan
