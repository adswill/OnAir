// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OpenWebRX (a web SDR, WebSocket on port 8073) wire pieces that need no socket: the IMA ADPCM audio decoder, a tiny JSON number/string finder, and the
// text of the client's messages. Facts are those of OpenWebRX's own page (htdocs/openwebrx.js and lib/AudioEngine.js): the client says
// "SERVER DE CLIENT client=... type=receiver", sends connectionproperties, then dspcontrol start and the dspcontrol params; the server answers with JSON
// text ("config" with center_freq, samp_rate, audio_compression) and binary frames whose first byte is the type (2 = audio, 1/3 = spectrum, 4 = HD audio).
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace dect2 {
namespace owrx {

constexpr int kAudioRate = 12000;   // the output_rate asked for; OpenWebRX's own page asks for the sound card's rate
constexpr unsigned char kFrameAudio = 2;

// IMA ADPCM as OpenWebRX sends it: a stream of "SYNC" + int16 step index + int16 predictor (little endian), then 1001 bytes of nibbles (low nibble first),
// and again. "none" compression is plain little-endian int16.
class ImaAdpcm {
public:
    void reset() { *this = ImaAdpcm(); }
    // Appends the samples of one frame's payload to out.
    void decode(const unsigned char* d, size_t n, std::vector<int16_t>& out) {
        for (size_t i = 0; i < n; i++) {
            switch (phase_) {
                case 0:
                    if (d[i] != (unsigned char)"SYNC"[found_]) found_ = d[i] == 'S' ? 1 : 0; else found_++;
                    if (found_ == 4) { idx_ = 0; phase_ = 1; }
                    break;
                case 1:
                    sync_[idx_++] = d[i];
                    if (idx_ == 4) {
                        stepIndex_ = (int16_t)(sync_[0] | sync_[1] << 8);
                        predictor_ = (int16_t)(sync_[2] | sync_[3] << 8);
                        if (stepIndex_ < 0) stepIndex_ = 0;
                        if (stepIndex_ > 88) stepIndex_ = 88;
                        step_ = kStep[stepIndex_];
                        left_ = 1001;
                        phase_ = 2;
                    }
                    break;
                default:
                    out.push_back(nibble(d[i] & 0x0F));
                    out.push_back(nibble(d[i] >> 4));
                    if (--left_ == 0) { found_ = 0; phase_ = 0; }
                    break;
            }
        }
    }
private:
    int16_t nibble(int nb) {
        static const int kIdx[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
        stepIndex_ += kIdx[nb];
        if (stepIndex_ < 0) stepIndex_ = 0;
        if (stepIndex_ > 88) stepIndex_ = 88;
        int diff = step_ >> 3;
        if (nb & 1) diff += step_ >> 2;
        if (nb & 2) diff += step_ >> 1;
        if (nb & 4) diff += step_;
        if (nb & 8) diff = -diff;
        predictor_ += diff;
        if (predictor_ > 32767) predictor_ = 32767;
        if (predictor_ < -32768) predictor_ = -32768;
        step_ = kStep[stepIndex_];
        return (int16_t)predictor_;
    }
    static constexpr int kStep[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
                                      157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
                                      2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
                                      16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    int phase_ = 0, found_ = 0, idx_ = 0, left_ = 0;
    unsigned char sync_[4] = {0, 0, 0, 0};
    int stepIndex_ = 0, predictor_ = 0, step_ = 7;
};

// The value after "key": in a JSON text, as a number; false when the key is missing or its value is not a number. (Not a JSON parser: the first match wins.)
inline bool jsonNumber(const std::string& t, const char* key, double& v) {
    const std::string k = std::string("\"") + key + "\"";
    const size_t p = t.find(k);
    if (p == std::string::npos) return false;
    size_t q = t.find(':', p + k.size());
    if (q == std::string::npos) return false;
    q++;
    while (q < t.size() && (t[q] == ' ' || t[q] == '\t')) q++;
    if (q >= t.size() || !(t[q] == '-' || (t[q] >= '0' && t[q] <= '9'))) return false;
    v = strtod(t.c_str() + q, nullptr);
    return true;
}
// The string value after "key": (no escapes handled beyond \"); false when missing or not a string.
inline bool jsonString(const std::string& t, const char* key, std::string& v) {
    const std::string k = std::string("\"") + key + "\"";
    const size_t p = t.find(k);
    if (p == std::string::npos) return false;
    size_t q = t.find(':', p + k.size());
    if (q == std::string::npos) return false;
    q++;
    while (q < t.size() && (t[q] == ' ' || t[q] == '\t')) q++;
    if (q >= t.size() || t[q] != '"') return false;
    v.clear();
    for (q++; q < t.size() && t[q] != '"'; q++) {
        if (t[q] == '\\' && q + 1 < t.size()) q++;
        v += t[q];
    }
    return q < t.size();
}

inline std::string helloText() { return "SERVER DE CLIENT client=onair type=receiver"; }
inline std::string connPropsText() { return "{\"type\":\"connectionproperties\",\"params\":{\"output_rate\":" + std::to_string(kAudioRate) + ",\"hd_output_rate\":" + std::to_string(kAudioRate) + "}}"; }
inline std::string startText() { return "{\"type\":\"dspcontrol\",\"action\":\"start\"}"; }
inline std::string paramsText(int lowCut, int highCut, long long offsetHz, const std::string& mod) {
    return "{\"type\":\"dspcontrol\",\"params\":{\"low_cut\":" + std::to_string(lowCut) + ",\"high_cut\":" + std::to_string(highCut) + ",\"offset_freq\":" + std::to_string(offsetHz) +
           ",\"mod\":\"" + mod + "\"}}";
}

} // namespace owrx
} // namespace dect2
