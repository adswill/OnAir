// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SSTV decoder of the HF digital receiver (hfdig_rx.h): gets the 8 kHz upper sideband audio, finds the VIS header (or, when it was missed,
// the line sync pulses at a known line period), and builds the picture line by line. Modes: Robot 36 and 72, Martin M1 and M2, Scottie
// S1, S2 and DX, PD50, PD90, PD120 and PD180, Wraase SC2-180, and the black and white Robot 24 and Robot 36 (luminance only). This header, hfdig_sstv.cpp (+ hfdig_sstv_*.cpp) and app/hfdig/hfdig_sstv_ui.cpp
// belong to SSTV alone.
//
// The decoder reports one picture at a time (the one being received, or the last one) and the last kSstvHistory finished ones. Pictures
// are shared, never changed after they are handed out: the telemetry copy is cheap.
//
// Test audio (hfdig_gen.h; modeOpt[0] = 1 picks SSTV):
//   modeOpt[1]  mode, index into the table (sstvModeInfo(): 0 Robot 36, 1 Robot 72, 2 Martin M1, 3 Martin M2, 4 Scottie S1, 5 Scottie S2,
//               6 Scottie DX, 7 PD50, 8 PD90, 9 PD120, 10 PD180, 11 Wraase SC2-180, 12 Robot 24 B&W, 13 Robot 36 B&W, 14 Robot 8 B&W, 15 Robot 12 B&W, 16 Robot 12, 17 Robot 24)
//   modeOpt[2]  1: leave out the VIS header (the decoder then picks the mode from the line period)
//   modeVal[0]  tuning error of the audio in Hz (all tones move up by it); cfg.sroPpm: error of the sample clock in ppm
// The picture is sstvTestPicture(): colour bars, a grey gradient and "OnAir" in blocks; it is sent once with a pause before and after, over
// and over.
#pragma once
#include "hfdig_rx.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {

constexpr int kSstvHistory = 8;

struct HfdigSstvImage {
    uint64_t id = 0;                 // one number per picture, the same for all its copies; grows with every picture
    std::string mode;                // "Robot 36", ...
    int width = 0, height = 0;
    int lines = 0;                   // picture rows decoded so far (height when complete)
    bool complete = false;           // all lines received
    double slantPpm = 0;
    int64_t unixTime = 0;            // when the picture started
    uint64_t supersedes = 0;         // the id of the picture this one is the re-decode of (the screen replaces it)
    std::vector<uint8_t> rgb;        // width * height * 3, row by row
};

struct HfdigSstvTelemetry {
    int state = 0;                   // 0 idle (searching for a VIS header), 1 receiving, 2 done (the last picture is complete or was cut off)
    uint64_t audioSamples = 0;       // audio samples fed since the last reset
    std::string mode;                // of the picture being received or the last one
    int visCode = -1;                // VIS code that started it, -1 = none seen (mode picked from the line period)
    int width = 0, height = 0;
    int lines = 0;                   // picture rows decoded
    double slantPpm = 0;             // line period error of the signal against the receiver's clock
    double offsetHz = 0;             // tuning error measured on the sync pulses
    int modeIndex = -1;              // table index of the picture on show (sstvModeInfo), -1 none
    bool adjustable = false;         // a finished picture with its stored audio: slant, shift and mode can be changed
    uint64_t imageSeq = 0;           // grows whenever `image` changed
    uint64_t picturesDone = 0;       // pictures finished since the program started
    std::shared_ptr<const HfdigSstvImage> image;                  // the picture being received, or the last one; null before the first
    std::vector<std::shared_ptr<const HfdigSstvImage>> history;   // finished pictures, newest first, up to kSstvHistory
};

// The modes the decoder knows, in the order of the test audio's modeOpt[1]
struct SstvModeInfo {
    int vis;                         // VIS code
    const char* name;
    int width, height;
    double lineMs;                   // time of one transmitted line (PD: two picture rows)
    double syncMs;                   // length of the 1200 Hz line sync pulse
};
int sstvModeCount();
const SstvModeInfo& sstvModeInfo(int index);

// The test picture at this size (colour bars, grey gradient, blocks), RGB bytes row by row
void sstvTestPicture(int width, int height, std::vector<uint8_t>& rgb);
// White block-letter caption on the last rows (callsign / a short label)
void sstvStampText(int width, int height, std::vector<uint8_t>& rgb, const std::string& text);

class HfdigSstv : public HfdigDecoder {
public:
    HfdigSstv();
    ~HfdigSstv() override;
    void reset() override;                           // the picture being received is dropped; the finished ones stay
    void feedAudio(const float* x, size_t n) override;
    void telemetry(HfdigSstvTelemetry& out) const;   // the receiver thread, between feedAudio() calls
    // the receiver thread: the finished pictures from a results file, or none (the user's Clear)
    void setHistory(std::vector<std::shared_ptr<const HfdigSstvImage>> h);
    // the noise-adaptive picture filter (on by default; a clean picture passes unchanged). Off: the pixels as measured, as in 3.9
    // (thread safe: an atomic flag, read by the receiver thread)
    void setNoiseFilter(bool on);
    // manual control (thread safe: queued, run by the receiver thread at its next feedAudio() / telemetry())
    void manualStart(int mode);                  // a picture begins now in this mode (index), no VIS header or sync wait
    void manualStop();                           // ends the picture and keeps it
    // the current (or last) picture again from its stored audio, in `mode` (index; -1: as first detected), slant in ppm and
    // horizontal shift in pixels on top of the measured ones (absolute values; shift > 0 moves the picture to the right)
    void redecode(int mode, double slantPpm, double offsetPx);

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

std::unique_ptr<HfdigSstv> makeSstvDecoder();

} // namespace dect2
