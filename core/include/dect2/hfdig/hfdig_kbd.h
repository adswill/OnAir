// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Keyboard-to-keyboard modes as one decoder of the HF digital receiver (hfdig_rx.h, decoder bit 32): Olivia, Contestia, MFSK,
// THOR, DominoEX and Hellschreiber. One family runs at a time (setConfig); each is its own entry in the mode list (modes.cpp).
// This header, hfdig_kbd*.cpp and app/hfdig/hfdig_kbd_ui.cpp belong to these modes alone. The parameters follow fldigi (GPL, w1hkj/fldigi):
//   Olivia     MFSK of 2^n tones (4 .. 256) in 125 .. 2000 Hz; each block of n seven-bit characters is Walsh-Hadamard coded (64 symbols),
//              scrambled with a fixed code, spread over the tones; the receiver searches time and frequency (Jalocha's code)
//   Contestia  the same with six-bit characters (32 symbols per block), another scrambling code, upper case only
//   MFSK       MFSK4 .. MFSK128 and the long interleaver modes MFSK64L / MFSK128L: 8, 16 or 32 tones, Gray coded, K = 7 convolutional code with a diagonal
//              interleaver (10, 20, 400 or 800 symbols), varicode text; MFSK16 / 32 / 64 / 128 also receive fldigi's pictures (Shortwave Radiogram), see KbdPicture
//   DominoEX   18 tones, incremental frequency keying (the tone changes by 2 + symbol), no FEC, the DominoEX varicode
//   THOR       as DominoEX with the K = 7 and K = 15 convolutional codes, the interleaver and the THOR varicode
//   Hell       Feld Hell, Slow Hell, Hell 80, HellX5 and HellX9: the characters as 7 x 14 pixel columns, on and off keying of one tone,
//              shown as a picture
// Test audio (hfdig_gen.h): modeOpt[0] = 26 Olivia, 27 Contestia, 28 MFSK, 29 THOR, 30 DominoEX, 31 Hell;
//   modeOpt[1] Olivia / Contestia: tones index (0: 32 tones .. see kbdTonesList)   modeOpt[2] bandwidth index (0: 1000 Hz)
//   modeOpt[1] other families: variant (0: the family's default)                 modeVal[0] tuning error of the audio in Hz
//   modeVal[1] sample clock error in ppm of the transmitter
// Checked against the fldigi source's tables and parameters; no recordings of real stations were available.
#pragma once
#include "hfdig_rx.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {

struct SynthConfig;
class HfdigTestAudio;

enum KbdFamily { KbdOlivia = 0, KbdContestia, KbdMfsk, KbdThor, KbdDominoex, KbdHell, kKbdFamilies };

constexpr int kKbdTextMax = 8000;       // characters kept in the telemetry text
constexpr int kKbdHellRows = 14;        // pixel rows of a Hell character
constexpr int kKbdHellMaxCols = 3000;   // columns kept in the picture (a ring)

const char* kbdFamilyName(int family);                  // "Olivia", ...
int kbdVariantCount(int family);                        // MFSK, THOR, DominoEX, Hell: the variants; Olivia and Contestia: 0
const char* kbdVariantName(int family, int variant);    // "MFSK16", "THOR 22", "DominoEX 11", "Feld Hell"
extern const int kKbdTonesList[8];                      // Olivia / Contestia tones: 2 4 8 16 32 64 128 256
extern const int kKbdBwList[5];                         // 125 250 500 1000 2000
int kbdDefaultVariant(int family);
double kbdBandwidthHz(const struct KbdConfig& c);       // occupied bandwidth of the signal

struct KbdConfig {
    int family = KbdOlivia;
    int tones = 32, bandwidth = 1000;   // Olivia and Contestia
    int variant = -1;                   // the others (-1: the default of the family)
    double centreHz = 1500;             // audio frequency of the middle of the signal
    bool autoCentre = true;             // look for the signal in the audio while none is locked
    bool edgeTones = false;             // Olivia / Contestia transmitter: start and end the burst with the two edge tones (lowest and highest tone together, 1 s each)
    bool autoParams = false;            // Auto: the tones and bandwidth, or the variant, are found from the signal (kbdAutoAnalyse); the values above are then only the starting point
};

// A picture sent inside an MFSK stream (fldigi's picture mode, as Shortwave Radiogram sends them): the text says "Pic:WxH[C][pN];", then every pixel is
// one short burst of a tone whose frequency across the signal's bandwidth is its brightness. Grey pictures are W x H samples, colour pictures
// three planes (red, green, blue) per row.
struct KbdPicture {
    uint64_t id = 0;                    // 1, 2, 3 ...: a new number for every picture started
    int width = 0, height = 0;
    bool colour = false;
    int spp = 8;                        // samples per pixel at 8 kHz: 8 normal (X1), 4 (X2), 2 (X4)
    int samplesDone = 0;                // pixel samples received (grey W*H, colour 3*W*H when complete)
    int samplesTotal = 0;
    bool done = false;                  // the last pixel arrived
    double unixTime = 0;                // when it started
    std::vector<uint8_t> rgb;           // width * height * 3, row 0 on top
};
constexpr int kKbdPicHistory = 8;       // finished pictures kept

// One guess of Auto for the keyboard modes: the set that gave the best text. Olivia / Contestia: tones and bandwidth; the others: variant.
struct KbdAutoHyp {
    int tones = 0, bandwidth = 0, variant = -1;
    double centreHz = 0;
    float score = 0;                    // characters x how readable they are, squared (Hell: strength of the keying line)
    uint32_t chars = 0;
    double readable = 0;
};
// A stretch of 8 kHz audio for the given family: best first, at most maxHyps; empty when no set gives readable text
std::vector<KbdAutoHyp> kbdAutoAnalyse(const float* audio, size_t n, int family, int maxHyps = 3);

struct HfdigKbdTelemetry {
    int state = 0;                      // 0 searching, 1 locked (signal found and decoding)
    bool autoOn = false, autoLocked = false;   // Auto (KbdConfig::autoParams)
    int autoTones = 0, autoBandwidth = 0, autoVariant = -1;   // what it found
    bool autoSearching = false;         // the analysis is running or waiting for signal
    uint64_t audioSamples = 0;
    KbdConfig cfg;
    double centreHz = 0;                // where the decoder looks now (follows the signal)
    double offsetHz = 0;                // tuning error found by the decoder (Olivia / Contestia, MFSK)
    float snr = 0;                      // signal to noise ratio of the decoder's own measure, dB
    std::string text;                   // decoded text, the last kKbdTextMax characters
    uint64_t chars = 0;
    std::string callsign;               // the last callsign seen in the text ("" none)
    // Hell: the picture. Columns of kKbdHellRows pixels (0 .. 255, row 0 on top), oldest first; hellCols counts the columns kept.
    int hellCols = 0;
    uint64_t hellTotal = 0;             // columns received so far
    std::vector<uint8_t> hell;          // hellCols * kKbdHellRows
    // MFSK pictures: the one being received (or the last one, until the next starts) and the finished ones, newest first
    std::shared_ptr<const KbdPicture> picLive;
    std::vector<std::shared_ptr<const KbdPicture>> picHistory;
    uint64_t picSerial = 0;             // changes whenever picLive got more pixels
};

class HfdigKbd : public HfdigDecoder {
public:
    HfdigKbd();
    ~HfdigKbd() override;
    void reset() override;                            // the signal is forgotten; the text stays
    void feedAudio(const float* x, size_t n) override;
    void telemetry(HfdigKbdTelemetry& out) const;     // any thread
    void setConfig(const KbdConfig& c);               // any thread; takes effect at the next feedAudio (the text stays)
    KbdConfig config() const;
    void clearText();
    void clearPictures();                             // the picture being received and the finished ones
    void setLogCallback(std::function<void(const std::string&)> cb);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
std::unique_ptr<HfdigKbd> makeKbdDecoder();

// Callsign in a line of text (ITU shape: prefix, digit, suffix; at least one letter after the digit); "" when none
std::string kbdFindCallsign(const std::string& text);

// The transmitter (test audio and tests): the text repeated with a pause, with a tuning error and a sample clock error
struct KbdTxConfig {
    KbdConfig cfg;
    std::string text = "CQ CQ CQ DE LY0AIR LY0AIR PSE K  THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG 0123456789";
    double offsetHz = 0;                // added to the centre
    double clockPpm = 0;                // sample clock error of the transmitter
    double amp = 0.5;                   // peak
    double pauseSec = 0;                // silence after each pass of the text
    double leadSec = 0.3;
    // MFSK: a picture sent once, after `pictureAfterChars` characters of the text (fldigi's transmitter: header, flush, prologue, pixels, flush)
    std::shared_ptr<const KbdPicture> picture;     // rgb, width, height, colour, spp are used
    int pictureAfterChars = 40;
};
std::unique_ptr<HfdigTestAudio> makeKbdTx(const KbdTxConfig& cfg);
std::unique_ptr<HfdigTestAudio> makeKbdTestAudio(const SynthConfig& cfg);   // hfdig_kbd_gen.cpp: modeOpt[0] 26 .. 31

// Hellschreiber text in any script: the built-in glyphs cover ASCII, accented Latin, Cyrillic and Greek; a font file (.ttf / .otf) the user chose draws
// the rest (Chinese, Japanese, Korean, symbols). Nothing is bundled. An empty path goes back to the built-in glyphs; false with err when the file cannot be used.
namespace kbd {
bool hellLoadUserFont(const std::string& path, std::string& err);
std::string hellUserFontPath();
} // namespace kbd

} // namespace dect2
