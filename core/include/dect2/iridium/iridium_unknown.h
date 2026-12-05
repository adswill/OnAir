// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium "unknown bursts" log: every burst the detector finds that the decoder cannot read (no unique word, or a frame of unknown type)
// as one text line, with an optional clip of the burst's samples, so that people can record what OnAir cannot read and send it in.
//
// Line (no header, '\n' ended):
//   UNK: <unix time s %.6f> <frequency Hz %.0f> <length ms %.2f> <peak dB %.1f> <snr dB %.1f> <reason uw|frame> <clip offset> <clip length>
//   time = start of the burst; frequency = absolute (tuned centre + offset); length = the burst itself (no detector margins);
//   peak = strongest FFT bin over the noise floor; snr = Es/N0 of the demodulator when it found a unique word candidate, else the peak;
//   reason uw = no unique word found, frame = unique word found but the frame is of an unknown type.
// Clips (when on): <name>.cs8 next to the log, one clip after the other: the burst mixed to 0 Hz, low-passed and resampled to 500 kHz
// complex, 1 ms before and after, interleaved int8 (I, Q), scaled so the clip's largest value is 120 (the level is the peak dB of the line).
// For a burst without a unique word the frequency is the spectral centre of the burst (iridiumCentroidHz), and a detection that overlaps one logged
// within 60 kHz in the last 100 ms, or is shorter than 1 ms, writes no line.
// clip offset / length are in complex samples of that file; -1 -1 when there is no clip (clips off, or the size cap was reached).
#pragma once
#include "dect2/common/ring.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace dect2 {

constexpr double kIridiumClipRate = 500e3;

// The burst x (n samples at rate) mixed by -freqHz, low-passed and resampled to kIridiumClipRate, as interleaved int8. Returns the number of complex samples.
size_t iridiumClip(const cf32* x, size_t n, double rate, double freqHz, std::vector<int8_t>& out);

// The burst's centre by its spectrum: x (n samples at rate) is mixed by -freqHz, averaged down to about 250 kHz, and the power-weighted mean frequency
// (noise floor taken off, within +-50 kHz of freqHz) is returned as an offset from freqHz in Hz. The detector's bins are ~10 kHz wide, so its
// frequency is up to 15 kHz off for a burst the demodulator found no unique word in. 0 when there is nothing to measure.
double iridiumCentroidHz(const cf32* x, size_t n, double rate, double freqHz);

struct IridiumUnknownEntry {
    double unixTime = 0, absHz = 0, lenMs = 0, peakDb = 0, snrDb = 0;
    bool frame = false;              // reason: false = uw, true = frame
};

class IridiumUnknownLog {
public:
    ~IridiumUnknownLog();
    // path: the lines file; the clips go to the same name with .cs8. Truncates both. capBytes: the clip file stops growing at this size.
    bool open(const std::string& path, bool clips, uint64_t capBytes, std::string* err = nullptr);
    void close();
    bool isOpen() const { return open_.load(std::memory_order_relaxed); }
    bool wantsClip() const { return open_.load(std::memory_order_relaxed) && clips_.load(std::memory_order_relaxed) && !full_.load(std::memory_order_relaxed); }
    // clip: interleaved int8 as iridiumClip returns it (nSamples complex), or null for a line without one
    void write(const IridiumUnknownEntry& e, const int8_t* clip, size_t nSamples);
    uint64_t lines() const { return lines_.load(); }
    uint64_t clipBytes() const { return clipBytes_.load(); }
    uint64_t capBytes() const { return cap_.load(); }
    bool clipsFull() const { return full_.load(); }          // the size cap stopped the clips; lines go on
    std::string path() const;
    std::string clipPath() const;
private:
    mutable std::mutex mu_;
    FILE* f_ = nullptr;
    FILE* c_ = nullptr;
    std::string path_, clipPath_;
    std::atomic<bool> open_{false}, clips_{false}, full_{false};
    std::atomic<uint64_t> lines_{0}, clipBytes_{0}, cap_{0};
};

} // namespace dect2
