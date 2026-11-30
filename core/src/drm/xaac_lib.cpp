// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Run-time loader for the optional libxaac USAC decoder (see xaac_lib.h). Not shipped, not linked.
#include "dect2/drm/xaac_lib.h"
#include "../source/native_common.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace dect2 { namespace drm {

namespace {
// libxaac's command interface (ixheaacd_apicmd_standards.h, ixheaacd_aac_config.h) and status bits
constexpr int32_t kGetApiSize = 0x0002, kInit = 0x0003, kSetConfig = 0x0004, kGetConfig = 0x0005;
constexpr int32_t kGetMemtabsSize = 0x0006, kSetMemtabsPtr = 0x0007, kGetNMemtabs = 0x0008, kExecute = 0x0009;
constexpr int32_t kSetInputBytes = 0x000C, kGetOutputBytes = 0x000D;
constexpr int32_t kGetMemSize = 0x0011, kGetMemAlign = 0x0012, kGetMemType = 0x0013, kSetMemPtr = 0x0016;
constexpr int32_t kInitPreConfig = 0x0100, kInitPostConfig = 0x0200, kInitProcess = 0x0300, kInitDoneQuery = 0x0400;
constexpr int32_t kDoExecute = 0x0100;
constexpr int32_t kParamSampFreq = 0x0001, kParamNumChannels = 0x0002, kParamMp4Flag = 0x000C;
constexpr uint32_t kMemInput = 0x02, kMemOutput = 0x03;
constexpr int32_t kNoError = 0;
constexpr uint32_t kFatal = 0x80000000u;

bool fatal(int32_t r) { return (static_cast<uint32_t>(r) & kFatal) != 0; }
uint8_t* alignUp(uint8_t* p, uint32_t al) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(p), r = a % al;
    return r ? p + (al - r) : p;
}

std::mutex gRepMu;
XaacLib::Report gRep;
std::atomic<uint64_t> gGen{1};
bool fileThere(const std::string& p) { try { std::error_code ec; return std::filesystem::is_regular_file(std::filesystem::path(p), ec); } catch (const std::exception&) { return false; } }
} // namespace

XaacLib XaacLib::fromResolver(const std::function<void*(const char*)>& sym) {
    XaacLib l;
    l.api = reinterpret_cast<ApiFn>(sym("ixheaacd_dec_api"));
    return l;
}

const char* XaacLib::libraryHint() { return "libxaacdec (libxaacdec.so, libxaacdec.dylib or xaacdec.dll)"; }

std::vector<std::string> XaacLib::codecFolderCandidates() {
    std::vector<std::string> v;
    for (const std::string& dir : native::codecFolders())
        for (const char* n : {"libxaacdec.so", "libxaacdec.dylib", "xaacdec.dll"}) v.push_back(dir + n);
    return v;
}

XaacLib XaacLib::load(const std::string& path) {
    std::vector<std::string> names;
    if (!path.empty()) names.push_back(path);
    if (const char* e = std::getenv("DECT2_XAAC_LIB")) if (*e) names.push_back(e);
    for (const std::string& n : codecFolderCandidates()) names.push_back(n);   // a copy in a codecs folder wins over the system's
    for (const char* n : {"libxaacdec.so", "libxaacdec.dylib", "xaacdec.dll"}) names.push_back(n);
    void* h = nullptr;
    Report rep;
    std::string used;
    for (const std::string& n : names) {
        const bool full = n.find('/') != std::string::npos || n.find('\\') != std::string::npos;
        if (full && !fileThere(n)) continue;
#ifdef _WIN32
        h = reinterpret_cast<void*>(LoadLibraryA(n.c_str()));
#else
        h = dlopen(n.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (h) { used = n; break; }
        if (full) rep.failed.push_back(n + ": cannot be loaded");
    }
    XaacLib l;
    if (h) {   // the library handle stays open for the life of the program
#ifdef _WIN32
        l = fromResolver([h](const char* s) { return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(h), s)); });
#else
        l = fromResolver([h](const char* s) { return dlsym(h, s); });
#endif
    }
    if (h && !l.ok()) rep.failed.push_back(used + ": loaded, but it has no ixheaacd_dec_api (not libxaac, or a build without the decoder)");
    rep.loaded = l.ok();
    if (rep.loaded) rep.path = used;
    { std::lock_guard<std::mutex> lk(gRepMu); gRep = rep; }
    return l;
}

XaacLib::Report XaacLib::lastReport() { std::lock_guard<std::mutex> lk(gRepMu); return gRep; }

namespace {
std::mutex gSharedMu;
XaacLib gShared;
uint64_t gSharedGen = 0;
}
XaacLib XaacLib::shared() {
    std::lock_guard<std::mutex> lk(gSharedMu);
    const uint64_t g = gGen.load();
    if (gSharedGen != g) { gShared = load(); gSharedGen = g; }
    return gShared;
}
void XaacLib::rescan() { gGen++; }
void XaacLib::setSharedForTest(const XaacLib& l) { std::lock_guard<std::mutex> lk(gSharedMu); gShared = l; gSharedGen = gGen.load(); }
uint64_t XaacLib::generation() { return gGen.load(); }

// Order of the calls (as the libxaac test app makes them): API size, object, PRE_CONFIG, MP4 flag, memory tables, POST_CONFIG,
// memory blocks, the AudioSpecificConfig as the first input with INIT PROCESS until INIT_DONE, then the rate and channels.
bool XaacSession::open(const std::vector<uint8_t>& asc) {
    close();
    err_ = 0; step_ = "";
    if (!lib_.ok() || asc.empty()) { step_ = "open"; err_ = -1; return false; }
    const XaacLib::ApiFn api = lib_.api;
    uint32_t size = 0;
    if (const int32_t r = api(nullptr, kGetApiSize, 0, &size); r != kNoError || size == 0) { step_ = "GET_API_SIZE"; err_ = r; return false; }
    obj_.assign((size + 7) / 8 + 1, 0);
    h_ = obj_.data();
    // one libxaac call; false (step_, err_ set) on a fatal status, or on any non-zero status when `strict`
    auto call = [&](const char* st, int32_t cmd, int32_t idx, void* v, bool strict) {
        const int32_t r = api(h_, cmd, idx, v);
        if (fatal(r) || (strict && r != kNoError)) { step_ = st; err_ = r; return false; }
        return true;
    };
    const bool ok = [&]() {
        uint32_t one = 1, memSize = 0, nMem = 0;
        if (!call("INIT_PRE_CONFIG", kInit, kInitPreConfig, nullptr, true)) return false;
        if (!call("SET_CONFIG_MP4FLAG", kSetConfig, kParamMp4Flag, &one, true)) return false;
        if (!call("GET_MEMTABS_SIZE", kGetMemtabsSize, 0, &memSize, true)) return false;
        memtab_.assign(memSize + 8, 0);
        if (!call("SET_MEMTABS_PTR", kSetMemtabsPtr, 0, alignUp(memtab_.data(), 4), true)) return false;
        if (!call("INIT_POST_CONFIG", kInit, kInitPostConfig, nullptr, true)) return false;
        if (!call("GET_N_MEMTABS", kGetNMemtabs, 0, &nMem, true)) return false;
        for (uint32_t i = 0; i < nMem; i++) {
            uint32_t sz = 0, al = 1, ty = 0;
            if (!call("GET_MEM_INFO_SIZE", kGetMemSize, static_cast<int32_t>(i), &sz, true)) return false;
            if (!call("GET_MEM_INFO_ALIGNMENT", kGetMemAlign, static_cast<int32_t>(i), &al, true)) return false;
            if (!call("GET_MEM_INFO_TYPE", kGetMemType, static_cast<int32_t>(i), &ty, true)) return false;
            if (al == 0) al = 1;
            blocks_.emplace_back(sz + al, 0);   // inner vectors move without moving their storage, so in_/out_ stay valid
            uint8_t* p = alignUp(blocks_.back().data(), al);
            if (!call("SET_MEM_PTR", kSetMemPtr, static_cast<int32_t>(i), p, true)) return false;
            if (ty == kMemInput) { in_ = p; inSize_ = sz; }
            if (ty == kMemOutput) { out_ = p; outSize_ = sz; }
        }
        if (!in_ || !out_ || asc.size() > inSize_) { step_ = "MEM_BLOCKS"; err_ = -1; return false; }
        std::memcpy(in_, asc.data(), asc.size());
        uint32_t n = static_cast<uint32_t>(asc.size());
        if (!call("SET_INPUT_BYTES", kSetInputBytes, 0, &n, false)) return false;
        uint32_t done = 0;
        for (int it = 0; it < 8 && !done; it++) {
            if (!call("INIT_PROCESS", kInit, kInitProcess, nullptr, false)) return false;
            if (!call("INIT_DONE_QUERY", kInit, kInitDoneQuery, &done, false)) return false;
        }
        if (!done) { step_ = "INIT_DONE"; err_ = -1; return false; }
        int32_t rate = 0, ch = 0;
        if (!call("GET_SAMP_FREQ", kGetConfig, kParamSampFreq, &rate, true)) return false;
        if (!call("GET_NUM_CHANNELS", kGetConfig, kParamNumChannels, &ch, true)) return false;
        if (rate <= 0 || ch <= 0) { step_ = "GET_CONFIG"; err_ = -1; return false; }
        rate_ = rate; ch_ = ch;
        return true;
    }();
    if (!ok) close();
    return ok;
}

// One access unit per call: SET_INPUT_BYTES, DO_EXECUTE, GET_OUTPUT_BYTES. A non-fatal status with output is the concealed-frame case.
bool XaacSession::decode(const std::vector<uint8_t>& au, std::vector<int16_t>& pcm, int& rate, int& channels) {
    pcm.clear();
    err_ = 0; step_ = "";
    if (!h_ || au.empty() || !in_ || au.size() > inSize_) { step_ = "SET_INPUT_BYTES"; err_ = -1; return false; }
    std::memcpy(in_, au.data(), au.size());
    uint32_t n = static_cast<uint32_t>(au.size());
    int32_t r = lib_.api(h_, kSetInputBytes, 0, &n);
    if (fatal(r)) { step_ = "SET_INPUT_BYTES"; err_ = r; return false; }
    r = lib_.api(h_, kExecute, kDoExecute, nullptr);
    if (fatal(r)) { step_ = "DO_EXECUTE"; err_ = r; return false; }
    err_ = r;
    uint32_t outBytes = 0;
    r = lib_.api(h_, kGetOutputBytes, 0, &outBytes);
    if (fatal(r) || outBytes == 0 || outBytes > outSize_ || !out_) { step_ = "GET_OUTPUT_BYTES"; if (err_ == 0) err_ = r; return false; }
    pcm.resize(outBytes / 2);
    std::memcpy(pcm.data(), out_, pcm.size() * sizeof(int16_t));
    rate = rate_; channels = ch_;
    return !pcm.empty();
}

void XaacSession::close() {
    h_ = nullptr;   // h_ points into obj_: clear it first
    obj_.clear(); memtab_.clear(); blocks_.clear();
    in_ = out_ = nullptr; inSize_ = outSize_ = 0;
    rate_ = ch_ = 0;
}

}} // namespace dect2::drm
