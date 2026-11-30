// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hebrew POCSAG text. Israeli pagers send the old 7-bit Hebrew code (SI 960, ISO/IEC 646 Hebrew): the 27 letters sit on 0x60..0x7A in alphabetical
// order with the final forms in sequence (the same order as ISO 8859-8 0xE0..0xFA and Unicode U+05D0..U+05EA). Digits and punctuation stay ASCII.
// The code is stored in visual order, so a Hebrew run arrives reversed: toLogical() turns that into logical order (text as typed), bidiVisual()
// reorders logical text for a left-to-right drawing (ImGui has no bidi). Both are the same run reordering.
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace dect2 {

inline void hebAppendUtf8(std::string& o, uint32_t c) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
    else { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
}
inline std::vector<uint32_t> hebDecodeUtf8(const std::string& s) {
    std::vector<uint32_t> v;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 1;
        if (i + n > s.size()) n = 1;
        uint32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : (c & 0x0F);
        for (int k = 1; k < n; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        v.push_back(cp);
        i += n;
    }
    return v;
}
inline bool hebIsHebrew(uint32_t c) { return c >= 0x05D0 && c <= 0x05EA; }
inline bool hebIsLtrStrong(uint32_t c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c < 0x590); }

// Bytes 0x60..0x7A to U+05D0..U+05EA; everything else unchanged. Returns UTF-8, characters still in the order they were received.
inline std::string hebrewMapLetters(const std::string& in) {
    std::string o;
    for (char ch : in) {
        const unsigned char c = (unsigned char)ch;
        hebAppendUtf8(o, c >= 0x60 && c <= 0x7A ? 0x05D0 + (c - 0x60) : c);
    }
    return o;
}

inline uint32_t hebMirror(uint32_t c) {
    switch (c) { case '(': return ')'; case ')': return '('; case '[': return ']'; case ']': return '['; case '<': return '>'; case '>': return '<';
                 case '{': return '}'; case '}': return '{'; default: return c; }
}

// Reorders a string with Hebrew in it between logical and visual order (the operation is its own inverse for text without nested directions).
// Runs of digits, Latin letters and the punctuation between them ("12:30", "054-1234567") stay left to right inside; other signs and spaces take
// the right-to-left direction unless they sit between two left-to-right characters. Text with no Hebrew letter is returned unchanged.
inline std::string hebrewReorder(const std::string& in) {
    std::vector<uint32_t> cp = hebDecodeUtf8(in);
    bool any = false;
    for (uint32_t c : cp) any = any || hebIsHebrew(c);
    if (!any) return in;
    const size_t n = cp.size();
    std::vector<char> dir(n, 'N');   // R, L or N
    for (size_t i = 0; i < n; i++) dir[i] = hebIsHebrew(cp[i]) ? 'R' : hebIsLtrStrong(cp[i]) ? 'L' : 'N';
    for (size_t i = 0; i < n;) {
        if (dir[i] != 'N') { i++; continue; }
        size_t j = i;
        while (j < n && dir[j] == 'N') j++;
        const bool between = i > 0 && j < n && dir[i - 1] == 'L' && dir[j] == 'L';
        // a CR or LF is never part of a run (it ends the line); a sign between two LTR characters joins them
        for (size_t k = i; k < j; k++) dir[k] = between && cp[k] != '\n' && cp[k] != '\r' ? 'L' : 'R';
        i = j;
    }
    struct Run { size_t a, b; char d; };
    std::vector<Run> runs;
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && dir[j] == dir[i]) j++;
        runs.push_back({i, j, dir[i]});
        i = j;
    }
    std::string o;
    for (size_t r = runs.size(); r-- > 0;) {
        const Run& u = runs[r];
        if (u.d == 'R') for (size_t k = u.b; k-- > u.a;) hebAppendUtf8(o, hebMirror(cp[k]));
        else for (size_t k = u.a; k < u.b; k++) hebAppendUtf8(o, cp[k]);
    }
    return o;
}

// The page text as received (visual order) turned into the logical Hebrew text. Latin characters outside 0x60..0x7A stay.
inline std::string hebrewToLogical(const std::string& received) { return hebrewReorder(hebrewMapLetters(received)); }
// Logical text to the string to draw (left to right).
inline std::string hebrewVisual(const std::string& logical) { return hebrewReorder(logical); }

// A hint only (never switches by itself): the text is lowercase 0x60..0x7A letters, has at least 5 of them, no capitals, and the five final forms
// (j m o s u) appear only at the start of a word: pagers send Hebrew in visual order, so a word-final letter arrives first.
inline bool looksHebrewCode(const std::string& t) {
    int letters = 0, finals = 0;
    for (size_t i = 0; i < t.size(); i++) {
        const unsigned char c = (unsigned char)t[i];
        if (c >= 'A' && c <= 'Z') return false;
        if (c >= 0x60 && c <= 0x7A) {
            letters++;
            const bool fin = c == 'j' || c == 'm' || c == 'o' || c == 's' || c == 'u';
            const bool wordStart = i == 0 || !((unsigned char)t[i - 1] >= 0x60 && (unsigned char)t[i - 1] <= 0x7A);
            if (fin && !wordStart) return false;
            if (fin) finals++;
        }
    }
    return letters >= 5 && finals >= 1;
}

}  // namespace dect2
