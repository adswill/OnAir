// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// D-ATIS replies in datalink text (acars_datis.h): header by words, body joined block by block per source.
#include "dect2/acars/acars_datis.h"
#include <cctype>
#include <cstdlib>
#include <vector>

namespace dect2 {
namespace {

// upper-case words of a text, white space split
std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (std::isspace((unsigned char)c)) { if (!cur.empty()) out.push_back(cur), cur.clear(); }
        else cur += (char)std::toupper((unsigned char)c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool isIcao(const std::string& t) {
    if (t.size() != 4) return false;
    for (char c : t) if (c < 'A' || c > 'Z') return false;
    return true;
}

bool isLetter(const std::string& t) { return t.size() == 1 && t[0] >= 'A' && t[0] <= 'Z'; }

// 1453 or 1453Z
bool isTime(const std::string& t) {
    size_t n = t.size();
    if (n == 5 && t[4] == 'Z') n = 4;
    if (n != 4) return false;
    for (size_t k = 0; k < 4; k++) if (!std::isdigit((unsigned char)t[k])) return false;
    return true;
}

// the closing phrase of an ATIS body: "ADVISE ON INITIAL CONTACT YOU HAVE INFORMATION C"
bool closes(const std::string& text) {
    const auto w = words(text);
    for (size_t i = 0; i + 2 < w.size(); i++) if (w[i] == "HAVE" && w[i + 1] == "INFORMATION" && isLetter(w[i + 2])) return true;
    return false;
}

// the text without carriage returns, as received otherwise
std::string clean(const std::string& s) {
    std::string out;
    for (char c : s) if (c != '\r') out += c;
    return out;
}

} // namespace

bool parseDatisHeader(const std::string& text, DatisReport& out) {
    const auto w = words(text);
    const size_t limit = w.size() < 12 ? w.size() : 12;   // the header opens the message
    for (size_t i = 0; i < limit; i++) {
        if (!isIcao(w[i])) continue;
        size_t j = i + 1;
        std::string type = "COMB";
        if (j < w.size() && (w[j] == "ARR" || w[j] == "ARRIVAL")) { type = "ARR"; j++; }
        else if (j < w.size() && (w[j] == "DEP" || w[j] == "DEPARTURE")) { type = "DEP"; j++; }
        if (j >= w.size() || (w[j] != "ATIS" && w[j] != "D-ATIS")) continue;
        j++;
        if (j < w.size() && (w[j] == "INFO" || w[j] == "INFORMATION")) j++;
        if (j >= w.size() || !isLetter(w[j])) continue;   // a request has no information letter
        DatisReport r;
        r.airport = w[i]; r.type = type; r.letter = w[j][0];
        j++;
        if (j < w.size() && isTime(w[j])) r.hhmm = std::atoi(w[j].substr(0, 4).c_str());
        r.text = clean(text);
        out = r;
        return true;
    }
    return false;
}

bool DatisBook::addText(const std::string& text, int64_t heard, const std::string& source) {
    DatisReport r;
    if (parseDatisHeader(text, r)) {
        const std::string key = r.airport + "|" + r.type;
        auto it = rows_.find(key);
        if (it != rows_.end() && heard < it->second.heard) { pending_.erase(source); return true; }   // older than the kept reply
        Row row;
        row.rep = r; row.heard = heard; row.source = source; row.blocks = 1; row.complete = closes(r.text);
        rows_[key] = row;
        if (row.complete) pending_.erase(source); else pending_[source] = key;
        return true;
    }
    // a continuation block: the next message of the same source while a reply is still open
    auto p = pending_.find(source);
    if (p == pending_.end()) return false;
    auto it = rows_.find(p->second);
    if (it == rows_.end() || it->second.source != source || it->second.complete) { pending_.erase(p); return false; }
    Row& row = it->second;
    row.rep.text += "\n" + clean(text);
    row.heard = heard;
    row.blocks++;
    if (closes(text)) row.complete = true;
    if (row.complete || row.blocks >= kMaxBlocks) pending_.erase(p);
    return true;
}

} // namespace dect2
