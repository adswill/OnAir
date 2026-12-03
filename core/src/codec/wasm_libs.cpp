// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Browser build: the optional sound libraries (FAAD2, the HDC FAAD2, fdk-aac, codec2, the DRA+ add-on, LAME) as WebAssembly modules the user
// imported (Settings > Codecs, wasm_module.h).
//
// The decoders find these libraries with dlopen / dlsym, as on the desktop. The browser link wraps those two (-Wl,--wrap=dlopen,...,
// CMakeLists.txt): a name that is one of these libraries opens its module from the codecs folder (libfaad.wasm, libfdk-aac.wasm ...),
// and each function asked for is a stand-in with the same signature that runs the call on the module's thread, copying the buffers
// between OnAir's memory and the module's. A pointer the library returns (a handle) is its address in the module's memory: OnAir only
// passes it back. librtlsdr is linked in instead: its functions are answered directly. Every other dlopen goes to the C library as
// before (it finds nothing in the browser).
#ifdef __EMSCRIPTEN__

#include "dect2/codec/wasm_module.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

extern "C" void* __real_dlopen(const char* path, int flags);
extern "C" void* __real_dlsym(void* h, const char* name);
extern "C" int __real_dlclose(void* h);

namespace {

using dect2::codec::wasm::Module;

enum Kind { Faad, FaadHdc, Fdk, Codec2, Dra, Lame, kKinds };

struct Slot {
    const char* stem;     // the file in the codecs folder: <stem>.wasm
    std::mutex mu;
    bool tried = false;
    std::shared_ptr<Module> m;
};
Slot gSlot[kKinds] = {{"libfaad"}, {"libfaad_hdc"}, {"libfdk-aac"}, {"libcodec2"}, {"libonair_dra"}, {"libmp3lame"}};

std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }

// Which library a file name asks for (any folder, any extension or version number)
Kind kindOf(const char* path) {
    if (!path) return kKinds;
    std::string b = lower(std::filesystem::path(path).filename().string());
    const auto has = [&](const char* p) { return b.rfind(p, 0) == 0; };
    if (has("libfaad_hdc") || has("libfaad2-hdc") || has("faad_hdc") || has("faad2-hdc")) return FaadHdc;
    if (has("libfaad") || has("faad")) return Faad;
    if (has("libfdk-aac") || has("fdk-aac")) return Fdk;
    if (has("libcodec2") || has("codec2")) return Codec2;
    if (has("libonair_dra") || has("onair_dra")) return Dra;
    if (has("libmp3lame") || has("mp3lame") || has("lame_enc")) return Lame;
    return kKinds;
}

// The module of a library: <stem>.wasm in the codecs folder, or any .wasm there whose name says the same library (libfaad.so.2.wasm)
std::shared_ptr<Module> moduleOf(Kind k) {
    Slot& s = gSlot[k];
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.m && !s.m->broken()) return s.m;
    const std::filesystem::path dir = "/onair/codecs";
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) if (e.path().extension() == ".wasm") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        const std::string n = f.filename().string();
        if (kindOf(n.substr(0, n.size() - 5).c_str()) != k) continue;
        std::string err;
        if ((s.m = dect2::codec::wasm::load(f.string(), err))) return s.m;
        fprintf(stderr, "codec module %s: %s\n", n.c_str(), err.c_str());
    }
    return nullptr;
}

std::shared_ptr<Module> M(Kind k) { std::lock_guard<std::mutex> lk(gSlot[k].mu); return gSlot[k].m; }
uint32_t P(const void* p) { return (uint32_t)(uintptr_t)p; }       // a handle from the module, back to its address
void* H(double a) { return (void*)(uintptr_t)(uint32_t)a; }          // an address in the module, as a handle

// Buffers kept per handle (the output a library returns a pointer to, a frame info) for the life of that handle
struct Per {
    std::vector<uint8_t> out;
    uint32_t in = 0, inCap = 0, aux = 0;
    int outFmtBytes = 2;
    int channels = 1;
    uint8_t conf[16] = {0};
};
std::mutex gPerMu;
std::map<std::pair<int, uint32_t>, Per> gPer;
Per& per(Kind k, uint32_t h) { std::lock_guard<std::mutex> lk(gPerMu); return gPer[{k, h}]; }
void dropPer(Kind k, uint32_t h) { std::lock_guard<std::mutex> lk(gPerMu); gPer.erase({k, h}); }

// The module's input buffer of a handle, grown when needed, with the bytes written in
uint32_t putIn(Module& m, Per& p, const void* data, size_t n) {
    if (n + 16 > p.inCap) { m.release(p.in); p.inCap = (uint32_t)(n + 4096); p.in = m.alloc(p.inCap); }
    if (p.in) m.write(p.in, data, n);
    return p.in;
}

// ---- FAAD2 (and the HDC-patched FAAD2: the same calls plus NeAACDecInitHDC). Layouts on wasm32 (unsigned long = 4 bytes):
// NeAACDecConfiguration 12 bytes (outputFormat at 8), NeAACDecFrameInfo 88 bytes (samples at 4).
constexpr size_t kFaadConf = 12, kFaadInfo = 88;
int faadFmtBytes(int f) { return f == 1 ? 2 : f == 5 ? 8 : 4; }   // 16-bit, double, else 24/32-bit and float in 4 bytes

template <Kind K> void* faadOpen() {
    double h = 0;
    if (auto m = M(K)) m->run([&](Module& w) { h = w.fn("NeAACDecOpen"); });
    return H(h);
}
template <Kind K> void* faadGetConf(void* h) {
    Per& p = per(K, P(h));
    if (auto m = M(K)) m->run([&](Module& w) { const uint32_t c = (uint32_t)w.fn("NeAACDecGetCurrentConfiguration", P(h)); w.read(c, p.conf, kFaadConf); });
    return p.conf;
}
template <Kind K> unsigned char faadSetConf(void* h, void* conf) {
    Per& p = per(K, P(h));
    double r = 0;
    if (auto m = M(K)) m->run([&](Module& w) {
        const uint32_t c = (uint32_t)w.fn("NeAACDecGetCurrentConfiguration", P(h));
        w.write(c, conf, kFaadConf);
        r = w.fn("NeAACDecSetConfiguration", P(h), c);
    });
    p.outFmtBytes = faadFmtBytes(static_cast<const uint8_t*>(conf)[8]);
    return (unsigned char)r;
}
template <Kind K> char faadInit2(void* h, unsigned char* asc, unsigned long len, unsigned long* rate, unsigned char* ch) {
    double r = -1;
    if (auto m = M(K)) m->run([&](Module& w) {
        const uint32_t a = w.alloc(len + 16), o = w.alloc(16);
        if (!a || !o) return;
        w.write(a, asc, len);
        r = w.fn("NeAACDecInit2", P(h), a, (double)len, o, o + 4);
        uint32_t rv = 0; w.read(o, &rv, 4); *rate = rv; w.read(o + 4, ch, 1);
        w.release(a); w.release(o);
    });
    return (char)r;
}
template <Kind K> void* faadDecode(void* h, void* info, unsigned char* buf, unsigned long size) {
    Per& p = per(K, P(h));
    bool got = false;
    if (auto m = M(K)) m->run([&](Module& w) {
        if (!p.aux) p.aux = w.alloc(512);
        const uint32_t in = putIn(w, p, buf, size);
        if (!p.aux || !in) return;
        const uint32_t out = (uint32_t)w.fn("NeAACDecDecode", P(h), p.aux, in, (double)size);
        w.read(p.aux, info, kFaadInfo);
        uint32_t samples = 0;
        std::memcpy(&samples, static_cast<uint8_t*>(info) + 4, 4);
        if (!out || !samples) return;
        p.out.resize((size_t)samples * p.outFmtBytes);
        w.read(out, p.out.data(), p.out.size());
        got = true;
    });
    return got ? p.out.data() : nullptr;
}
template <Kind K> void faadClose(void* h) {
    if (auto m = M(K)) {
        Per& p = per(K, P(h));
        const uint32_t in = p.in, aux = p.aux;
        m->run([&](Module& w) { w.fn("NeAACDecClose", P(h)); w.release(in); w.release(aux); });
    }
    dropPer(K, P(h));
}
void faadInitHdc(void** hp) {
    double h = 0;
    if (auto m = M(FaadHdc)) m->run([&](Module& w) {
        const uint32_t o = w.alloc(8);
        if (!o) return;
        w.fn("NeAACDecInitHDC", o);
        h = w.get<uint32_t>(o);
        w.release(o);
    });
    *hp = H(h);
}
template <Kind K> const char* faadErrMsg(unsigned char e) {
    static std::mutex mu;
    static std::map<int, std::string> cache;
    std::lock_guard<std::mutex> lk(mu);
    auto it = cache.find(e);
    if (it != cache.end()) return it->second.c_str();
    std::string s;
    if (auto m = M(K)) m->run([&](Module& w) { s = w.str((uint32_t)w.fn("NeAACDecGetErrorMessage", (double)e)); });
    return cache.emplace(e, s).first->second.c_str();
}
template <Kind K> int faadVersion(const char** id, const char** cp) {
    static std::string sid, scp;
    double r = 0;
    if (auto m = M(K)) m->run([&](Module& w) {
        const uint32_t o = w.alloc(8);
        if (!o) return;
        r = w.fn("NeAACDecGetVersion", o, o + 4);
        sid = w.str(w.get<uint32_t>(o)); scp = w.str(w.get<uint32_t>(o + 4));
        w.release(o);
    });
    if (id) *id = sid.c_str();
    if (cp) *cp = scp.c_str();
    return (int)r;
}

// ---- fdk-aac (DRM xHE-AAC): one layer, as OnAir uses it. CStreamInfo is read whole into a copy (its pointers are not followed).
void* fdkOpen(int transport, unsigned layers) {
    double h = 0;
    if (auto m = M(Fdk)) m->run([&](Module& w) { h = w.fn("aacDecoder_Open", (double)transport, (double)layers); });
    return H(h);
}
int fdkConfigRaw(void* h, uint8_t** conf, const unsigned* len) {
    double r = -1;
    if (auto m = M(Fdk)) m->run([&](Module& w) {
        const uint32_t b = w.alloc(len[0] + 16), pp = w.alloc(8), pl = w.alloc(8);
        if (!b || !pp || !pl) return;
        w.write(b, conf[0], len[0]); w.write(pp, &b, 4); w.write(pl, &len[0], 4);
        r = w.fn("aacDecoder_ConfigRaw", P(h), pp, pl);
        w.release(b); w.release(pp); w.release(pl);
    });
    return (int)r;
}
int fdkFill(void* h, uint8_t** buf, const unsigned* size, unsigned* valid) {
    Per& p = per(Fdk, P(h));
    double r = -1;
    if (auto m = M(Fdk)) m->run([&](Module& w) {
        if (!p.aux) p.aux = w.alloc(16);
        const uint32_t in = putIn(w, p, buf[0], size[0]);
        if (!p.aux || !in) return;
        const uint32_t pp = p.aux, ps = p.aux + 4, pv = p.aux + 8;
        w.write(pp, &in, 4);   // the buffer's start: the library itself reads from size - valid on w.write(ps, &size[0], 4); w.write(pv, valid, 4);
        r = w.fn("aacDecoder_Fill", P(h), pp, ps, pv);
        w.read(pv, valid, 4);
    });
    return (int)r;
}
int fdkDecode(void* h, int16_t* pcm, int n, unsigned flags) {
    Per& p = per(Fdk, P(h));
    double r = -1;
    if (auto m = M(Fdk)) m->run([&](Module& w) {
        uint32_t o = 0;
        {   // the module's PCM buffer of this handle (kept in conf[0..3]), grown to n samples
            uint32_t cap = 0; std::memcpy(&o, p.conf, 4); std::memcpy(&cap, p.conf + 4, 4);
            if (cap < (uint32_t)n) { w.release(o); o = w.alloc((size_t)n * 2); cap = (uint32_t)n; std::memcpy(p.conf, &o, 4); std::memcpy(p.conf + 4, &cap, 4); }
        }
        if (!o) return;
        r = w.fn("aacDecoder_DecodeFrame", P(h), o, (double)n, (double)flags);
        if (r == 0) w.read(o, pcm, (size_t)n * 2);
    });
    return (int)r;
}
const int* fdkInfo(void* h) {
    Per& p = per(Fdk, P(h));
    p.out.assign(256, 0);
    if (auto m = M(Fdk)) m->run([&](Module& w) { const uint32_t si = (uint32_t)w.fn("aacDecoder_GetStreamInfo", P(h)); if (si) w.read(si, p.out.data(), p.out.size()); });
    return reinterpret_cast<const int*>(p.out.data());
}
void fdkClose(void* h) {
    if (auto m = M(Fdk)) {
        Per& p = per(Fdk, P(h));
        uint32_t o = 0; std::memcpy(&o, p.conf, 4);
        const uint32_t in = p.in, aux = p.aux;
        m->run([&](Module& w) { w.fn("aacDecoder_Close", P(h)); w.release(in); w.release(aux); w.release(o); });
    }
    dropPer(Fdk, P(h));
}

// ---- codec2 (M17, FreeDV voice): the frame sizes come from the library
void* c2Create(int mode) {
    double h = 0;
    if (auto m = M(Codec2)) m->run([&](Module& w) { h = w.fn("codec2_create", (double)mode); });
    return H(h);
}
void c2Destroy(void* h) {
    if (auto m = M(Codec2)) { Per& p = per(Codec2, P(h)); const uint32_t in = p.in, aux = p.aux; m->run([&](Module& w) { w.fn("codec2_destroy", P(h)); w.release(in); w.release(aux); }); }
    dropPer(Codec2, P(h));
}
int c2Spf(void* h) { double r = 0; if (auto m = M(Codec2)) m->run([&](Module& w) { r = w.fn("codec2_samples_per_frame", P(h)); }); return (int)r; }
int c2Bpf(void* h) { double r = 0; if (auto m = M(Codec2)) m->run([&](Module& w) { r = w.fn("codec2_bytes_per_frame", P(h)); }); return (int)r; }
int c2Bits(void* h) { double r = 0; if (auto m = M(Codec2)) m->run([&](Module& w) { r = w.fn("codec2_bits_per_frame", P(h)); }); return (int)r; }
void c2Decode(void* h, short* speech, const unsigned char* bits) {
    Per& p = per(Codec2, P(h));
    if (auto m = M(Codec2)) m->run([&](Module& w) {
        const int spf = (int)w.fn("codec2_samples_per_frame", P(h)), bpf = (int)w.fn("codec2_bytes_per_frame", P(h));
        if (!p.aux) p.aux = w.alloc(4096);
        const uint32_t in = putIn(w, p, bits, (size_t)bpf);
        if (!p.aux || !in || spf * 2 > 4096) return;
        w.fn("codec2_decode", P(h), p.aux, in);
        w.read(p.aux, speech, (size_t)spf * 2);
    });
}
void c2Encode(void* h, unsigned char* bits, short* speech) {
    Per& p = per(Codec2, P(h));
    if (auto m = M(Codec2)) m->run([&](Module& w) {
        const int spf = (int)w.fn("codec2_samples_per_frame", P(h)), bpf = (int)w.fn("codec2_bytes_per_frame", P(h));
        if (!p.aux) p.aux = w.alloc(4096);
        const uint32_t in = putIn(w, p, speech, (size_t)spf * 2);
        if (!p.aux || !in || bpf > 4096) return;
        w.fn("codec2_encode", P(h), p.aux, in);
        w.read(p.aux, bits, (size_t)bpf);
    });
}

// ---- the DRA+ add-on (CDR sound)
void* draCreate() { double h = 0; if (auto m = M(Dra)) m->run([&](Module& w) { h = w.fn("DRADecCreate"); }); return H(h); }
void draDestroy(void* h) {
    if (auto m = M(Dra)) { Per& p = per(Dra, P(h)); const uint32_t in = p.in, aux = p.aux; m->run([&](Module& w) { w.fn("DRADecDestroy", P(h)); w.release(in); w.release(aux); }); }
    dropPer(Dra, P(h));
}
int draInfo(void* h, void* info) {
    Per& p = per(Dra, P(h));
    double r = -1;
    if (auto m = M(Dra)) m->run([&](Module& w) {
        if (!p.aux) p.aux = w.alloc(64);
        if (!p.aux) return;
        r = w.fn("DRADecGetFrameInfo", P(h), p.aux);
        w.read(p.aux, info, 12);   // nChannels, nSampleRate, nFrameSize
    });
    return (int)r;
}
int draSend(void* h, unsigned char* data, int n) {
    Per& p = per(Dra, P(h));
    double r = -1;
    if (auto m = M(Dra)) m->run([&](Module& w) { const uint32_t in = putIn(w, p, data, (size_t)n); if (in) r = w.fn("DRADecSendData", P(h), in, (double)n); });
    return (int)r;
}
int draRecv(void* h, unsigned char** out, int* n) {
    Per& p = per(Dra, P(h));
    double r = -1;
    *out = nullptr; *n = 0;
    if (auto m = M(Dra)) m->run([&](Module& w) {
        if (!p.aux) p.aux = w.alloc(64);
        if (!p.aux) return;
        r = w.fn("DRADecRecvFrame", P(h), p.aux + 16, p.aux + 20);
        const uint32_t ptr = w.get<uint32_t>(p.aux + 16);
        const int len = w.get<int32_t>(p.aux + 20);
        if (ptr && len > 0 && len < (64 << 20)) { p.out.resize((size_t)len); w.read(ptr, p.out.data(), (size_t)len); *out = p.out.data(); *n = len; }
    });
    return (int)r;
}

// ---- LAME (MP3 recording)
void* lameInit() { double h = 0; if (auto m = M(Lame)) m->run([&](Module& w) { h = w.fn("lame_init"); }); return H(h); }
template <const char* Name> int lameSet(void* g, int v) {
    if (std::strcmp(Name, "lame_set_num_channels") == 0) per(Lame, P(g)).channels = v;
    double r = -1;
    if (auto m = M(Lame)) m->run([&](Module& w) { r = w.fn(Name, P(g), (double)v); });
    return (int)r;
}
int lameInitParams(void* g) { double r = -1; if (auto m = M(Lame)) m->run([&](Module& w) { r = w.fn("lame_init_params", P(g)); }); return (int)r; }
int lameEncode(void* g, const short* l, const short* rr, int n, unsigned char* mp3, int size) {
    double r = -1;
    if (auto m = M(Lame)) m->run([&](Module& w) {
        const uint32_t a = w.alloc((size_t)n * 2 + 16), b = rr ? w.alloc((size_t)n * 2 + 16) : 0, o = w.alloc((size_t)size + 16);
        if (!a || !o || (rr && !b)) return;
        w.write(a, l, (size_t)n * 2);
        if (rr) w.write(b, rr, (size_t)n * 2);
        r = w.fn("lame_encode_buffer", P(g), a, b, (double)n, o, (double)size);
        if (r > 0) w.read(o, mp3, (size_t)r);
        w.release(a); w.release(b); w.release(o);
    });
    return (int)r;
}
int lameEncodeInter(void* g, short* pcm, int n, unsigned char* mp3, int size) {
    const int ch = std::max(1, per(Lame, P(g)).channels);
    double r = -1;
    if (auto m = M(Lame)) m->run([&](Module& w) {
        const uint32_t a = w.alloc((size_t)n * ch * 2 + 16), o = w.alloc((size_t)size + 16);
        if (!a || !o) return;
        w.write(a, pcm, (size_t)n * ch * 2);
        r = w.fn("lame_encode_buffer_interleaved", P(g), a, (double)n, o, (double)size);
        if (r > 0) w.read(o, mp3, (size_t)r);
        w.release(a); w.release(o);
    });
    return (int)r;
}
int lameFlush(void* g, unsigned char* mp3, int size) {
    double r = -1;
    if (auto m = M(Lame)) m->run([&](Module& w) {
        const uint32_t o = w.alloc((size_t)size + 16);
        if (!o) return;
        r = w.fn("lame_encode_flush", P(g), o, (double)size);
        if (r > 0) w.read(o, mp3, (size_t)r);
        w.release(o);
    });
    return (int)r;
}
int lameClose(void* g) { double r = 0; if (auto m = M(Lame)) m->run([&](Module& w) { r = w.fn("lame_close", P(g)); }); dropPer(Lame, P(g)); return (int)r; }
void lameId3Init(void* g) { if (auto m = M(Lame)) m->run([&](Module& w) { if (w.has("id3tag_init")) w.fn("id3tag_init", P(g)); }); }
void lameId3Comment(void* g, const char* c) {
    if (auto m = M(Lame)) m->run([&](Module& w) {
        if (!w.has("id3tag_set_comment")) return;
        const size_t n = std::strlen(c) + 1;
        const uint32_t a = w.alloc(n);
        if (!a) return;
        w.write(a, c, n);
        w.fn("id3tag_set_comment", P(g), a);
        w.release(a);
    });
}
constexpr char kRate[] = "lame_set_in_samplerate", kCh[] = "lame_set_num_channels", kMode[] = "lame_set_mode", kBrate[] = "lame_set_brate",
               kQual[] = "lame_set_quality";

// The stand-ins by library and name. A function the module does not export is not offered (the decoder then sees it missing).
void* standIn(Kind k, const char* name) {
    struct E { const char* n; void* f; };
    static const E faad[] = {{"NeAACDecOpen", (void*)&faadOpen<Faad>}, {"NeAACDecGetCurrentConfiguration", (void*)&faadGetConf<Faad>},
        {"NeAACDecSetConfiguration", (void*)&faadSetConf<Faad>}, {"NeAACDecInit2", (void*)&faadInit2<Faad>}, {"NeAACDecDecode", (void*)&faadDecode<Faad>},
        {"NeAACDecClose", (void*)&faadClose<Faad>}, {"NeAACDecGetErrorMessage", (void*)&faadErrMsg<Faad>}, {"NeAACDecGetVersion", (void*)&faadVersion<Faad>}};
    static const E hdc[] = {{"NeAACDecInitHDC", (void*)&faadInitHdc}, {"NeAACDecDecode", (void*)&faadDecode<FaadHdc>}, {"NeAACDecClose", (void*)&faadClose<FaadHdc>},
        {"NeAACDecGetErrorMessage", (void*)&faadErrMsg<FaadHdc>}, {"NeAACDecGetVersion", (void*)&faadVersion<FaadHdc>}, {"NeAACDecOpen", (void*)&faadOpen<FaadHdc>},
        {"NeAACDecGetCurrentConfiguration", (void*)&faadGetConf<FaadHdc>}, {"NeAACDecSetConfiguration", (void*)&faadSetConf<FaadHdc>}, {"NeAACDecInit2", (void*)&faadInit2<FaadHdc>}};
    static const E fdk[] = {{"aacDecoder_Open", (void*)&fdkOpen}, {"aacDecoder_ConfigRaw", (void*)&fdkConfigRaw}, {"aacDecoder_Fill", (void*)&fdkFill},
        {"aacDecoder_DecodeFrame", (void*)&fdkDecode}, {"aacDecoder_GetStreamInfo", (void*)&fdkInfo}, {"aacDecoder_Close", (void*)&fdkClose}};
    static const E c2[] = {{"codec2_create", (void*)&c2Create}, {"codec2_destroy", (void*)&c2Destroy}, {"codec2_encode", (void*)&c2Encode},
        {"codec2_decode", (void*)&c2Decode}, {"codec2_samples_per_frame", (void*)&c2Spf}, {"codec2_bytes_per_frame", (void*)&c2Bpf},
        {"codec2_bits_per_frame", (void*)&c2Bits}};
    static const E dra[] = {{"DRADecCreate", (void*)&draCreate}, {"DRADecDestroy", (void*)&draDestroy}, {"DRADecGetFrameInfo", (void*)&draInfo},
        {"DRADecSendData", (void*)&draSend}, {"DRADecRecvFrame", (void*)&draRecv}};
    static const E lame[] = {{"lame_init", (void*)&lameInit}, {kRate, (void*)&lameSet<kRate>}, {kCh, (void*)&lameSet<kCh>}, {kMode, (void*)&lameSet<kMode>},
        {kBrate, (void*)&lameSet<kBrate>}, {kQual, (void*)&lameSet<kQual>}, {"lame_init_params", (void*)&lameInitParams},
        {"lame_encode_buffer", (void*)&lameEncode}, {"lame_encode_buffer_interleaved", (void*)&lameEncodeInter}, {"lame_encode_flush", (void*)&lameFlush},
        {"lame_close", (void*)&lameClose}, {"id3tag_init", (void*)&lameId3Init}, {"id3tag_set_comment", (void*)&lameId3Comment}};
    const E* t = nullptr; size_t n = 0;
    switch (k) {
        case Faad: t = faad; n = std::size(faad); break;
        case FaadHdc: t = hdc; n = std::size(hdc); break;
        case Fdk: t = fdk; n = std::size(fdk); break;
        case Codec2: t = c2; n = std::size(c2); break;
        case Dra: t = dra; n = std::size(dra); break;
        case Lame: t = lame; n = std::size(lame); break;
        default: return nullptr;
    }
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(t[i].n, name) != 0) continue;
        auto m = M(k);
        bool has = false;
        if (m) m->run([&](Module& w) { has = w.has(name); });
        return has ? t[i].f : nullptr;
    }
    return nullptr;
}

}  // namespace

// The radio libraries linked into the page (app/web/native_libs_web.cpp): their dlopen answers with a handle per library, their dlsym
// with the function itself
extern "C" void* onair_native_web_symbol(const char* lib, const char* name) __attribute__((weak));
static const char* const kNative[] = {"airspyhf", "airspy", "rtlsdr"};   // (airspyhf before airspy: the longer name first)
static int gNativeHandle[3];
static int nativeOf(const char* path) {
    if (!path || !onair_native_web_symbol) return -1;
    std::string b = lower(std::filesystem::path(path).filename().string());
    if (b.rfind("lib", 0) == 0) b = b.substr(3);
    for (int i = 0; i < 3; i++) if (b.rfind(kNative[i], 0) == 0) return i;
    return -1;
}

extern "C" void* __wrap_dlopen(const char* path, int flags) {
    if (const int n = nativeOf(path); n >= 0) return &gNativeHandle[n];
    const Kind k = kindOf(path);
    if (k == kKinds) return __real_dlopen(path, flags);
    return moduleOf(k) ? &gSlot[k] : nullptr;
}

extern "C" void* __wrap_dlsym(void* h, const char* name) {
    for (int i = 0; i < 3; i++) if (h == &gNativeHandle[i]) return onair_native_web_symbol(kNative[i], name);
    for (int k = 0; k < kKinds; k++) if (h == &gSlot[k]) return standIn((Kind)k, name);
    return __real_dlsym(h, name);
}

extern "C" int __wrap_dlclose(void* h) {
    for (int i = 0; i < 3; i++) if (h == &gNativeHandle[i]) return 0;
    for (int k = 0; k < kKinds; k++) if (h == &gSlot[k]) return 0;   // the module stays loaded (decoders may still hold its functions)
    return __real_dlclose(h);
}

#endif  // __EMSCRIPTEN__
