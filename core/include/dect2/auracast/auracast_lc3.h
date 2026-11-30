// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LC3 sound of an Auracast broadcast. The LC3 codec is never bundled: liblc3 is loaded at run time from the user's own installation
// (liblc3.so.1 / liblc3.so, liblc3.1.dylib / liblc3.dylib, lc3.dll / liblc3.dll; the OnAir codecs folders first, then the system), and only
// three of its functions are used: lc3_decoder_size, lc3_setup_decoder, lc3_decode (a call with no data conceals a lost frame).
// Without the library every function here reports "not available" and the receiver keeps showing metadata only (docs/CODECS.md).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {
namespace auracast {

// The three liblc3 entry points (lc3.h). pcm format 3 = float, stride in samples. A decoder handle is a pointer into the caller's memory.
struct Lc3Api {
    unsigned (*decoderSize)(int dtUs, int srHz) = nullptr;
    void* (*setupDecoder)(int dtUs, int srHz, int srPcmHz, void* mem) = nullptr;
    int (*decode)(void* dec, const void* in, int nbytes, int pcmFormat, void* pcm, int stride) = nullptr;
};

bool lc3Available();                        // loads the library once; false when it is not installed
std::string lc3Status();                    // plain words: "" when available, else why not and what to do
void lc3SetLibraryPath(const std::string& path);   // tests and Settings: look only here ("" = the normal search); forgets what was loaded
void lc3SetApiForTest(const Lc3Api* api);          // tests: use these functions instead of the library (nullptr = back to the library)

// The codec settings of one BIS (from the BASE): what LC3 needs to cut an SDU into frames.
struct Lc3Config {
    int samplingHz = 0; double frameMs = 0; int octets = 0, framesPerSdu = 1, channels = 1;
    bool operator==(const Lc3Config& o) const { return samplingHz == o.samplingHz && frameMs == o.frameMs && octets == o.octets && framesPerSdu == o.framesPerSdu && channels == o.channels; }
};

// Decodes the SDUs of one BIS: Codec_Frame_Blocks_Per_SDU blocks, each with one codec frame per audio channel (ascending channel allocation).
class Lc3Stream {
public:
    Lc3Stream();
    ~Lc3Stream();
    bool configure(const Lc3Config& c, std::string& why);      // false (and why, in plain words) when the library is missing or the settings are not valid LC3
    bool configured() const { return ok_; }
    const Lc3Config& config() const { return cfg_; }
    int samplesPerFrame() const { return ns_; }
    // One SDU, interleaved float PCM appended to out. lostBefore: whole SDUs lost just before it (each concealed). false when the SDU has the wrong length.
    bool decodeSdu(const uint8_t* d, size_t n, int lostBefore, std::vector<float>& out);
    uint64_t concealed() const { return plc_; }
private:
    Lc3Config cfg_; bool ok_ = false; int ns_ = 0;
    Lc3Api api_;
    std::vector<std::vector<uint64_t>> mem_;     // one decoder per channel
    std::vector<void*> dec_;
    uint64_t plc_ = 0;
};

} // namespace auracast
} // namespace dect2
