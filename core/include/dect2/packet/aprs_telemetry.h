// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// APRS telemetry definitions and frames (APRS101 chapter 13): the names, units, scaling and bit meanings sent in the
// PARM., UNIT., EQNS. and BITS. messages, and the "T#" frames that carry the raw values.
// Pure logic, header only: no receiver, no UI. Each parser takes the whole message text, tag included, and returns false
// (leaving the output as it was) when the text is not that message or a field is malformed.
#pragma once
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace dect2 {

// The definitions of one station's telemetry. Analog channel i (0-4) scales as value = a*x*x + b*x + c with eqns[i] = {a, b, c}.
struct TelemetryDefs {
    std::string names[5];          // analog channel names (PARM. fields 1-5)
    std::string units[5];          // analog channel units (UNIT. fields 1-5)
    double eqns[5][3] = {{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}};   // identity until EQNS. says otherwise
    std::string bitsSense;         // BITS.: eight 0/1 digits, the sense of each digital bit (bit 1 first)
    std::string bitNames[8];       // digital bit names (PARM. fields 6-13)
    std::string project;           // BITS.: the project title after the comma
};

// One "T#" frame: a sequence number, five raw analog values (0-999) and eight digital bits (bit 1 first)
struct TelemetryFrame {
    int seq = 0;
    int raw[5] = {0, 0, 0, 0, 0};
    bool bits[8] = {false, false, false, false, false, false, false, false};
};

namespace aprs_telemetry_detail {

inline bool startsWith(const std::string& s, const char* tag) { return s.rfind(tag, 0) == 0; }

// The comma-separated fields of s; an empty string has one empty field
inline std::vector<std::string> fields(const std::string& s) {
    std::vector<std::string> out;
    size_t a = 0;
    for (;;) {
        const size_t c = s.find(',', a);
        out.push_back(s.substr(a, c == std::string::npos ? std::string::npos : c - a));
        if (c == std::string::npos) break;
        a = c + 1;
    }
    return out;
}

inline bool number(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(v);
}

// One to maxLen decimal digits
inline bool digits(const std::string& s, size_t maxLen, int& v) {
    if (s.empty() || s.size() > maxLen) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    v = std::atoi(s.c_str());
    return true;
}

// Eight characters, each '0' or '1'
inline bool bitString(const std::string& s, bool* out) {
    if (s.size() != 8) return false;
    for (size_t i = 0; i < 8; i++) {
        if (s[i] != '0' && s[i] != '1') return false;
        out[i] = s[i] == '1';
    }
    return true;
}

} // namespace aprs_telemetry_detail

// PARM.: up to 13 names, the first five analog channels then the eight digital bits
inline bool aprsTelemetryParseParm(const std::string& text, TelemetryDefs& defs) {
    if (!aprs_telemetry_detail::startsWith(text, "PARM.")) return false;
    const auto f = aprs_telemetry_detail::fields(text.substr(5));
    if (f.size() > 13) return false;
    for (size_t i = 0; i < f.size(); i++) {
        if (i < 5) defs.names[i] = f[i];
        else defs.bitNames[i - 5] = f[i];
    }
    return true;
}

// UNIT.: up to 13 units; the first five belong to the analog channels
inline bool aprsTelemetryParseUnit(const std::string& text, TelemetryDefs& defs) {
    if (!aprs_telemetry_detail::startsWith(text, "UNIT.")) return false;
    const auto f = aprs_telemetry_detail::fields(text.substr(5));
    if (f.size() > 13) return false;
    for (size_t i = 0; i < f.size() && i < 5; i++) defs.units[i] = f[i];
    return true;
}

// EQNS.: exactly 15 numbers, a, b, c for each of the five analog channels
inline bool aprsTelemetryParseEqns(const std::string& text, TelemetryDefs& defs) {
    if (!aprs_telemetry_detail::startsWith(text, "EQNS.")) return false;
    const auto f = aprs_telemetry_detail::fields(text.substr(5));
    if (f.size() != 15) return false;
    double v[15];
    for (size_t i = 0; i < 15; i++) if (!aprs_telemetry_detail::number(f[i], v[i])) return false;
    for (size_t ch = 0; ch < 5; ch++) for (size_t k = 0; k < 3; k++) defs.eqns[ch][k] = v[ch * 3 + k];
    return true;
}

// BITS.: "xxxxxxxx,Project Title": the eight bit-sense digits, then the project title (everything after the first comma)
inline bool aprsTelemetryParseBits(const std::string& text, TelemetryDefs& defs) {
    if (!aprs_telemetry_detail::startsWith(text, "BITS.")) return false;
    const std::string body = text.substr(5);
    const size_t c = body.find(',');
    const std::string sense = body.substr(0, c);
    bool bits[8];
    if (!aprs_telemetry_detail::bitString(sense, bits)) return false;
    defs.bitsSense = sense;
    defs.project = c == std::string::npos ? std::string() : body.substr(c + 1);
    return true;
}

// T#: "T#sss,a1,a2,a3,a4,a5,bbbbbbbb" (the text after "T#" in APRS101 ch. 13). The sequence and the analog values are
// decimal digits of at most three characters; the bits are eight 0/1 digits.
inline bool aprsTelemetryParseT(const std::string& text, TelemetryFrame& out) {
    if (!aprs_telemetry_detail::startsWith(text, "T#")) return false;
    const auto f = aprs_telemetry_detail::fields(text.substr(2));
    if (f.size() != 7) return false;
    TelemetryFrame t;
    if (!aprs_telemetry_detail::digits(f[0], 3, t.seq)) return false;
    for (size_t i = 0; i < 5; i++) if (!aprs_telemetry_detail::digits(f[i + 1], 3, t.raw[i])) return false;
    if (!aprs_telemetry_detail::bitString(f[6], t.bits)) return false;
    out = t;
    return true;
}

// A definitions message (PARM., UNIT., EQNS. or BITS.) into a station's definitions; false when it is none of them or is malformed
inline bool aprsTelemetryFeedDefs(const std::string& text, TelemetryDefs& defs) {
    return aprsTelemetryParseParm(text, defs) || aprsTelemetryParseUnit(text, defs) || aprsTelemetryParseEqns(text, defs) || aprsTelemetryParseBits(text, defs);
}

// Scaled analog values of a frame: value = a*x*x + b*x + c for each channel
inline std::array<double, 5> aprsTelemetryApply(const TelemetryDefs& defs, const int (&raw)[5]) {
    std::array<double, 5> out{};
    for (size_t i = 0; i < 5; i++) {
        const double x = raw[i];
        out[i] = defs.eqns[i][0] * x * x + defs.eqns[i][1] * x + defs.eqns[i][2];
    }
    return out;
}

} // namespace dect2
