// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#pragma once
// Importing a codec library on Android (Settings > Codecs, docs/CODECS.md "Codecs on Android"). OnAir ships no patented codec: the user builds
// or gets one, picks the .so (or a .zip of them) and the app copies it into its private codecs folder, where the same loaders as on the desktop
// find it. This is the part that decides, from the file name and the first bytes, whether a file may be copied at all:
//  - the name must be one the core looks for (the list of optional_libs.cpp: codecs and plug-ins, no radio drivers), as a plain file name;
//  - the file must be a 64-bit little-endian ELF shared library for arm64-v8a (the only ABI the app is built for).
// Nothing is loaded, downloaded or run here.
#include <cstddef>
#include <string>
#include <vector>

namespace dect2::codec {

struct ElfInfo {
    bool ok = false;           // an arm64-v8a ELF shared library
    std::string abi;           // "arm64-v8a", "armeabi-v7a", "x86_64", "x86", "riscv64" or "" when it is not an ELF file
    std::string problem;       // plain words when !ok
};
// Checks the first bytes (at least 20 are needed) of a file.
ElfInfo elfCheck(const unsigned char* data, size_t size);

// What a 64-bit little-endian ELF file asks of the system: the program interpreter (PT_INTERP) and the libraries it needs (DT_NEEDED).
// Works on the whole file (or at least up to the end of its dynamic section); ok is false when the bytes are not such an ELF.
struct ElfDeps {
    bool ok = false;
    std::string interp;                  // "/lib/ld-linux-aarch64.so.1" or "" (an Android library has none)
    std::vector<std::string> needed;     // "libc.so", "libm.so", "libc.so.6" ...
};
ElfDeps elfDeps(const unsigned char* data, size_t size);
// Plain-words reason when the file is built for desktop Linux (glibc: libc.so.6, ld-linux..., libpthread.so.0 ...), "" when it is not.
// `codecName` is the codec shown in the message ("libmbe.so").
std::string desktopLinuxProblem(const ElfDeps& d, const std::string& codecName);

struct FileCheck {
    bool ok = false;                     // the file is usable: a valid name, an arm64-v8a ELF for Android, and (when tryLoad) it loaded
    std::string id, name, usedFor, abi;
    std::string problem;                 // plain words when !ok (dlerror() text when the loader refused it)
};
// The whole check of a library file on disk: name list, ELF/ABI, glibc dependencies and, when `tryLoad`, dlopen(RTLD_NOW) followed by dlclose.
// This is the one definition of "usable" the Codecs screen uses. (dlopen runs the library's initialisers: call it only for the app's own codecs folder.)
FileCheck checkCodecFile(const std::string& fileName, const std::string& path, bool tryLoad);

struct ImportCheck {
    bool ok = false;
    std::string id;            // "dra", "mbe", "codecplugins" ... (the optional_libs.cpp ids)
    std::string name;          // "DRA+ add-on (CDR sound)"
    std::string usedFor;       // what needs it
    std::string file;          // the file name to store under (the same as the input, never a path)
    std::string abi;
    std::string problem;       // plain words when !ok
};
// The name part alone (ok, id, name, usedFor, file set when the name is acceptable).
// The order a set of FFmpeg libraries must be loaded in: 0 libavutil, 1 libswresample, 2 libavcodec and anything else (sort ascending)
int codecLoadRank(const std::string& fileName);
// The FFmpeg libraries (file names, in load order) that must be loaded from the same folder before a library is opened: swresample needs libavutil,
// libavcodec both. Others: none.
std::vector<std::string> codecSiblingLibs(const std::string& fileName);
ImportCheck checkCodecName(const std::string& fileName);
// `head` is the start of the file (a few hundred bytes are plenty).
ImportCheck checkCodecImport(const std::string& fileName, const unsigned char* head, size_t size);

struct ImportableCodec {
    std::string id, name, usedFor, files, source;   // files: the names accepted, comma separated
};
// Every codec and plug-in that can be imported on Android, in the order of the Settings > Codecs list.
std::vector<ImportableCodec> importableCodecs();

} // namespace dect2::codec
