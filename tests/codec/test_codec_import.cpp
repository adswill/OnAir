// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Android codec import (docs/CODECS.md, "Codecs on Android"): the file-name allowlist and the ELF / ABI check that decide whether a library the
// user picked may be copied into the app's codecs folder.
#include "dect2/codec/codec_import.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace dect2::codec;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

// A minimal ELF header: class 1 (32 bit) or 2 (64 bit), data 1 (little endian) or 2, type, machine
static std::string elf(int cls, int data, int type, int machine, size_t size = 64) {
    std::string h(size, '\0');
    if (size >= 20) {
        h[0] = 0x7F; h[1] = 'E'; h[2] = 'L'; h[3] = 'F'; h[4] = (char)cls; h[5] = (char)data; h[6] = 1;
        h[16] = (char)(type & 255); h[17] = (char)(type >> 8); h[18] = (char)(machine & 255); h[19] = (char)(machine >> 8);
    }
    return h;
}
static ImportCheck chk(const std::string& name, const std::string& bytes) {
    return checkCodecImport(name, reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
}

// A minimal ELF64 shared library with one PT_LOAD (the whole file, vaddr = file offset), an optional PT_INTERP and a PT_DYNAMIC listing DT_NEEDED names.
static void put(std::string& b, size_t off, unsigned long long v, int n) { for (int i = 0; i < n; ++i) b[off + i] = (char)((v >> (8 * i)) & 255); }
static std::string elfWithDeps(const std::string& interp, const std::vector<std::string>& needed, int machine = 183) {
    std::string strtab(1, '\0');
    std::vector<size_t> offs;
    for (const auto& n : needed) { offs.push_back(strtab.size()); strtab += n; strtab += '\0'; }
    const size_t phnum = interp.empty() ? 2 : 3, phoff = 64, phend = phoff + 56 * phnum;
    const size_t interpOff = phend, strOff = interpOff + (interp.empty() ? 0 : interp.size() + 1), dynOff = (strOff + strtab.size() + 7) & ~size_t(7);
    const size_t dynSize = 16 * (needed.size() + 2), total = dynOff + dynSize;
    std::string b = elf(2, 1, 3, machine, total);
    put(b, 32, phoff, 8); put(b, 54, 56, 2); put(b, 56, phnum, 2);
    size_t ph = phoff;
    auto phdr = [&](unsigned type, size_t off, size_t size) { put(b, ph, type, 4); put(b, ph + 8, off, 8); put(b, ph + 16, off, 8); put(b, ph + 32, size, 8); ph += 56; };
    phdr(1, 0, total);
    if (!interp.empty()) { phdr(3, interpOff, interp.size() + 1); b.replace(interpOff, interp.size(), interp); }
    phdr(2, dynOff, dynSize);
    b.replace(strOff, strtab.size(), strtab);
    size_t d = dynOff;
    for (size_t o : offs) { put(b, d, 1, 8); put(b, d + 8, o, 8); d += 16; }
    put(b, d, 5, 8); put(b, d + 8, strOff, 8);   // DT_STRTAB (the rest stays DT_NULL)
    return b;
}
static ElfDeps deps(const std::string& s) { return elfDeps(reinterpret_cast<const unsigned char*>(s.data()), s.size()); }

int main() {
    const std::string arm64 = elf(2, 1, 3, 183);

    // ELF and ABI
    CHECK(elfCheck(reinterpret_cast<const unsigned char*>(arm64.data()), arm64.size()).ok);
    CHECK(elfCheck(reinterpret_cast<const unsigned char*>(arm64.data()), arm64.size()).abi == "arm64-v8a");
    const std::string x64 = elf(2, 1, 3, 62), arm32 = elf(1, 1, 3, 40), x86 = elf(1, 1, 3, 3), be = elf(2, 2, 3, 183), exe = elf(2, 1, 2, 183);
    auto e = [](const std::string& s) { return elfCheck(reinterpret_cast<const unsigned char*>(s.data()), s.size()); };
    CHECK(!e(x64).ok && e(x64).abi == "x86_64" && e(x64).problem.find("arm64-v8a") != std::string::npos);
    CHECK(!e(arm32).ok && e(arm32).abi == "armeabi-v7a");
    CHECK(!e(x86).ok && e(x86).abi == "x86");
    CHECK(!e(be).ok);
    CHECK(!e(exe).ok);                           // an executable, not a shared library
    CHECK(!e(std::string("MZ......")).ok);       // a Windows file
    CHECK(!e(std::string("PK\3\4zipzip")).ok);
    CHECK(!e(std::string()).ok);
    CHECK(!e(elf(2, 1, 3, 183, 10)).ok);         // too short for a header

    // the allowlist: names the core looks for
    for (const char* n : {"libonair_dra.so", "libmbe.so", "libmbe.so.1", "libmbe-neo.so", "libcodec2.so", "libfaad.so", "libfaad.so.2", "libfaad_hdc.so",
                          "libfdk-aac.so", "libfdk-aac.so.2", "libmp3lame.so", "libavcodec.so", "libavcodec.so.61", "libavutil.so", "libswresample.so", "libswresample.so.5", "onair-codec-ambe2.so", "LIBMBE.SO"}) {
        const ImportCheck c = chk(n, arm64);
        if (!c.ok) printf("  refused %s: %s\n", n, c.problem.c_str());
        CHECK(c.ok);
        CHECK(!c.id.empty() && !c.name.empty() && c.file == n && c.abi == "arm64-v8a");
    }
    CHECK(chk("libswresample.so", arm64).id == "ffmpeg");   // the third FFmpeg file (#753, #743)
    // load order: libavutil, then libswresample, then libavcodec
    CHECK(codecLoadRank("libavutil.so") < codecLoadRank("libswresample.so") && codecLoadRank("libswresample.so.5") < codecLoadRank("libavcodec.so.61"));
    // #743: libswresample opened on its own needs libavutil loaded first; libavcodec needs both; others nothing
    CHECK(codecSiblingLibs("libswresample.so") == std::vector<std::string>{"libavutil.so"});
    CHECK(codecSiblingLibs("libavcodec.so.61") == (std::vector<std::string>{"libavutil.so", "libswresample.so"}));
    CHECK(codecSiblingLibs("libavutil.so").empty() && codecSiblingLibs("libmbe.so").empty());
    CHECK(chk("libonair_dra.so", arm64).id == "dra");
    CHECK(chk("libmbe.so", arm64).id == "mbe");
    CHECK(chk("libfaad_hdc.so", arm64).id == "hdc");
    CHECK(chk("onair-codec-tetra.so", arm64).id == "codecplugins");
    // not on the list: other libraries, radio drivers (they have their own path), wrong extension
    for (const char* n : {"libevil.so", "libc.so", "libusb-1.0.so", "librtlsdr.so", "libuhd.so", "libmbe.dll", "libmbe.dylib", "libmbe", "libmbe.so.zip", "libmbe.sox", "mbe.so", ".so", ""}) {
        const ImportCheck c = chk(n, arm64);
        CHECK(!c.ok);
        CHECK(!c.problem.empty());
    }
    // names that try to leave the folder
    for (const char* n : {"../libmbe.so", "a/libmbe.so", "a\\libmbe.so", "/data/libmbe.so", "..", "libmbe.so/.."}) CHECK(!chk(n, arm64).ok);
    CHECK(!chk(std::string("libmbe.so\0x", 11), arm64).ok);
    CHECK(!chk(std::string(300, 'a') + ".so", arm64).ok);
    // right name, wrong content
    CHECK(!chk("libmbe.so", x64).ok);
    CHECK(!chk("libmbe.so", elf(2, 1, 3, 183, 8)).ok);
    CHECK(chk("libmbe.so", x64).problem.find("x86_64") != std::string::npos);

    // ELF dependencies: an Android library names libc.so / libm.so, a desktop Linux one libc.so.6 / ld-linux
    {
        const std::string droid = elfWithDeps("", {"libc.so", "libm.so", "libdl.so", "liblog.so"});
        const ElfDeps d = deps(droid);
        CHECK(d.ok && d.interp.empty() && d.needed.size() == 4 && d.needed[0] == "libc.so" && d.needed[3] == "liblog.so");
        CHECK(desktopLinuxProblem(d, "libmbe.so").empty());
        CHECK(chk("libmbe.so", droid).ok);
        const std::string glibc = elfWithDeps("/lib/ld-linux-aarch64.so.1", {"libm.so.6", "libc.so.6"});
        const ElfDeps g = deps(glibc);
        CHECK(g.ok && g.interp == "/lib/ld-linux-aarch64.so.1" && g.needed.size() == 2 && g.needed[1] == "libc.so.6");
        const std::string msg = desktopLinuxProblem(g, "libmbe.so");
        CHECK(msg == "This file is built for desktop Linux, not Android. Use the Android build of libmbe.so.");
        CHECK(!desktopLinuxProblem(deps(elfWithDeps("", {"libc.so.6"})), "x").empty());                      // needed alone is enough
        CHECK(!desktopLinuxProblem(deps(elfWithDeps("/lib/ld-linux-aarch64.so.1", {"libc.so"})), "x").empty());  // interpreter alone is enough
        CHECK(!desktopLinuxProblem(deps(elfWithDeps("", {"libpthread.so.0"})), "x").empty());
        CHECK(!deps(std::string("not an elf at all, just text........................................................")).ok);
        CHECK(!deps(arm64).ok || deps(arm64).needed.empty());                                                // header only: nothing to list
        CHECK(!deps(glibc.substr(0, 100)).ok || deps(glibc.substr(0, 100)).needed.empty());                  // truncated: no crash
        // the whole check on a file on disk (no dlopen): the glibc file is refused with the plain reason, the Android-looking one passes
        const char* tmp = "test_codec_import_tmp.so";
        auto write = [&](const std::string& b) { FILE* f = std::fopen(tmp, "wb"); if (f) { std::fwrite(b.data(), 1, b.size(), f); std::fclose(f); } };
        write(glibc);
        FileCheck fc = checkCodecFile("libmbe.so", tmp, false);
        CHECK(!fc.ok && fc.problem == msg);
        write(droid);
        fc = checkCodecFile("libmbe.so", tmp, false);
        CHECK(fc.ok && fc.id == "mbe" && fc.abi == "arm64-v8a");
        write(elfWithDeps("", {"libc.so"}, 62));
        fc = checkCodecFile("libmbe.so", tmp, false);
        CHECK(!fc.ok && fc.problem.find("x86_64") != std::string::npos);
        std::remove(tmp);
        fc = checkCodecFile("libmbe.so", "does-not-exist.so", true);
        CHECK(!fc.ok && !fc.problem.empty());
        CHECK(!checkCodecFile("libevil.so", "does-not-exist.so", false).ok);
    }

    // the list shown in Settings > Codecs: every codec, no radio driver
    const std::vector<ImportableCodec> list = importableCodecs();
    bool dra = false, mbe = false, drv = false;
    for (const auto& c : list) {
        if (c.id == "dra") dra = true;
        if (c.id == "mbe") mbe = true;
        if (c.id == "rtlsdr" || c.id == "uhd" || c.id == "hamlib") drv = true;
        CHECK(!c.name.empty() && !c.usedFor.empty() && !c.files.empty());
    }
    CHECK(dra && mbe && !drv);
    CHECK(list.size() >= 8);

    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("codec_import ok\n");
    return 0;
}
