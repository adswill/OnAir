// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM cell broadcast (SMSCB): see gsmr_cbch.h. Written from 3GPP TS 44.012, 23.041 and 23.038.
#include "dect2/gsmr/gsmr_cbch.h"
#include <algorithm>
#include <cstdio>

namespace dect2::gsmr {

namespace {

// TS 23.038 6.2.1 default alphabet, UTF-8
const char* const kGsm7[128] = {
    "@", "\xC2\xA3", "$", "\xC2\xA5", "\xC3\xA8", "\xC3\xA9", "\xC3\xB9", "\xC3\xAC", "\xC3\xB2", "\xC3\x87", "\n", "\xC3\x98", "\xC3\xB8", "\r", "\xC3\x85", "\xC3\xA5",
    "\xCE\x94", "_", "\xCE\xA6", "\xCE\x93", "\xCE\x9B", "\xCE\xA9", "\xCE\xA0", "\xCE\xA8", "\xCE\xA3", "\xCE\x98", "\xCE\x9E", "", "\xC3\x86", "\xC3\xA6", "\xC3\x9F", "\xC3\x89",
    " ", "!", "\"", "#", "\xC2\xA4", "%", "&", "'", "(", ")", "*", "+", ",", "-", ".", "/",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ":", ";", "<", "=", ">", "?",
    "\xC2\xA1", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
    "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "\xC3\x84", "\xC3\x96", "\xC3\x91", "\xC3\x9C", "\xC2\xA7",
    "\xC2\xBF", "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o",
    "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z", "\xC3\xA4", "\xC3\xB6", "\xC3\xB1", "\xC3\xBC", "\xC3\xA0",
};

// TS 23.038 6.2.1.1 extension table (after the 0x1B escape)
const char* gsm7Ext(int c) {
    switch (c) {
    case 0x0A: return "\f";
    case 0x14: return "^";
    case 0x28: return "{";
    case 0x29: return "}";
    case 0x2F: return "\\";
    case 0x3C: return "[";
    case 0x3D: return "~";
    case 0x3E: return "]";
    case 0x40: return "|";
    case 0x65: return "\xE2\x82\xAC";   // euro
    default: return " ";                 // not defined: a space (TS 23.038: the default alphabet character is used instead)
    }
}

void putUtf8(std::string& s, uint32_t cp) {
    if (cp < 0x80) s += (char)cp;
    else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
    else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
}

const char* const kLangLow[16] = {"de", "en", "it", "fr", "es", "nl", "sv", "da", "pt", "fi", "no", "el", "tr", "hu", "pl", ""};
const char* const kLangCz[5] = {"cs", "he", "ar", "ru", "is"};

} // namespace

CbchHdr parseCbchHdr(const uint8_t* m) {
    CbchHdr h;
    if (((m[0] >> 5) & 3) != 1) return h;   // LPD must be 01
    h.seq = m[0] & 0x0F;
    h.last = (m[0] & 0x10) != 0;
    if (h.seq <= 3) h.type = CbchType::Data;
    else if (h.seq == 8) h.type = CbchType::Schedule;
    else if (h.seq == 0x0F) h.type = CbchType::Null;
    else h.type = CbchType::Reserved;
    return h;
}

CbSerial splitSerial(uint16_t s) {
    CbSerial r;
    r.scope = (s >> 14) & 3;
    r.code = (s >> 4) & 0x3FF;
    r.update = s & 0xF;
    return r;
}

const char* cbScopeName(int scope) {
    switch (scope & 3) {
    case 0: return "cell-wide, immediate display";
    case 1: return "PLMN-wide";
    case 2: return "location area-wide";
    default: return "cell-wide";
    }
}

const char* cbCategory(uint16_t id) {
    if (id >= 4352 && id <= 4359) {   // ETWS (TS 23.041 9.4.1.2.2)
        switch (id) {
        case 4352: return "ETWS earthquake and tsunami warning";
        case 4353: return "ETWS tsunami warning";
        case 4354: return "ETWS earthquake warning";
        case 4355: return "ETWS test";
        case 4356: return "ETWS other emergency";
        default: return "ETWS";
        }
    }
    if (id >= 4370 && id <= 4399) {   // CMAS / EU-Alert / KR-Alert / public warning
        switch (id) {
        case 4370: return "Presidential / national alert";
        case 4371: case 4372: return "Extreme alert";
        case 4373: case 4374: case 4375: case 4376: case 4377: case 4378: return "Severe alert";
        case 4379: return "Child abduction (AMBER) alert";
        case 4380: return "Alert test";
        case 4381: return "Alert exercise";
        case 4382: return "Operator defined alert";
        default: return "Public warning";
        }
    }
    return "";
}

std::string gsm7ToUtf8(const uint8_t* p, int octets, int skipChars) {
    const int n = octets * 8 / 7;
    std::vector<uint8_t> sept((size_t)std::max(n, 0));
    for (int i = 0; i < n; i++) {
        const int bit = i * 7, o = bit >> 3, sh = bit & 7;
        unsigned v = p[o] >> sh;
        if (sh > 1 && o + 1 < octets) v |= (unsigned)p[o + 1] << (8 - sh);
        sept[(size_t)i] = (uint8_t)(v & 0x7F);
    }
    size_t end = sept.size();
    while (end > 0 && sept[end - 1] == 0x0D) end--;   // CR padding of the page
    std::string out;
    for (size_t i = (size_t)std::max(skipChars, 0); i < end; i++) {
        if (sept[i] == 0x1B) {
            if (i + 1 < end) out += gsm7Ext(sept[++i]);
            continue;
        }
        out += kGsm7[sept[i]];
    }
    return out;
}

std::string ucs2ToUtf8(const uint8_t* b, int octets, int skipChars) {
    int n = octets / 2;
    while (n > 0 && b[2 * (n - 1)] == 0 && b[2 * (n - 1) + 1] == 0x0D) n--;
    std::string out;
    for (int i = std::max(skipChars, 0); i < n; i++) {
        uint32_t c = (uint32_t)(b[2 * i] << 8 | b[2 * i + 1]);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
            const uint32_t d = (uint32_t)(b[2 * i + 2] << 8 | b[2 * i + 3]);
            if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; }
        }
        if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;   // lone surrogate
        putUtf8(out, c);
    }
    return out;
}

std::string cbDecodeText(uint8_t dcs, const uint8_t* c, int octets, bool first, std::string* lang) {
    int alpha = 0;        // 0 GSM 7 bit, 1 8 bit data, 2 UCS-2
    bool indication = false, compressed = false;
    std::string lg;
    const int g = dcs >> 4;
    switch (g) {
    case 0x0: lg = kLangLow[dcs & 15]; break;
    case 0x1:
        if (dcs == 0x10) indication = true;
        else if (dcs == 0x11) { alpha = 2; indication = true; }
        break;
    case 0x2: if ((dcs & 15) < 5) lg = kLangCz[dcs & 15]; break;
    case 0x4: case 0x5: case 0x6: case 0x7: case 0x9: {
        const int a = (dcs >> 2) & 3;
        alpha = a == 1 ? 1 : a == 2 ? 2 : 0;
        compressed = g != 0x9 && (dcs & 0x20) != 0;
        break;
    }
    case 0xF: alpha = (dcs & 4) ? 1 : 0; break;
    default: break;       // reserved groups: the default alphabet
    }
    if (compressed) { if (lang) lang->clear(); return "[compressed text, not decoded]"; }
    std::string text;
    if (alpha == 0) {
        if (indication && first && octets * 8 / 7 >= 3) {
            // the first three characters: two letters of the language and a CR
            uint8_t s[3];
            for (int i = 0; i < 3; i++) { const int bit = i * 7, o = bit >> 3, sh = bit & 7; unsigned v = c[o] >> sh; if (sh > 1) v |= (unsigned)c[o + 1] << (8 - sh); s[i] = (uint8_t)(v & 0x7F); }
            lg += kGsm7[s[0]]; lg += kGsm7[s[1]];
            for (auto& ch : lg) ch = (char)((ch >= 'A' && ch <= 'Z') ? ch + 32 : ch);
            text = gsm7ToUtf8(c, octets, 3);
        } else text = gsm7ToUtf8(c, octets, 0);
    } else if (alpha == 2) {
        if (indication && first && octets >= 4) {
            lg = ucs2ToUtf8(c, 4, 0);
            for (auto& ch : lg) ch = (char)((ch >= 'A' && ch <= 'Z') ? ch + 32 : ch);
            text = ucs2ToUtf8(c, octets, 2);
        } else text = ucs2ToUtf8(c, octets, 0);
    } else {
        int n = octets;
        while (n > 0 && c[n - 1] == 0x0D) n--;
        for (int i = 0; i < n; i++) text += (c[i] >= 0x20 && c[i] < 0x7F) ? (char)c[i] : (c[i] == '\n' ? '\n' : '.');
    }
    if (lang) *lang = lg;
    return text;
}

CbSchedule parseCbSchedule(const uint8_t* p, int len) {
    CbSchedule r;
    if (len < 8 || (p[0] & 0xC0) != 0) return r;
    r.begin = p[0] & 0x3F;
    r.end = p[1] & 0x3F;
    if (r.begin < 1 || r.begin > 48 || r.end < r.begin || r.end > 48) return r;
    bool isNew[49] = {false};
    int nNew = 0;
    for (int i = 0; i < 6; i++) for (int j = 0; j < 8; j++) if (p[2 + i] & (0x80 >> j)) { const int s = i * 8 + j + 1; if (s <= 48) { isNew[s] = true; nNew++; } }
    int off = 8;
    int idOf[49]; for (int& v : idOf) v = -1;
    auto desc = [&](int slot, bool fresh) -> bool {
        if (off >= len) return false;
        const int o = p[off];
        CbSlot s; s.slot = slot;
        if (o & 0x80) {
            if (off + 1 >= len) return false;
            s.kind = 0; s.msgId = ((o & 0x7F) << 8) | p[off + 1]; off += 2;
        } else if (o == 0x40) { s.kind = 2; off++; }
        else if (o == 0x41) { s.kind = 3; off++; }
        else if ((o & 0xC0) == 0 && o != 0) {
            s.kind = 1; off++;
            if (!fresh && o < slot) s.msgId = idOf[o];
            else s.kind = 4;   // a repeat of a slot that has not come yet
        } else { s.kind = 4; off++; }
        if (s.msgId >= 0) idOf[slot] = s.msgId;
        r.slots.push_back(s);
        return true;
    };
    for (int s = 1; s <= 48; s++) if (isNew[s]) { if (!desc(s, true)) { r.ok = !r.slots.empty(); return r; } }
    for (int s = 1; s <= r.end; s++) if (!isNew[s]) { if (!desc(s, false)) break; }
    std::sort(r.slots.begin(), r.slots.end(), [](const CbSlot& a, const CbSlot& b) { return a.slot < b.slot; });
    r.ok = true;
    return r;
}

CbchState::Result CbchState::feed(const uint8_t* m, int64_t wall) {
    blocks++;
    const CbchHdr h = parseCbchHdr(m);
    if (h.type == CbchType::Bad || h.type == CbchType::Reserved) { rejected++; next_ = -1; return Result::Rejected; }
    if (h.type == CbchType::Null) { nulls++; next_ = -1; return Result::Null; }
    if (h.seq == 0 || h.seq == 8) {
        sched_ = h.seq == 8;
        buf_.assign(m + 1, m + 23);
        next_ = 1;
    } else {
        if (next_ != h.seq) { rejected++; next_ = -1; return Result::Rejected; }   // a block of a message whose start was not received
        buf_.insert(buf_.end(), m + 1, m + 23);
        next_ = h.seq + 1;
    }
    if (sched_) {
        if (!h.last && h.seq < 3) return Result::None;
        next_ = -1;
        CbSchedule s = parseCbSchedule(buf_.data(), (int)buf_.size());
        if (!s.ok) { rejected++; return Result::Rejected; }
        schedule = std::move(s);
        return Result::Schedule;
    }
    if (h.seq < 3) return Result::None;
    next_ = -1;
    if (buf_.size() < 88) { rejected++; return Result::Rejected; }
    CbPage p;
    p.serial = (uint16_t)(buf_[0] << 8 | buf_[1]);
    p.msgId = (uint16_t)(buf_[2] << 8 | buf_[3]);
    p.dcs = buf_[4];
    p.pageNo = buf_[5] >> 4; p.pageTotal = buf_[5] & 15;
    if (p.pageNo == 0 || p.pageTotal == 0) { p.pageNo = 1; p.pageTotal = 1; }
    if (p.pageNo > p.pageTotal) { rejected++; return Result::Rejected; }
    std::copy(buf_.begin() + 6, buf_.begin() + 88, p.content);
    pages++;
    return addPage(p, wall);
}

CbchState::Result CbchState::addPage(const CbPage& p, int64_t wall) {
    auto it = std::find_if(pending_.begin(), pending_.end(), [&](const Pending& q) { return q.serial == p.serial && q.msgId == p.msgId; });
    if (it == pending_.end()) {
        if (pending_.size() >= 16) pending_.erase(pending_.begin());
        pending_.push_back(Pending());
        it = pending_.end() - 1;
        it->serial = p.serial; it->msgId = p.msgId;
    }
    it->dcs = p.dcs; it->total = p.pageTotal; it->wall = wall;
    auto same = std::find_if(it->pages.begin(), it->pages.end(), [&](const CbPage& q) { return q.pageNo == p.pageNo; });
    if (same != it->pages.end()) *same = p; else it->pages.push_back(p);
    if ((int)it->pages.size() < it->total) return Result::Page;
    std::sort(it->pages.begin(), it->pages.end(), [](const CbPage& a, const CbPage& b) { return a.pageNo < b.pageNo; });
    bool all = true;
    for (int i = 0; i < it->total; i++) if (it->pages[(size_t)i].pageNo != i + 1) all = false;
    if (!all) return Result::Page;   // a page of a different total than the others: wait for a consistent set
    CbMessage m;
    m.wall = wall; m.serial = it->serial; m.msgId = it->msgId; m.dcs = it->dcs; m.pages = it->total;
    for (int i = 0; i < it->total; i++) {
        std::string lg;
        m.text += cbDecodeText(it->pages[(size_t)i].dcs, it->pages[(size_t)i].content, kCbPageOctets, i == 0, &lg);
        if (i == 0) m.lang = lg;
    }
    pending_.erase(it);
    auto dup = std::find_if(messages.begin(), messages.end(), [&](const CbMessage& q) { return q.serial == m.serial && q.msgId == m.msgId; });
    if (dup != messages.end()) { dup->count++; dup->wall = wall; return Result::Page; }
    messages.insert(messages.begin(), std::move(m));
    if (messages.size() > kMax) messages.resize(kMax);
    return Result::Message;
}

} // namespace dect2::gsmr
