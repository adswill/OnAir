// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/codec/codec_import.h"
#include "dect2/codec/optional_libs.h"
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace dect2::codec {

namespace {

std::string lowerOf(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }

std::vector<std::string> splitComma(const std::string& s) {
    std::vector<std::string> v;
    std::string cur;
    for (char c : s) {
        if (c == ',') { if (!cur.empty()) v.push_back(cur); cur.clear(); }
        else if (c != ' ') cur += c;
    }
    if (!cur.empty()) v.push_back(cur);
    return v;
}

// ends in .so or .so.<digits>[.<digits>...]: what a shared library on Android is called
bool soSuffix(const std::string& lower) {
    const size_t p = lower.rfind(".so");
    if (p == std::string::npos || p == 0) return false;
    size_t i = p + 3;
    if (i == lower.size()) return true;
    while (i < lower.size()) {
        if (lower[i] != '.') return false;
        ++i;
        const size_t s = i;
        while (i < lower.size() && std::isdigit((unsigned char)lower[i])) ++i;
        if (i == s) return false;
    }
    return true;
}

unsigned rd16(const unsigned char* p) { return p[0] | (p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
uint64_t rd64(const unsigned char* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

// a NUL-terminated string at `off` inside [0, size); false when it runs off the end
bool cstrAt(const unsigned char* d, size_t size, uint64_t off, std::string& out) {
    if (off >= size) return false;
    size_t e = (size_t)off;
    while (e < size && d[e]) ++e;
    if (e >= size) return false;
    out.assign(reinterpret_cast<const char*>(d + off), e - (size_t)off);
    return true;
}

struct Extra { const char* pattern; const char* id; };
// FFmpeg's other halves: the add-on needs libavutil next to libavcodec, and some builds libswresample too
const Extra kExtra[] = {{"libavutil.so*", "ffmpeg"}, {"libswresample.so*", "ffmpeg"}};

} // namespace

ElfInfo elfCheck(const unsigned char* d, size_t n) {
    ElfInfo r;
    if (!d || n < 20 || d[0] != 0x7F || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') {
        r.problem = "this is not an Android library (it is not an ELF file)";
        return r;
    }
    const int cls = d[4], data = d[5];
    const unsigned type = data == 1 ? rd16(d + 16) : 0, machine = data == 1 ? rd16(d + 18) : 0;
    if (data != 1) { r.problem = "this library is big-endian; Android phones need a little-endian arm64-v8a library"; return r; }
    switch (machine) {
        case 183: r.abi = "arm64-v8a"; break;
        case 62: r.abi = "x86_64"; break;
        case 40: r.abi = "armeabi-v7a"; break;
        case 3: r.abi = "x86"; break;
        case 243: r.abi = "riscv64"; break;
        default: r.abi = "unknown"; break;
    }
    if (r.abi != "arm64-v8a" || cls != 2) {
        r.problem = "this library is built for " + r.abi + "; OnAir SDR on Android needs arm64-v8a (build it with the NDK for arm64-v8a)";
        return r;
    }
    if (type != 3) { r.problem = "this is not a shared library (.so) but an executable or object file"; return r; }
    r.ok = true;
    return r;
}

ElfDeps elfDeps(const unsigned char* d, size_t n) {
    ElfDeps r;
    if (!d || n < 64 || d[0] != 0x7F || d[1] != 'E' || d[2] != 'L' || d[3] != 'F' || d[4] != 2 || d[5] != 1) return r;
    const uint64_t phoff = rd64(d + 32);
    const unsigned phentsize = rd16(d + 54), phnum = rd16(d + 56);
    if (phentsize < 56 || phnum == 0 || phoff > n || (uint64_t)phentsize * phnum > n - phoff) return r;
    struct Load { uint64_t vaddr, off, filesz; };
    std::vector<Load> loads;
    uint64_t dynOff = 0, dynSize = 0;
    bool haveDyn = false;
    for (unsigned i = 0; i < phnum; ++i) {
        const unsigned char* ph = d + phoff + (uint64_t)i * phentsize;
        const uint32_t type = rd32(ph);
        const uint64_t off = rd64(ph + 8), vaddr = rd64(ph + 16), filesz = rd64(ph + 32);
        if (type == 3) { if (!cstrAt(d, n, off, r.interp)) r.interp.clear(); }                         // PT_INTERP
        else if (type == 1) loads.push_back({vaddr, off, filesz});                                      // PT_LOAD
        else if (type == 2) { dynOff = off; dynSize = filesz; haveDyn = true; }                         // PT_DYNAMIC
    }
    r.ok = true;
    if (!haveDyn || dynOff > n || dynSize > n - dynOff) return r;
    auto toOff = [&](uint64_t va, uint64_t& out) {
        for (const Load& l : loads) if (va >= l.vaddr && va - l.vaddr < l.filesz) { out = l.off + (va - l.vaddr); return true; }
        return false;
    };
    uint64_t strtab = 0;
    bool haveStr = false;
    std::vector<uint64_t> needed;
    for (uint64_t o = 0; o + 16 <= dynSize; o += 16) {
        const uint64_t tag = rd64(d + dynOff + o), val = rd64(d + dynOff + o + 8);
        if (tag == 0) break;                                   // DT_NULL
        if (tag == 1) needed.push_back(val);                   // DT_NEEDED
        else if (tag == 5) haveStr = toOff(val, strtab);       // DT_STRTAB
    }
    if (!haveStr) return r;
    for (uint64_t v : needed) { std::string s; if (cstrAt(d, n, strtab + v, s)) r.needed.push_back(s); }
    return r;
}

std::string desktopLinuxProblem(const ElfDeps& d, const std::string& codecName) {
    bool glibc = lowerOf(d.interp).find("ld-linux") != std::string::npos || lowerOf(d.interp).find("ld-musl") != std::string::npos;
    for (const std::string& raw : d.needed) {
        const std::string n = lowerOf(raw);
        if (n == "libc.so.6" || n == "libm.so.6" || n == "libpthread.so.0" || n == "libdl.so.2" || n == "librt.so.1" || n == "libgcc_s.so.1" ||
            n == "libstdc++.so.6" || n.rfind("ld-linux", 0) == 0 || n.rfind("libc.musl", 0) == 0) glibc = true;
    }
    if (!glibc) return {};
    return "This file is built for desktop Linux, not Android. Use the Android build of " + codecName + ".";
}

FileCheck checkCodecFile(const std::string& fileName, const std::string& path, bool tryLoad) {
    FileCheck r;
    const ImportCheck nm = checkCodecName(fileName);
    if (!nm.ok) { r.problem = nm.problem; return r; }
    std::string bytes;
    {
        std::ifstream f(path, std::ios::binary);
        if (!f) { r.problem = "the file could not be opened"; return r; }
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    const unsigned char* b = reinterpret_cast<const unsigned char*>(bytes.data());
    const ElfInfo e = elfCheck(b, bytes.size());
    r.abi = e.abi;
    if (!e.ok) { r.problem = e.problem; return r; }
    if (const std::string g = desktopLinuxProblem(elfDeps(b, bytes.size()), fileName); !g.empty()) { r.problem = g; return r; }
#if defined(__EMSCRIPTEN__)
    if (tryLoad) { r.problem = "codec plug-ins are not available in the browser yet"; return r; }
#elif !defined(_WIN32)
    if (tryLoad) {
        const size_t sl = path.find_last_of('/');
        const std::string dir = sl == std::string::npos ? std::string() : path.substr(0, sl + 1);
        for (const std::string& sib : codecSiblingLibs(fileName)) {   // the FFmpeg libraries it needs, from the same folder first: Android's loader does not look there (#743)
            const std::string sp = dir + sib;
            if (std::ifstream(sp).good()) dlopen(sp.c_str(), RTLD_NOW | RTLD_LOCAL);
        }
        dlerror();
        void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            const char* err = dlerror();
            r.problem = std::string("Android refused to load this file: ") + (err && *err ? err : "unknown error");
            return r;
        }
        dlclose(h);
    }
#else
    (void)tryLoad;
#endif
    r.ok = true;
    r.id = nm.id; r.name = nm.name; r.usedFor = nm.usedFor;
    return r;
}

int codecLoadRank(const std::string& fileName) {
    const std::string n = lowerOf(fileName);
    if (n.find("avutil") != std::string::npos) return 0;      // everything else depends on it
    if (n.find("swresample") != std::string::npos) return 1;  // depends on libavutil only
    return 2;                                                 // libavcodec and the rest
}

std::vector<std::string> codecSiblingLibs(const std::string& fileName) {
    const std::string n = lowerOf(fileName);
    if (n.find("swresample") != std::string::npos) return {"libavutil.so"};
    if (n.find("avcodec") != std::string::npos) return {"libavutil.so", "libswresample.so"};
    return {};
}

ImportCheck checkCodecName(const std::string& fileName) {
    ImportCheck r;
    r.file = fileName;
    if (fileName.empty() || fileName.size() > 120) { r.problem = "the file name is empty or too long"; return r; }
    for (char c : fileName) {
        if (c == '/' || c == '\\' || c == 0 || (unsigned char)c < 32) { r.problem = "the file name must be a plain name, without a folder"; return r; }
    }
    if (fileName == "." || fileName == ".." || fileName[0] == '.') { r.problem = "the file name must be a plain name, without a folder"; return r; }
    const std::string low = lowerOf(fileName);
    if (!soSuffix(low)) { r.problem = "only .so libraries can be imported on Android"; return r; }

    for (const OptionalLib& o : optionalCodecDefs()) {
        for (const std::string& p : splitComma(o.files)) {
            if (optionalNameMatches(p, fileName)) { r.id = o.id; r.name = o.name; r.usedFor = o.usedFor; break; }
        }
        if (!r.id.empty()) break;
    }
    if (r.id.empty()) {
        for (const Extra& x : kExtra) {
            if (!optionalNameMatches(x.pattern, fileName)) continue;
            for (const OptionalLib& o : optionalCodecDefs()) if (o.id == x.id) { r.id = o.id; r.name = o.name; r.usedFor = o.usedFor; }
            break;
        }
    }
    if (r.id.empty()) {
        r.problem = "OnAir SDR does not use a library with this name; see Settings > Codecs for the names it accepts";
        return r;
    }
    r.ok = true;
    return r;
}

ImportCheck checkCodecImport(const std::string& fileName, const unsigned char* head, size_t size) {
    ImportCheck r = checkCodecName(fileName);
    if (!r.ok) return r;
    r.ok = false;
    const ElfInfo e = elfCheck(head, size);
    r.abi = e.abi;
    if (!e.ok) { r.problem = e.problem; r.id.clear(); r.name.clear(); r.usedFor.clear(); return r; }
    r.ok = true;
    return r;
}

std::vector<ImportableCodec> importableCodecs() {
    std::vector<ImportableCodec> v;
    for (const OptionalLib& o : optionalCodecDefs()) {
        ImportableCodec c;
        c.id = o.id; c.name = o.name; c.usedFor = o.usedFor; c.files = o.files; c.source = o.source;
        if (c.id == "ffmpeg") c.files += ", libavutil.so*, libswresample.so*";
        v.push_back(std::move(c));
    }
    return v;
}

} // namespace dect2::codec
