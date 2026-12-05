// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_lc3.h"
#include "dect2/codec/codec_paths.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace dect2 {
namespace auracast {

namespace {
constexpr int kPcmFloat = 3;   // LC3_PCM_FORMAT_FLOAT

struct Lib {
    std::mutex mu;
    bool searched = false;
    std::string path;                 // override
    Lc3Api real; bool haveReal = false;
    const Lc3Api* test = nullptr;
    void* handle = nullptr;
    std::string why;
};
Lib& lib() { static Lib l; return l; }

void* openLib(const std::string& p) {
#ifdef _WIN32
    return reinterpret_cast<void*>(LoadLibraryExA(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH));
#else
    return dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}
void* symOf(void* h, const char* n) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(h), n));
#else
    return dlsym(h, n);
#endif
}
void closeLib(void* h) {
    if (!h) return;
#ifdef _WIN32
    FreeLibrary(reinterpret_cast<HMODULE>(h));
#else
    dlclose(h);
#endif
}

void search(Lib& l) {
    if (l.searched) return;
    l.searched = true;
    l.haveReal = false;
    std::vector<std::string> names;
    if (!l.path.empty()) names.push_back(l.path);
    else {
        const std::vector<std::string> base = {"liblc3.so.1", "liblc3.so", "liblc3.1.dylib", "liblc3.dylib", "lc3.dll", "liblc3.dll"};
        names = codec::systemLibraryPaths(base);
        for (const std::string& b : base) names.push_back(b);
    }
    for (const std::string& n : names) {
        void* h = openLib(n);
        if (!h) continue;
        Lc3Api a;
        a.decoderSize = reinterpret_cast<unsigned (*)(int, int)>(symOf(h, "lc3_decoder_size"));
        a.setupDecoder = reinterpret_cast<void* (*)(int, int, int, void*)>(symOf(h, "lc3_setup_decoder"));
        a.decode = reinterpret_cast<int (*)(void*, const void*, int, int, void*, int)>(symOf(h, "lc3_decode"));
        if (!a.decoderSize || !a.setupDecoder || !a.decode) { closeLib(h); continue; }
        l.handle = h; l.real = a; l.haveReal = true;
        return;
    }
}

// The functions to use now, or false (why filled)
bool current(Lc3Api& a, std::string& why) {
    Lib& l = lib();
    std::lock_guard<std::mutex> lk(l.mu);
    if (l.test) { a = *l.test; return true; }
    search(l);
    if (!l.haveReal) {
        why = "install liblc3 for sound, see the ? help (the LC3 codec is not part of OnAir SDR)";
        return false;
    }
    a = l.real;
    return true;
}
} // namespace

bool lc3Available() { Lc3Api a; std::string w; return current(a, w); }
std::string lc3Status() { Lc3Api a; std::string w; return current(a, w) ? std::string() : w; }

void lc3SetLibraryPath(const std::string& path) {
    Lib& l = lib();
    std::lock_guard<std::mutex> lk(l.mu);
    l.path = path; l.searched = false; l.haveReal = false;   // a library already loaded stays open: streams may still use it
}
void lc3SetApiForTest(const Lc3Api* api) { Lib& l = lib(); std::lock_guard<std::mutex> lk(l.mu); l.test = api; }

Lc3Stream::Lc3Stream() = default;
Lc3Stream::~Lc3Stream() = default;

bool Lc3Stream::configure(const Lc3Config& c, std::string& why) {
    ok_ = false; mem_.clear(); dec_.clear();
    const int dt = (int)std::llround(c.frameMs * 1000.0);
    if (c.samplingHz < 8000 || c.samplingHz > 48000 || (dt != 7500 && dt != 10000) || c.octets < 20 || c.octets > 400 || c.framesPerSdu < 1 || c.channels < 1 || c.channels > 8) {
        why = "the audio settings of this broadcast are not valid LC3";
        return false;
    }
    if (!current(api_, why)) return false;
    const unsigned sz = api_.decoderSize(dt, c.samplingHz);
    if (sz == 0) { why = "this LC3 library does not support the broadcast's audio settings (" + std::to_string(c.samplingHz) + " Hz)"; return false; }
    mem_.resize((size_t)c.channels);
    dec_.resize((size_t)c.channels);
    for (int ch = 0; ch < c.channels; ch++) {
        mem_[(size_t)ch].assign((sz + 7) / 8, 0);
        dec_[(size_t)ch] = api_.setupDecoder(dt, c.samplingHz, c.samplingHz, mem_[(size_t)ch].data());
        if (!dec_[(size_t)ch]) { why = "the LC3 library would not start for these audio settings"; mem_.clear(); dec_.clear(); return false; }
    }
    cfg_ = c; ns_ = (int)((long long)dt * c.samplingHz / 1000000); ok_ = true;
    return true;
}

bool Lc3Stream::decodeSdu(const uint8_t* d, size_t n, int lostBefore, std::vector<float>& out) {
    if (!ok_) return false;
    const size_t perBlock = (size_t)cfg_.octets * (size_t)cfg_.channels;
    if (n != perBlock * (size_t)cfg_.framesPerSdu) return false;
    std::vector<float> one((size_t)ns_);
    const int chn = cfg_.channels;
    auto frame = [&](const uint8_t* in, int bytes) {   // in == nullptr: conceal; appends ns_ x chn samples
        const size_t at = out.size();
        out.resize(at + (size_t)ns_ * (size_t)chn);
        for (int ch = 0; ch < chn; ch++) {
            const int r = api_.decode(dec_[(size_t)ch], in ? in + (size_t)ch * (size_t)cfg_.octets : nullptr, in ? bytes : 0, kPcmFloat, one.data(), 1);
            if (r < 0) std::fill(one.begin(), one.end(), 0.f);
            else if (r == 1 || !in) plc_++;
            for (int i = 0; i < ns_; i++) out[at + (size_t)i * (size_t)chn + (size_t)ch] = one[(size_t)i];
        }
    };
    for (int k = 0; k < std::min(lostBefore, 16); k++)
        for (int b = 0; b < cfg_.framesPerSdu; b++) frame(nullptr, 0);
    for (int b = 0; b < cfg_.framesPerSdu; b++) frame(d + (size_t)b * perBlock, cfg_.octets);
    return true;
}

} // namespace auracast
} // namespace dect2
