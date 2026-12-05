// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// AVS+ video through the user's FFmpeg add-on (avsplus_dec.h). Same loading model as core/src/audio/ac4_dec.cpp.
#include "dect2/tv/avsplus_dec.h"
#include "../source/native_common.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <map>
#include <set>
#include "dect2/common/diag.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}
#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace dect2 {

namespace {

#if defined(_WIN32)
using LibHandle = HMODULE;
LibHandle openLib(const std::string& p) { return LoadLibraryExA(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH); }
void* symOf(LibHandle h, const char* n) { return (void*)GetProcAddress(h, n); }
void closeLib(LibHandle h) { FreeLibrary(h); }
#else
using LibHandle = void*;
LibHandle openLib(const std::string& p) { return dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* symOf(LibHandle h, const char* n) { return dlsym(h, n); }
void closeLib(LibHandle h) { dlclose(h); }
#endif

std::string lowerS(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

struct Lib {
    LibHandle codec = nullptr, util = nullptr;
    unsigned (*avcodec_version)() = nullptr;
    const AVCodec* (*find_decoder_by_name)(const char*) = nullptr;
    AVCodecContext* (*alloc_context3)(const AVCodec*) = nullptr;
    int (*open2)(AVCodecContext*, const AVCodec*, AVDictionary**) = nullptr;
    void (*free_context)(AVCodecContext**) = nullptr;
    int (*send_packet)(AVCodecContext*, const AVPacket*) = nullptr;
    int (*receive_frame)(AVCodecContext*, AVFrame*) = nullptr;
    void (*flush_buffers)(AVCodecContext*) = nullptr;
    AVPacket* (*packet_alloc)() = nullptr;
    void (*packet_free)(AVPacket**) = nullptr;
    int (*new_packet)(AVPacket*, int) = nullptr;
    void (*packet_unref)(AVPacket*) = nullptr;
    AVFrame* (*frame_alloc)() = nullptr;
    void (*frame_free)(AVFrame**) = nullptr;
    void (*frame_unref)(AVFrame*) = nullptr;
};

struct LibState {
    std::mutex mu;
    bool searched = false;
    std::string dir;                // test override
    std::string decoderName;        // empty: env, else "cavs"
    std::string fixedName;          // a state made for another decoder of the add-on library ("ac3"): always this name
    AvsPlusLibInfo info;
    std::unique_ptr<Lib> lib;
    double lastPoll = -1e9;
};
// One state per decoder name: "" is the AVS+ decoder (its name may be set by env / test), any other key is that decoder of the same library (AC-3: #684).
std::mutex gMapMu;
std::string gTestDir;
std::map<std::string, std::unique_ptr<LibState>>& stateMap() { static std::map<std::string, std::unique_ptr<LibState>> m; return m; }
LibState& S(const std::string& key = std::string()) {
    std::lock_guard<std::mutex> lk(gMapMu);
    auto& slot = stateMap()[key];
    if (!slot) { slot = std::make_unique<LibState>(); slot->fixedName = key; slot->dir = gTestDir; }
    return *slot;
}

double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string wantedName(const LibState& s) {
    if (!s.fixedName.empty()) return s.fixedName;
    if (!s.decoderName.empty()) return s.decoderName;
    if (const char* e = getenv("DECT2_AVSPLUS_DECODER")) if (*e) return e;
    return "cavs";
}

#define NEED(h, field, name) do { (field) = (decltype(field))symOf(h, name); if (!(field)) { miss = name; return false; } } while (0)

bool resolve(Lib& L, std::string& miss) {
    NEED(L.codec, L.avcodec_version, "avcodec_version");
    NEED(L.codec, L.find_decoder_by_name, "avcodec_find_decoder_by_name");
    NEED(L.codec, L.alloc_context3, "avcodec_alloc_context3");
    NEED(L.codec, L.open2, "avcodec_open2");
    NEED(L.codec, L.free_context, "avcodec_free_context");
    NEED(L.codec, L.send_packet, "avcodec_send_packet");
    NEED(L.codec, L.receive_frame, "avcodec_receive_frame");
    NEED(L.codec, L.flush_buffers, "avcodec_flush_buffers");
    NEED(L.codec, L.packet_alloc, "av_packet_alloc");
    NEED(L.codec, L.packet_free, "av_packet_free");
    NEED(L.codec, L.new_packet, "av_new_packet");
    NEED(L.codec, L.packet_unref, "av_packet_unref");
    NEED(L.util, L.frame_alloc, "av_frame_alloc");
    NEED(L.util, L.frame_free, "av_frame_free");
    NEED(L.util, L.frame_unref, "av_frame_unref");
    return true;
}

std::vector<std::string> candidates(const std::string& dir, const char* stem) {
    std::vector<std::string> v;
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        const std::string n = e.path().filename().string();
        const std::string a = std::string("lib") + stem, b = stem;
        size_t at = std::string::npos;
        if (n.compare(0, a.size(), a) == 0) at = a.size();
        else if (n.compare(0, b.size(), b) == 0) at = b.size();
        if (at == std::string::npos || at >= n.size() || (n[at] != '.' && n[at] != '-')) continue;
#if defined(_WIN32)
        if (lowerS(n).rfind(".dll") != n.size() - 4) continue;
#else
        if (n.find(".dylib") == std::string::npos && n.find(".so") == std::string::npos) continue;
#endif
        if (!std::filesystem::is_regular_file(e.path(), ec) && !std::filesystem::is_symlink(e.path(), ec)) continue;
        v.push_back(e.path().string());
    }
    std::sort(v.begin(), v.end(), [](const std::string& x, const std::string& y) { return native::newerVersion(x, y); });
    return v;
}

// Loads (and keeps loaded) the libraries `stem` of a folder that a libavcodec may depend on. A failure is not an error: not every build needs them.
void preloadSiblings(const std::string& dir, const char* stem) {
    for (const std::string& p : candidates(dir, stem)) { if (openLib(p)) break; }
}

std::vector<std::string> searchFolders(const std::string& override) {
    std::vector<std::string> v;
    if (!override.empty()) { v.push_back(override); return v; }
    if (const char* e = getenv("DECT2_AVSPLUS_DIR")) if (*e) v.push_back(e);
    { const std::string x = dect2::codec::externalFfmpegDir(); if (!x.empty()) v.push_back(x); }   // the user's own FFmpeg folder (Settings)
    for (auto& d : native::codecFolders()) v.push_back(d);
    return v;
}

// A search that replaces the library must not free the old one: a decoder (or a parked context) still points at it, and a freed table of function
// pointers is a crash on the next call.
std::vector<std::unique_ptr<Lib>>& retiredLibs() { static std::vector<std::unique_ptr<Lib>> v; return v; }

void doSearch(LibState& s) {
    s.info = AvsPlusLibInfo();
    if (s.lib) { static std::mutex rm; std::lock_guard<std::mutex> lk(rm); retiredLibs().push_back(std::move(s.lib)); }
    s.lib.reset();
    std::string anyFound, abiMsg;
    const std::string name = wantedName(s);
    for (const std::string& rawDir : searchFolders(s.dir)) {
        std::string dir = rawDir;
        if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') dir += '/';
        for (const std::string& cp : candidates(dir, "avcodec")) {
            for (const std::string& up : candidates(dir, "avutil")) {
                auto L = std::make_unique<Lib>();
                L->util = openLib(up);
                if (!L->util) continue;
                preloadSiblings(dir, "swresample");   // libavcodec of some builds needs libswresample (#753, #743): loaded after libavutil, before libavcodec
                L->codec = openLib(cp);
                if (!L->codec) { closeLib(L->util); continue; }
                std::string miss;
                if (!resolve(*L, miss)) { closeLib(L->codec); closeLib(L->util); continue; }
                const unsigned ver = L->avcodec_version();
                if (!s.info.found) { s.info.found = true; s.info.path = cp; s.info.utilPath = up; s.info.avcodecVersion = (int)ver; }
                if (!avsPlusAbiOk(ver)) { abiMsg = cp + " is libavcodec " + std::to_string(ver >> 16) + ", a version this loader does not know"; continue; }
                const AVCodec* c = L->find_decoder_by_name(name.c_str());
                if (!c) { anyFound = cp; continue; }   // not unloaded: another FFmpeg is looked at, and unloading a FFmpeg is not worth the risk
                s.info.found = true; s.info.hasDecoder = true;
                s.info.path = cp; s.info.utilPath = up; s.info.avcodecVersion = (int)ver;
                s.info.message.clear();
                s.lib = std::move(L);
                return;
            }
        }
    }
    if (!abiMsg.empty() && s.info.found) s.info.message = abiMsg;
    else if (s.info.found)
        s.info.message = "libavcodec was found (" + (anyFound.empty() ? s.info.path : anyFound) + ") but it has no \"" + name + "\" decoder: it is not an FFmpeg with the AVS+ patch";
    else
        s.info.message = "no libavcodec / libavutil in the codecs folders";
}

} // namespace

bool avsPictureSane(const AvsPicture& p) {
    // a broken decoder's picture size would make the RGBA copy ask for gigabytes (bad_alloc, an abort with no log): 16 M pixels at most
    return p.w > 0 && p.h > 0 && p.w <= 8192 && p.h <= 8192 && (int64_t)p.w * p.h <= 16 * 1024 * 1024 && p.data[0];
}

bool avsPlusAbiOk(unsigned v) { const unsigned major = v >> 16; return major >= 59 && major <= 64; }   // FFmpeg 5.0 (59) .. 9.x (63), one more for the next

AvsPlusLibInfo avsPlusLibrary(bool rescan) {
    LibState& s = S();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.searched || rescan) { doSearch(s); s.searched = true; s.lastPoll = nowSec(); }
    return s.info;
}

bool avsPlusPoll(double minIntervalSec) {
    LibState& s = S();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.searched && s.info.hasDecoder) return true;
    const double t = nowSec();
    if (!s.searched || t - s.lastPoll >= minIntervalSec) { doSearch(s); s.searched = true; s.lastPoll = t; }
    return s.info.hasDecoder;
}

void avsPlusSetLibraryDir(const std::string& dir) {
    std::vector<LibState*> all;
    { std::lock_guard<std::mutex> lk(gMapMu); gTestDir = dir; for (auto& kv : stateMap()) all.push_back(kv.second.get()); }
    for (LibState* s : all) { std::lock_guard<std::mutex> lk(s->mu); s->dir = dir; s->searched = false; }
}
void avsPlusSetDecoderName(const std::string& name) { LibState& s = S(); std::lock_guard<std::mutex> lk(s.mu); s.decoderName = name; s.searched = false; }
std::vector<std::string> avsPlusSearchFolders() { LibState& s = S(); std::lock_guard<std::mutex> lk(s.mu); return searchFolders(s.dir); }

std::string avsPlusNote(const AvsPlusLibInfo& info) {
    if (info.hasDecoder) return std::string();
    if (info.found && !info.message.empty()) return "AVS+ video: the AVS+ add-on cannot be used (" + info.message + ")";
    return "AVS+ video: install the AVS+ add-on to see the picture";
}

// ===================================================================================================================================
// the decoder
// ===================================================================================================================================

namespace {
std::mutex gParkMu;
std::vector<std::pair<const Lib*, AVCodecContext*>>& parked() { static std::vector<std::pair<const Lib*, AVCodecContext*>> v; return v; }
}
size_t avsPlusParkedContexts() { std::lock_guard<std::mutex> lk(gParkMu); return parked().size(); }

struct AvsPlusDecoder::Impl {
    const Lib* L = nullptr;
    AVCodecContext* ctx = nullptr;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    std::string err;
    std::multiset<std::pair<int64_t, bool>> pending;   // (pts, key) of the packets sent whose picture has not come out yet
    ~Impl() {
        if (!L) return;
        // The add-on's decoder is never closed: a closing FFmpeg decoder of a user build crashed the app (#753, #743, a fault in the decoder's
        // close function). The context is flushed and parked; the next open() takes it back.
        if (ctx) { L->flush_buffers(ctx); std::lock_guard<std::mutex> lk(gParkMu); parked().push_back({L, ctx}); ctx = nullptr; }
        if (pkt) L->packet_free(&pkt);
        if (frame) L->frame_free(&frame);
    }
};

AvsPlusDecoder::AvsPlusDecoder() : p_(new Impl) {}
AvsPlusDecoder::~AvsPlusDecoder() = default;
bool AvsPlusDecoder::isOpen() const { return p_->ctx != nullptr; }
std::string AvsPlusDecoder::error() const { return p_->err; }

bool AvsPlusDecoder::open() {
    if (p_->ctx) return true;
    const Lib* L = nullptr;
    std::string name;
    {
        LibState& s = S();
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.searched) { doSearch(s); s.searched = true; }
        if (!s.lib) { DIAG_DEBUG(475358, "The AVS+ decoder add-on library was not found or could not be loaded, so AVS+ video has no picture."); p_->err = s.info.message.empty() ? "AVS+ add-on not found" : s.info.message; return false; }
        L = s.lib.get();   // never freed: the library stays loaded
        name = wantedName(s);
    }
    p_->L = L;
    const AVCodec* c = L->find_decoder_by_name(name.c_str());
    if (!c) { DIAG(203683, "The AVS+ decoder add-on has no decoder named %s, so AVS+ video has no picture.", name.c_str()); p_->err = "the add-on has no \"" + name + "\" decoder"; return false; }
    {
        std::lock_guard<std::mutex> lk(gParkMu);
        auto& pk = parked();
        for (size_t i = 0; i < pk.size(); i++) if (pk[i].first == L) { p_->ctx = pk[i].second; pk.erase(pk.begin() + (long)i); break; }
    }
    if (!p_->ctx) {
        AVCodecContext* x = L->alloc_context3(c);
        if (!x) { p_->err = "out of memory"; return false; }
        if (L->open2(x, c, nullptr) < 0) {   // x is left alone (not freed): freeing a half-opened decoder of a user build is not safe
            DIAG(536967, "The AVS+ decoder %s from the add-on did not open, so AVS+ video has no picture.", name.c_str());
            p_->err = "the AVS+ decoder would not open"; return false;
        }
        p_->ctx = x;
    }
    p_->pkt = L->packet_alloc();
    p_->frame = L->frame_alloc();
    if (!p_->pkt || !p_->frame) { p_->err = "out of memory"; return false; }
    return true;
}

void AvsPlusDecoder::flush() {
    if (!p_->ctx) return;
    p_->L->flush_buffers(p_->ctx);
    p_->pending.clear();
}

bool AvsPlusDecoder::send(const uint8_t* data, size_t size, int64_t pts, bool key) {
    if (!p_->ctx || !data || size == 0 || size > (1u << 26)) return false;
    const Lib& L = *p_->L;
    L.packet_unref(p_->pkt);
    if (L.new_packet(p_->pkt, (int)size) < 0) return false;
    memcpy(p_->pkt->data, data, size);
    p_->pkt->pts = pts == INT64_MIN ? AV_NOPTS_VALUE : pts;
    p_->pkt->dts = AV_NOPTS_VALUE;
    const int r = L.send_packet(p_->ctx, p_->pkt);
    L.packet_unref(p_->pkt);
    sent++;
    if (r < 0 && r != AVERROR(EAGAIN)) { DIAG_DEBUG_EVERY(605832, 10.0, "The AVS+ decoder rejected a packet (error %d), so that picture is skipped.", r); p_->err = "the AVS+ decoder rejected the data"; return false; }
    if (pts != INT64_MIN) p_->pending.insert({pts, key});
    if (p_->pending.size() > 64) p_->pending.erase(p_->pending.begin());
    return true;
}

bool AvsPlusDecoder::receive(AvsPicture& out) {
    if (!p_->ctx) return false;
    const Lib& L = *p_->L;
    L.frame_unref(p_->frame);
    if (L.receive_frame(p_->ctx, p_->frame) < 0) return false;
    const AVFrame* f = p_->frame;
    out = AvsPicture();
    out.w = f->width; out.h = f->height; out.format = f->format;
    for (int i = 0; i < 4; i++) { out.data[i] = f->data[i]; out.linesize[i] = f->linesize[i]; }
    if (!p_->pending.empty()) { out.pts = p_->pending.begin()->first; out.key = p_->pending.begin()->second; p_->pending.erase(p_->pending.begin()); }
    pictures++;
    return avsPictureSane(out);
}

// ===================================================================================================================================
// AC-3 / E-AC-3 audio from the same add-on
// ===================================================================================================================================

bool addonDecoderAvailable(const std::string& name) {
    LibState& s = S(name);
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.searched) { doSearch(s); s.searched = true; s.lastPoll = nowSec(); }
    else if (!s.info.hasDecoder && nowSec() - s.lastPoll >= 3.0) { doSearch(s); s.lastPoll = nowSec(); }
    return s.info.hasDecoder;
}

bool parseAc3Header(const uint8_t* d, size_t n, Ac3Header& h) {
    static const int rates[4] = {48000, 44100, 32000, 0};
    if (n < 8 || d[0] != 0x0B || d[1] != 0x77) return false;
    const int bsid = d[5] >> 3;
    int fscod, acmod, lfe;
    if (bsid <= 10) {
        fscod = d[4] >> 6;
        acmod = d[6] >> 5;
        int bit = 8 * 6 + 3;                       // after acmod
        auto B = [&](int pos) { return (d[pos >> 3] >> (7 - (pos & 7))) & 1; };
        if ((acmod & 1) && acmod != 1) bit += 2;   // cmixlev
        if (acmod & 4) bit += 2;                   // surmixlev
        if (acmod == 2) bit += 2;                  // dsurmod
        lfe = B(bit);
        h.eac3 = false;
    } else if (bsid >= 11 && bsid <= 16) {
        fscod = d[4] >> 6;
        if (fscod == 3) return false;              // reduced rate: not handled
        acmod = (d[4] >> 1) & 7;
        lfe = d[4] & 1;
        h.eac3 = true;
    } else return false;
    if (fscod == 3) return false;
    h.sampleRate = rates[fscod]; h.acmod = acmod; h.lfe = lfe;
    static const int nch[8] = {2, 1, 2, 3, 3, 4, 4, 5};
    h.channels = nch[acmod] + lfe;
    return true;
}

struct AddonAudioDecoder::Impl {
    const Lib* L = nullptr;
    AVCodecContext* ctx = nullptr;
    AVPacket* pkt = nullptr;
    AVFrame* frame = nullptr;
    std::string err;
    std::string name;
    std::vector<std::pair<int64_t, Ac3Header>> pending;   // one per frame sent, oldest first
    ~Impl() {
        if (!L) return;
        if (ctx) L->free_context(&ctx);
        if (pkt) L->packet_free(&pkt);
        if (frame) L->frame_free(&frame);
    }
};

AddonAudioDecoder::AddonAudioDecoder() : p_(new Impl) {}
AddonAudioDecoder::~AddonAudioDecoder() = default;
bool AddonAudioDecoder::isOpen() const { return p_->ctx != nullptr; }
std::string AddonAudioDecoder::error() const { return p_->err; }

bool AddonAudioDecoder::open(const std::string& decoderName) {
    if (p_->ctx) return true;
    const Lib* L = nullptr;
    {
        LibState& s = S(decoderName);
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.searched) { doSearch(s); s.searched = true; }
        if (!s.lib) { p_->err = s.info.message.empty() ? "add-on not found" : s.info.message; return false; }
        L = s.lib.get();
    }
    p_->L = L;
    const AVCodec* c = L->find_decoder_by_name(decoderName.c_str());
    if (!c) { p_->err = "the add-on has no \"" + decoderName + "\" decoder"; return false; }
    p_->ctx = L->alloc_context3(c);
    if (!p_->ctx) { p_->err = "out of memory"; return false; }
    if (L->open2(p_->ctx, c, nullptr) < 0) { L->free_context(&p_->ctx); p_->err = "the decoder would not open"; return false; }
    p_->pkt = L->packet_alloc();
    p_->frame = L->frame_alloc();
    if (!p_->pkt || !p_->frame) { p_->err = "out of memory"; return false; }
    p_->name = decoderName;
    return true;
}

void AddonAudioDecoder::flush() {
    if (!p_->ctx) return;
    p_->L->flush_buffers(p_->ctx);
    p_->pending.clear();
}

bool AddonAudioDecoder::send(const uint8_t* data, size_t size, int64_t pts) {
    if (!p_->ctx || !data || size < 8 || size > (1u << 16)) return false;
    Ac3Header h;
    if (!parseAc3Header(data, size, h)) return false;
    const Lib& L = *p_->L;
    L.packet_unref(p_->pkt);
    if (L.new_packet(p_->pkt, (int)size) < 0) return false;
    memcpy(p_->pkt->data, data, size);
    p_->pkt->pts = pts == INT64_MIN ? AV_NOPTS_VALUE : pts;
    p_->pkt->dts = AV_NOPTS_VALUE;
    const int r = L.send_packet(p_->ctx, p_->pkt);
    L.packet_unref(p_->pkt);
    if (r < 0 && r != AVERROR(EAGAIN)) { p_->err = "the decoder rejected the data"; return false; }
    p_->pending.push_back({pts, h});
    if (p_->pending.size() > 64) p_->pending.erase(p_->pending.begin());
    return true;
}

namespace {
// sample i of channel ch of a decoded frame as a float in -1..1; false when the format is not one handled
bool frameSample(const AVFrame* f, int nch, int ch, int i, float& v) {
    switch (f->format) {   // AVSampleFormat numbers are stable
        case 1: v = ((const int16_t*)f->data[0])[(size_t)i * nch + ch] / 32768.0f; return true;               // S16
        case 2: v = ((const int32_t*)f->data[0])[(size_t)i * nch + ch] / 2147483648.0f; return true;          // S32
        case 3: v = ((const float*)f->data[0])[(size_t)i * nch + ch]; return true;                           // FLT
        case 6: v = ((const int16_t*)f->data[ch])[i] / 32768.0f; return true;                                 // S16P
        case 7: v = ((const int32_t*)f->data[ch])[i] / 2147483648.0f; return true;                            // S32P
        case 8: v = ((const float*)f->data[ch])[i]; return true;                                              // FLTP
        default: return false;
    }
}
}

bool AddonAudioDecoder::receive(AddonPcm& out) {
    if (!p_->ctx) return false;
    const Lib& L = *p_->L;
    L.frame_unref(p_->frame);
    if (L.receive_frame(p_->ctx, p_->frame) < 0) return false;
    const AVFrame* f = p_->frame;
    Ac3Header h;
    int64_t pts = INT64_MIN;
    if (!p_->pending.empty()) { pts = p_->pending.front().first; h = p_->pending.front().second; p_->pending.erase(p_->pending.begin()); }
    const int n = f->nb_samples, nch = h.channels;
    if (n <= 0 || nch <= 0 || h.sampleRate == 0 || !f->data[0]) return false;
    // FFmpeg's channel order is the native one: FL FR FC LFE BL BR (BC for the single surround). Positions of what the stream has:
    int fl = 0, fr = 1, fc = -1, sl = -1, sr = -1, sc = -1, k = 2;
    if (h.acmod == 1) { fl = 0; fr = -1; fc = 0; }
    else {
        if ((h.acmod & 1) && h.acmod != 1) fc = k++;           // 3, 5, 7: a centre
        if (h.lfe) k++;
        if (h.acmod == 4 || h.acmod == 5) sc = k++;            // one surround channel
        else if (h.acmod >= 6) { sl = k++; sr = k++; }
    }
    out.sampleRate = h.sampleRate; out.channels = 2; out.pts = pts;
    out.samples.assign((size_t)n * 2, 0);
    for (int i = 0; i < n; i++) {
        float l = 0, r = 0, v = 0;
        auto get = [&](int ch) { return ch >= 0 && ch < nch && frameSample(f, nch, ch, i, v) ? v : 0.0f; };
        if (fr < 0) { l = r = get(fc); }
        else {
            l = get(fl); r = get(fr);
            const float c = get(fc) * 0.707f;
            l += c; r += c;
            l += get(sl) * 0.707f + get(sc) * 0.5f; r += get(sr) * 0.707f + get(sc) * 0.5f;
        }
        l *= 0.7f; r *= 0.7f;   // headroom for the sum
        auto s16 = [](float x) { return (int16_t)std::max(-32768.0f, std::min(32767.0f, x * 32768.0f)); };
        out.samples[(size_t)i * 2] = s16(l); out.samples[(size_t)i * 2 + 1] = s16(r);
    }
    return true;
}

} // namespace dect2
