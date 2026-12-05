// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Shared parts of the native radio drivers (source_rtlsdr.cpp, source_airspy.cpp, source_sdrplay.cpp, ...): loading a radio's own library at run time and the
// base class every native source builds on.
#pragma once
#include "dect2/common/verbose_log.h"
#include "dect2/common/thread_name.h"
#include "dect2/source/source.h"
#include "dect2/codec/codec_paths.h"
#include "dect2/common/ring.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define DECT2_CALL __cdecl
#else
#include <dlfcn.h>
#include <glob.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#define DECT2_CALL
#endif


namespace dect2 {
struct IqStreamState;   // dect2/net/netradio.h
namespace native {

// ------------------------------------------------------------------ loading a library at run time

struct DynLib {
    void* h = nullptr;
    std::string path;
    bool open(const std::vector<std::string>& names) {
        if (const char* dir = getenv("DECT2_NATIVE_LIBDIR")) {   // tests: fake libraries in one folder
            for (const auto& n : names) {
                std::string b = base(n);
                const size_t so = b.find(".so.");
                if (so != std::string::npos) b.resize(so + 3);   // the test libraries carry no version number
                if (tryOpen(std::string(dir) + "/" + b)) return true;
            }
            return false;
        }
        // The outcome always goes to the log (stderr; onair.log on Windows): when a radio does not show up, this says which library was used or why none was
        for (const auto& n : names) if (tryOpen(n)) { fprintf(stderr, "radio library: %s\n", n.c_str()); fflush(stderr); return true; }
#if defined(__APPLE__)
        // a bare name is looked up in /usr/local/lib and /usr/lib only: Homebrew on Apple silicon installs to /opt/homebrew/lib
        for (const auto& n : names) {
            if (n.find('/') != std::string::npos) continue;
            for (const char* dir : {"/opt/homebrew/lib/", "/usr/local/lib/"})
                if (tryOpen(dir + n)) { fprintf(stderr, "radio library: %s%s\n", dir, n.c_str()); fflush(stderr); return true; }
        }
#endif
        if (!names.empty()) { fprintf(stderr, "radio library not found: %s\n", base(names.back()).c_str()); fflush(stderr); }
        return false;
    }
    // a function the driver cannot work without: when it is missing, the log says so (once per library), since the radio then silently
    // does not show up
    template <class F> bool get(F& fn, const char* name) {
        fn = reinterpret_cast<F>(sym(name));
        if (!fn && h && !warned_) {
            warned_ = true;
            fprintf(stderr, "radio library %s lacks %s (too old, or another library with the same name): %s radio disabled\n", path.c_str(), name, stem().c_str());
            fflush(stderr);
        }
        return fn != nullptr;
    }
    // a function only some versions of the library have: its absence is expected and not reported
    template <class F> bool opt(F& fn, const char* name) { fn = reinterpret_cast<F>(sym(name)); return fn != nullptr; }
    // "rtlsdr" for librtlsdr.so.0 or rtlsdr.dll
    std::string stem() const {
        std::string b = base(path);
        if (b.compare(0, 3, "lib") == 0 && b.size() > 3) b.erase(0, 3);
        const size_t dot = b.find('.');
        if (dot != std::string::npos) b.resize(dot);
        return b;
    }

private:
    bool warned_ = false;
    void* sym(const char* name) const {
        if (!h) return nullptr;
#ifdef _WIN32
        return reinterpret_cast<void*>(GetProcAddress((HMODULE)h, name));
#else
        return dlsym(h, name);
#endif
    }
    static std::string base(const std::string& n) { const size_t s = n.find_last_of("/\\"); return s == std::string::npos ? n : n.substr(s + 1); }
    bool tryOpen(const std::string& n) {
#ifdef _WIN32
        // a full path: the libraries it needs in turn are looked for in its own folder first as well
        const bool full = n.find('\\') != std::string::npos || n.find('/') != std::string::npos;
        h = full ? (void*)LoadLibraryExA(n.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) : (void*)LoadLibraryA(n.c_str());
        if (!h && full && GetFileAttributesA(n.c_str()) != INVALID_FILE_ATTRIBUTES) {   // the file is there but does not load: a library it needs is missing, or it was blocked
            fprintf(stderr, "radio library %s is there but does not load (Windows error %lu)\n", n.c_str(), (unsigned long)GetLastError());
            fflush(stderr);
        }
#else
        h = dlopen(n.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (h) path = n;
        return h != nullptr;
    }
};

// True when version a ("4.9.0", "0.6.0git") is newer than b: the dot-separated parts compare as numbers where both are numbers
inline bool newerVersion(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        const size_t ie = std::min(a.find('.', i), a.size()), je = std::min(b.find('.', j), b.size());
        const std::string pa = i < a.size() ? a.substr(i, ie - i) : std::string(), pb = j < b.size() ? b.substr(j, je - j) : std::string();
        const bool na = !pa.empty() && isdigit((unsigned char)pa[0]), nb = !pb.empty() && isdigit((unsigned char)pb[0]);
        if (na && nb) {
            const unsigned long long x = strtoull(pa.c_str(), nullptr, 10), y = strtoull(pb.c_str(), nullptr, 10);
            if (x != y) return x > y;
        }
        if (pa != pb) return pb.empty() || (!pa.empty() && (na != nb ? na : pa > pb));   // more parts is newer; a number beats text
        i = ie + 1; j = je + 1;
    }
    return false;
}

#ifndef _WIN32
// Every versioned copy of lib<stem> in these folders, newest first: a newer library than the fixed names (UHD 4.9 when the list stops at 4.8)
// is found even without the -dev package's unversioned link. Linux: lib<stem>.so.<version>, macOS: lib<stem>.<version>.dylib.
inline std::vector<std::string> versionedLibs(const char* stem, const std::vector<std::string>& dirs) {
    std::vector<std::pair<std::string, std::string>> found;   // version, path
    for (const auto& dir : dirs) {
        if (dir.empty()) continue;
#ifdef __APPLE__
        const std::string head = std::string("lib") + stem + ".", tail = ".dylib", pattern = dir + head + "*" + tail;
#else
        const std::string head = std::string("lib") + stem + ".so.", tail, pattern = dir + head + "*";
#endif
        glob_t g{};
        if (glob(pattern.c_str(), 0, nullptr, &g) == 0) {
            for (size_t k = 0; k < g.gl_pathc; k++) {
                const std::string p = g.gl_pathv[k];
                const size_t at = p.rfind(head);
                if (at == std::string::npos || p.size() < at + head.size() + tail.size()) continue;
                found.push_back({p.substr(at + head.size(), p.size() - at - head.size() - tail.size()), p});
            }
        }
        globfree(&g);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& x, const auto& y) { return newerVersion(x.first, y.first); });
    std::vector<std::string> out;
    for (auto& f : found) out.push_back(f.second);
    return out;
}
#endif

// Where each platform keeps a library called `stem` (with the usual name variants)
inline std::vector<std::string> libNames(const char* stem, std::initializer_list<const char*> soVersions, std::initializer_list<const char*> winNames) {
    std::vector<std::string> v;
#if defined(_WIN32)
    // The copies shipped in the program's folder first, by full path: a bare name would let Windows hand over another program's copy of the
    // same library from the PATH (SDR#, PothosSDR and others install their own rtlsdr.dll / airspy.dll), and that may not work with OnAir.
    // Then the folders of the vendor installers (PothosSDR, which also carries LimeSuite.dll, UHD, and the LimeSuite installer), each only if it exists; by full
    // path, so that the libraries such a DLL needs in turn are found in its own folder (tryOpen loads it with LOAD_WITH_ALTERED_SEARCH_PATH).
    // Bare names only after that, for radios whose library is not shipped with OnAir and that the user installed (libiio puts its DLL in System32).
    {
        char path[MAX_PATH * 2] = {0};
        if (GetModuleFileNameA(nullptr, path, (DWORD)sizeof path - 1)) {
            std::string dir = path;
            const size_t cut = dir.find_last_of("\\/");
            if (cut != std::string::npos) { dir.resize(cut + 1); for (const char* w : winNames) v.push_back(dir + w); }
        }
    }
    // The OnAir codecs folders next (user data folder, extra folder, ONAIR_CODEC_DIR, codecs next to the program): a radio's DLL the user adds (fobos_sdr.dll,
    // rtlsdr.dll ...) can go there too and survives an update (#472). The copies in the program's folder above still win.
    for (const auto& cd : dect2::codec::systemCodecDirs())
        for (const char* w : winNames) v.push_back(dect2::codec::joinPath(cd.path, w));
    if (const char* pf = getenv("ProgramFiles")) {
        for (const char* sub : {"\\PothosSDR\\bin\\", "\\UHD\\bin\\", "\\LimeSuite\\bin\\"}) {
            const std::string dir = std::string(pf) + sub;
            const DWORD a = GetFileAttributesA(dir.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) for (const char* w : winNames) v.push_back(dir + w);
        }
    }
    for (const char* w : winNames) v.push_back(w);
    (void)stem; (void)soVersions;
#elif defined(__APPLE__)
    (void)winNames;
    // the libraries inside the app (Contents/Frameworks, put there by tools/package/bundle_macos.py) come first, then the usual places
    std::vector<std::string> dirs;
    {
        char path[4096];
        uint32_t size = sizeof path;
        if (_NSGetExecutablePath(path, &size) == 0) {
            std::string d(path);
            const size_t sl = d.find_last_of('/');
            if (sl != std::string::npos) dirs.push_back(d.substr(0, sl) + "/../Frameworks/");
        }
    }
    for (const auto& cd : dect2::codec::systemCodecDirs()) dirs.push_back(dect2::codec::joinPath(cd.path, ""));   // the OnAir codecs folders (#472)
    for (const char* dir : {"", "/opt/homebrew/lib/", "/usr/local/lib/", "/opt/local/lib/"}) dirs.push_back(dir);
    for (const auto& dir : dirs) {
        for (const char* ver : soVersions) v.push_back(dir + std::string("lib") + stem + ver + ".dylib");
        v.push_back(dir + std::string("lib") + stem + ".dylib");
    }
    for (auto& p : versionedLibs(stem, dirs)) if (std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p);
#else
    (void)winNames;
    // the OnAir codecs folders first (a library the user put there, #472), then the system's own places
    std::vector<std::string> userDirs;
    for (const auto& cd : dect2::codec::systemCodecDirs()) userDirs.push_back(dect2::codec::joinPath(cd.path, ""));
    for (const auto& dir : userDirs) {
        for (const char* ver : soVersions) v.push_back(dir + "lib" + stem + ".so" + ver);
        v.push_back(dir + "lib" + stem + ".so");
    }
    for (const char* ver : soVersions) v.push_back(std::string("lib") + stem + ".so" + ver);
    v.push_back(std::string("lib") + stem + ".so");
    // the multiarch folder of this build (Debian/Ubuntu); other distributions use lib64
    std::vector<std::string> dirs = {"/usr/local/lib/", "/usr/local/lib64/", "/usr/lib/", "/usr/lib64/"};
#if defined(__x86_64__)
    dirs.push_back("/usr/lib/x86_64-linux-gnu/");
#elif defined(__aarch64__)
    dirs.push_back("/usr/lib/aarch64-linux-gnu/");
#elif defined(__arm__)
    dirs.push_back("/usr/lib/arm-linux-gnueabihf/");
#elif defined(__i386__)
    dirs.push_back("/usr/lib/i386-linux-gnu/");
#elif defined(__riscv) && __riscv_xlen == 64
    dirs.push_back("/usr/lib/riscv64-linux-gnu/");
#elif defined(__powerpc64__) && defined(__LITTLE_ENDIAN__)
    dirs.push_back("/usr/lib/powerpc64le-linux-gnu/");
#endif
    for (const auto& d : userDirs) dirs.insert(dirs.begin(), d);
    for (auto& p : versionedLibs(stem, dirs)) v.push_back(p);
#endif
    return v;
}

// ------------------------------------------------------------------ voice and audio codecs the user installs (docs/CODECS.md)

// The OnAir "codecs" folders, where a user can put a codec library that OnAir does not ship. The list comes from dect2::codec::systemCodecDirs()
// (codec_paths.h, the same one the voice plug-in loader uses): the user data folder (%LOCALAPPDATA%\OnAir\codecs, ~/Library/Application Support/OnAir/codecs,
// $XDG_DATA_HOME/onair/codecs or ~/.local/share/onair/codecs), the extra folder set in Voice codecs, ONAIR_CODEC_DIR, then a codecs folder next to
// the program (macOS: next to OnAir.app and in Contents/Resources). Each ends with the path separator.
// After them come the places the libraries SHIPPED with OnAir are in (codec2, built from third_party/codec2): the program's own folder,
// on macOS Contents/Frameworks and Contents/Resources of the app, on Linux ../lib/onair and ../lib of the program (the .deb and the portable
// package). The user data folder is the first one and is where the "Open codecs folder" button goes.
inline std::vector<std::string> codecFolders() {
    std::vector<std::string> v;
    auto add = [&](std::string d) {
        if (d.empty()) return;
        if (d.back() != '/' && d.back() != '\\') d += (d.find('\\') != std::string::npos) ? '\\' : '/';
        for (const auto& e : v) if (dect2::codec::samePath(e, d)) return;
        v.push_back(d);
    };
    for (const auto& d : dect2::codec::systemCodecDirs()) add(d.path);
    const std::string exe = dect2::codec::programDir();
    if (!exe.empty()) {
#if defined(_WIN32)
        add(exe);
#elif defined(__APPLE__)
        add(exe + "/../Frameworks/");
        add(exe + "/../Resources/");
        add(exe);
#else
        add(exe + "/../lib/onair/");
        add(exe + "/../lib/");
        add(exe);
#endif
    }
    return v;
}

// The file names OnAir accepts for the two codec libraries (docs/CODECS.md), per platform. Linux also takes any lib<stem>.so.<version>.
#define DECT2_MBE_STEM "mbe"
#define DECT2_MBE_SO {".1.3", ".1"}
#define DECT2_MBE_WIN {"mbelib.dll", "libmbe.dll", "libmbe-1.dll", "mbe.dll"}
// mbelib-neo (a fork with other frame-function arguments, mbe_dyn.h tells them apart): libmbe-neo.so.2 / libmbe-neo.2.dylib / mbe-neo.dll
#define DECT2_MBE_NEO_STEM "mbe-neo"
#define DECT2_MBE_NEO_SO {".2", ".3", ".1"}
#define DECT2_MBE_NEO_WIN {"libmbe-neo.dll", "mbe-neo.dll", "libmbe-neo-2.dll"}
#define DECT2_CODEC2_STEM "codec2"
#define DECT2_CODEC2_SO {".1.2", ".1.1", ".1.0", ".1", ".0.9"}
#define DECT2_CODEC2_WIN {"codec2.dll", "libcodec2.dll"}

// The file names alone (no folder), in the order they are tried
inline std::vector<std::string> codecFileNames(const char* stem, std::initializer_list<const char*> soVersions, std::initializer_list<const char*> winNames) {
    std::vector<std::string> v;
#if defined(_WIN32)
    (void)stem; (void)soVersions;
    for (const char* w : winNames) v.push_back(w);
#elif defined(__APPLE__)
    (void)winNames;
    for (const char* ver : soVersions) v.push_back(std::string("lib") + stem + ver + ".dylib");
    v.push_back(std::string("lib") + stem + ".dylib");
#else
    (void)winNames;
    for (const char* ver : soVersions) v.push_back(std::string("lib") + stem + ".so" + ver);
    v.push_back(std::string("lib") + stem + ".so");
#endif
    return v;
}

// A codec library: the copies in the OnAir codecs folders first (any of the usual file names), then the system's places (libNames)
inline std::vector<std::string> codecLibNames(const char* stem, std::initializer_list<const char*> soVersions, std::initializer_list<const char*> winNames) {
    std::vector<std::string> v;
    const std::vector<std::string> dirs = codecFolders();
    for (const auto& dir : dirs) {
#if defined(_WIN32)
        for (const char* w : winNames) v.push_back(dir + w);
#elif defined(__APPLE__)
        for (const char* ver : soVersions) v.push_back(dir + "lib" + stem + ver + ".dylib");
        v.push_back(dir + "lib" + stem + ".dylib");
#else
        for (const char* ver : soVersions) v.push_back(dir + "lib" + stem + ".so" + ver);
        v.push_back(dir + "lib" + stem + ".so");
#endif
    }
#ifndef _WIN32
    for (auto& p : versionedLibs(stem, dirs)) if (std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p);
#endif
    for (auto& p : libNames(stem, soVersions, winNames)) v.push_back(p);
    return v;
}

inline bool nativeDisabled() { const char* e = getenv("DECT2_NO_NATIVE"); return e && *e && *e != '0'; }

// ------------------------------------------------------------------ USB open errors in plain words

#ifdef _WIN32
constexpr bool kOnWindows = true;
#else
constexpr bool kOnWindows = false;
#endif

// libusb's error codes (also what librtlsdr's open returns); the numbers are fixed by the libusb API, so no libusb header is needed here
inline const char* usbErrorName(int code) {
    switch (code) {
    case -1: return "LIBUSB_ERROR_IO";
    case -2: return "LIBUSB_ERROR_INVALID_PARAM";
    case -3: return "LIBUSB_ERROR_ACCESS";
    case -4: return "LIBUSB_ERROR_NO_DEVICE";
    case -5: return "LIBUSB_ERROR_NOT_FOUND";
    case -6: return "LIBUSB_ERROR_BUSY";
    case -7: return "LIBUSB_ERROR_TIMEOUT";
    case -8: return "LIBUSB_ERROR_OVERFLOW";
    case -9: return "LIBUSB_ERROR_PIPE";
    case -10: return "LIBUSB_ERROR_INTERRUPTED";
    case -11: return "LIBUSB_ERROR_NO_MEM";
    case -12: return "LIBUSB_ERROR_NOT_SUPPORTED";
    default: return "LIBUSB_ERROR_OTHER";
    }
}
inline const char* usbErrorMeaning(int code, bool windows = kOnWindows) {
    switch (code) {
    case -1: return "A USB transfer failed: unplug and replug the radio, or try another cable or USB port.";
    case -3:
        if (windows) return "Windows refused access: another program has the radio open, or the radio does not have the WinUSB driver.";
#ifdef __linux__
        return "This user has no permission to open the radio: OnAir SDR's udev rules are not installed.";
#else
        return "Access was refused: another program may be using the radio.";
#endif
    case -4: return "The radio was unplugged.";
    case -5: return windows ? "The radio is not there any more, or Windows has no usable driver for it." : "The radio is not there any more.";
    case -6: return "Another program is using the radio.";
    case -7: return "The radio did not answer in time: unplug and replug it.";
    case -9: return "The radio refused the request: its firmware may be too old.";
    case -12: return windows ? "Windows has no driver for the radio that libusb can use." : "The operating system does not let libusb use this radio.";
    default: return "The radio could not be opened.";
    }
}
// The one sentence every Windows USB open failure that points at a missing driver ends with (HackRF, RTL-SDR, Airspy, bladeRF)
inline const char* windowsUsbDriverHint() { return "On Windows this radio needs the WinUSB driver: install it once with Zadig (zadig.akeo.ie)"; }
// codes that on Windows mean "no WinUSB driver" (libusb: NOT_SUPPORTED, NOT_FOUND, ACCESS)
inline bool usbDriverMissing(int code) { return code == -12 || code == -5 || code == -3; }
// "LIBUSB_ERROR_ACCESS: <what it means>" and, on Windows, the Zadig hint where it applies
inline std::string usbErrorText(int code, bool windows = kOnWindows) {
    std::string s = std::string(usbErrorName(code)) + ": " + usbErrorMeaning(code, windows);
    if (windows && usbDriverMissing(code)) s += std::string(" ") + windowsUsbDriverHint();
    return s;
}

// ------------------------------------------------------------------ the common part of every native source

// An open that failed for a reason that may pass by itself (the radio was just closed by us or another program, a libusb handle is still
// closing, a USB hiccup): worth trying again. Drivers can say so themselves through openFailure_; otherwise their message decides.
inline bool openErrorLooksTransient(const std::string& e) {
    std::string l(e);
    for (auto& c : l) c = (char)tolower((unsigned char)c);
    for (const char* k : {"busy", "in use", "i/o", "input/output", "libusb_error_io", "not found", "no device", "not available", "unplugged",
                          "cannot open", "cannot connect", "timed out", "timeout"})
        if (l.find(k) != std::string::npos) return true;
    return false;
}

// Samples that arrive over a network from a server (SDR++ float packets or a garbled scale field, SpyServer float format): a NaN or infinity
// would stay in every filter and AGC of the receiver until Stop. They are replaced by silence. Returns how many were replaced.
inline size_t scrubNonFinite(cf32* p, size_t n) {
    size_t bad = 0;
    for (size_t i = 0; i < n; i++)
        if (!std::isfinite(p[i].real()) || !std::isfinite(p[i].imag())) { p[i] = cf32(0.f, 0.f); bad++; }
    return bad;
}

class NativeSource : public IqSource {
public:
    ~NativeSource() override = default;
    // A failed open is tried again up to kOpenRetries times, 0.5 s apart, when the error may pass by itself (#28): a radio that was just
    // stopped, or that another program is letting go of, is often busy for a moment.
    bool start(const TuneSettings& s, IqRing& ring, std::string& err) override {
        ring_ = &ring;
        { std::lock_guard<std::mutex> lk(cfg_); last_ = s; lastGen_++; }
        reconnectErr_.clear();
        for (int attempt = 0;; attempt++) {
            std::string e;
            openFailure_ = OpenFailure::Unknown;
            if (openDevice(s, e)) { err = e; break; }   // (e may carry a warning, such as a lower sample rate)
            closeDevice();
            if (attempt >= kOpenRetries || !openRetryable(e)) { err = e; return false; }
            fprintf(stderr, "radio did not open (%s): trying again (%d of %d)\n", e.c_str(), attempt + 1, kOpenRetries);
            fflush(stderr);
            std::this_thread::sleep_for(std::chrono::milliseconds(kOpenRetryMs));
        }
        open_ = true;
        startStream();
        return waitForStreamStart(err);
    }
    void stop() override {
        stopStream();
        std::lock_guard<std::mutex> lk(devMu_);
        closeDevice();
        open_ = false;
    }
    bool retune(const TuneSettings& s, std::string& err) override {
        std::lock_guard<std::mutex> lk(cfg_);
        if (!open_) { last_ = s; lastGen_++; return true; }   // the radio is away: it gets the new settings when it is back
        if (!canRetune(s, err)) return false;   // refuse shared-resource conflicts before interrupting a working stream
        const bool rateChange = s.sampleRate > 0 && std::fabs(s.sampleRate - requested_) > 1.0;
        if (rateChange && restartForRate()) {   // most radios change their sample rate only while not streaming
            stopStream();
            if (open_ && !configure(s, err, false)) {
                if (resumeAfterConfigureFailure()) startStream();
                else stop();   // partially applied settings must not reach a new stream
                return false;
            }
            startStream();
            last_ = s; lastGen_++;
            return !open_ || waitForStreamStart(err);
        }
        const bool ok = configure(s, err, true);
        if (ok) { last_ = s; lastGen_++; }
        return ok;
    }
    double sampleRate() const override { return rate_; }
    bool realtimeHardware() const override { return true; }

    static constexpr int kOpenRetries = 3;
    static constexpr int kOpenRetryMs = 500;
    static constexpr int kReconnectMs = 1000;

protected:
    virtual bool openDevice(const TuneSettings& s, std::string& err) = 0;   // open and configure()
    virtual bool configure(const TuneSettings& s, std::string& err, bool live) = 0;
    virtual void closeDevice() = 0;          // must be safe to call twice, and after a failed openDevice()
    virtual void streamLoop() = 0;            // runs until run_ is false (or the stream fails: then the radio is opened again)
    virtual void interrupt() {}              // makes a blocking read in streamLoop() return
    // Called by stop() without devMu_, while the stream thread may be inside openDevice() reopening a lost radio: makes a blocking wait
    // in there (a network server's greeting) return at once. Must be thread-safe against openDevice()/closeDevice(); see openCancelled().
    virtual void abortOpen() {}
    // true inside an openDevice() of the stream thread's reopen once stop() was asked for: the open should give up
    bool openCancelled() const { return reopening_.load() && !run_.load(); }
    virtual bool restartForRate() const { return true; }
    virtual bool waitForStreamStart(std::string&) { return true; }
    virtual bool canRetune(const TuneSettings&, std::string&) { return true; }
    // Only a driver that restored its unchanged configuration may resume after refusing a retune.
    virtual bool resumeAfterConfigureFailure() const { return false; }
    // whether a failed openDevice() is worth trying again (start() only; after an unplug every attempt is)
    virtual bool openRetryable(const std::string& err) const {
        if (openFailure_ == OpenFailure::Retry) return true;
        if (openFailure_ == OpenFailure::Final) return false;
        return openErrorLooksTransient(err);
    }

    void startStream() {
        run_ = true;
        th_ = dect2::namedThread("onair-sdr-rx", [this] { streamThread(); });
    }
    // For a driver's fast-scan path, called with cfg_ held: the settings in use, and a change made outside retune() recorded the way retune() records it
    const TuneSettings& lastSettings() const { return last_; }
    void recordSettings(const TuneSettings& s) { last_ = s; lastGen_++; }
    bool deviceOpen() const { return open_.load(); }
    void stopStream() {
        if (!th_.joinable()) return;
        run_ = false;
        { std::lock_guard<std::mutex> lk(waitMu_); }
        wake_.notify_all();
        abortOpen();   // a reopen under way holds devMu_ for as long as its open waits (seconds for a network radio): cut it short first
        { std::lock_guard<std::mutex> lk(devMu_); interrupt(); }
        th_.join();
    }
    void push(const cf32* p, size_t n) { if (ring_ && n) ring_->write(p, n); }
    // reports a rate below what the channel needs (the receiver may still work for narrower channels)
    void checkRate(double want, std::string& err) {
        if (rate_ < want * 0.97) {
            char b[200];
            snprintf(b, sizeof b, "this radio only offers %.2f Msps, %.2f Msps were requested for this channel width", rate_ / 1e6, want / 1e6);
            err = b;
        }
    }

    IqRing* ring_ = nullptr;
    std::atomic<bool> run_{false};
    std::thread th_;
    std::mutex cfg_;
    double rate_ = 0, requested_ = 0;
    std::vector<cf32> conv_;
    // set by openDevice() when it knows better than the message whether trying again can help
    enum class OpenFailure { Unknown, Retry, Final };
    OpenFailure openFailure_ = OpenFailure::Unknown;

private:
    // The stream thread. When streamLoop() returns while nobody asked it to stop, the radio is gone (unplugged, or its stream died): it is
    // closed, and opened again every second with the settings in use until it is back; then the samples go on into the same ring.
    void streamThread() {
        while (run_) {
            if (open_) streamLoop();
            if (!run_ || waitStop(std::chrono::milliseconds(100))) return;   // a stop that was already on its way is not a loss
            if (open_) {
                dect2::diagLog("radio lost: the stream ended (unplugged?); trying to open it again every second");
                if (!closeWhileRunning()) return;
            }
            while (!reopen()) if (waitStop(std::chrono::milliseconds(kReconnectMs))) return;
            dect2::diagLog("radio reconnected");
        }
    }
    // true when stop() was asked for within d
    bool waitStop(std::chrono::milliseconds d) {
        std::unique_lock<std::mutex> lk(waitMu_);
        return wake_.wait_for(lk, d, [this] { return !run_.load(); });
    }
    // retune() holds cfg_ while it waits for this thread to end: never block on it
    bool closeWhileRunning() {
        while (run_) {
            std::unique_lock<std::mutex> lk(cfg_, std::try_to_lock);
            if (!lk.owns_lock()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
            std::lock_guard<std::mutex> dl(devMu_);
            closeDevice();
            open_ = false;
            return true;
        }
        return false;
    }
    // cfg_ is not held while the radio is opened: an open can wait for seconds (a network server's greeting), and retune() (the UI thread)
    // would wait with it; on Android that froze the app until the system closed it (#201). retune() only stores the settings while the radio
    // is away (open_ false); a change that came in during the open is sent right after it.
    bool reopen() {
        if (!run_) return false;
        TuneSettings s;
        uint64_t gen;
        {
            std::unique_lock<std::mutex> lk(cfg_, std::try_to_lock);
            if (!lk.owns_lock()) return false;
            s = last_; gen = lastGen_;
        }
        std::string e;
        bool ok;
        {
            std::lock_guard<std::mutex> dl(devMu_);
            if (!run_) return false;
            openFailure_ = OpenFailure::Unknown;
            reopening_ = true;
            ok = openDevice(s, e) && run_;
            reopening_ = false;
            if (!ok) closeDevice();
        }
        if (!ok) {
            if (!run_) return false;
            if (e != reconnectErr_) {   // each new reason once, not every second
                reconnectErr_ = e;
                dect2::diagLog("radio not available yet: %s", e.c_str());
            }
            return false;
        }
        while (run_) {   // retune() holds cfg_ only for a moment while open_ is false; never block on it (stop() may be joining this thread)
            std::unique_lock<std::mutex> lk(cfg_, std::try_to_lock);
            if (!lk.owns_lock()) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
            std::lock_guard<std::mutex> dl(devMu_);
            if (lastGen_ != gen) {   // settings changed while the radio was being opened
                std::string ce;
                if (!configure(last_, ce, true) && !ce.empty()) dect2::diagLog("radio reconnected, but the new settings were not taken: %s", ce.c_str());
            }
            open_ = true;
            reconnectErr_.clear();
            return true;
        }
        std::lock_guard<std::mutex> dl(devMu_);   // stopped while waiting: stop() closes the device after the join, but close it here as before
        closeDevice();
        return false;
    }

    TuneSettings last_;                 // the settings in use (cfg_)
    uint64_t lastGen_ = 0;              // counts the changes of last_ (cfg_)
    std::atomic<bool> reopening_{false};   // the stream thread is inside openDevice() of a reopen
    std::atomic<bool> open_{false};     // the device is open (it is closed while the radio is away)
    std::mutex devMu_;                  // opening/closing on the stream thread against interrupt() from stop()
    std::mutex waitMu_;
    std::condition_variable wake_;
    std::string reconnectErr_;
};

inline std::string trimmed(const char* s, size_t max) {
    std::string r(s, strnlen(s, max));
    while (!r.empty() && (r.back() == ' ' || r.back() == '\n')) r.pop_back();
    return r;
}


// one entry per radio: list the connected ones, and open one (the arguments come from the list)
void listRtl(std::vector<DeviceInfo>& out);
void listAirspy(std::vector<DeviceInfo>& out);
void listHydra(std::vector<DeviceInfo>& out);    // source_hydrasdr.cpp: HydraSDR RFOne
void listBlade(std::vector<DeviceInfo>& out);
void listLime(std::vector<DeviceInfo>& out);
void listPluto(std::vector<DeviceInfo>& out);
void listUsrp(std::vector<DeviceInfo>& out);
void listSdrplay(std::vector<DeviceInfo>& out);
bool limeLibraryState(std::string* path, int* radios);   // LimeSuite: loaded or not; the radios its last scan found (-1 = not scanned)
std::string sdrplayApiProblem(bool radioOnBus);   // one-line reason a plugged-in RSP is not listed, "" if none
bool sdrplayApiInstalled();   // the SDRplay API library (sdrplay_api.dll / libsdrplay_api) was found
bool rsaApiInstalled();       // Tektronix's RSA API library (RSA_API) was found (source_rsa.cpp)
bool signalHoundApiInstalled();   // one of Signal Hound's API libraries (bb_api, sp_api, sm_api) was found (source_signalhound.cpp)
bool spectranApiInstalled();  // Aaronia's RTSA API library (AaroniaRTSAAPI, from the RTSA-Suite PRO) was found (source_spectran.cpp)
std::unique_ptr<IqSource> makeRtl(const DeviceInfo& d);
std::unique_ptr<IqSource> makeAirspy(const DeviceInfo& d);
std::unique_ptr<IqSource> makeHydra(const DeviceInfo& d);
std::unique_ptr<IqSource> makeBlade(const DeviceInfo& d);
std::unique_ptr<IqSource> makeLime(const DeviceInfo& d);
std::unique_ptr<IqSource> makePluto(const DeviceInfo& d);
std::unique_ptr<TxSink> makePlutoTx(const DeviceInfo& d);   // source_plutosdr.cpp: the PlutoSDR's transmit path (libiio)
std::unique_ptr<IqSource> makeUsrp(const DeviceInfo& d);
std::unique_ptr<TxSink> makeUsrpTx(const DeviceInfo& d);   // source_usrp.cpp: the USRP's transmit path (UHD)
std::unique_ptr<IqSource> makeSdrplay(const DeviceInfo& d);
// network radios the user added (netradio.cpp): a PlutoSDR at a libiio URI ("ip:host"), an rtl_tcp server
DeviceInfo plutoDevice(const std::string& uri);
// a network Pluto that SoapyPlutoSDR found, as the native entry for the same address (false: not one, or no libiio)
bool plutoFromSoapy(const std::string& soapyArgs, const std::string& name, DeviceInfo& out);
// the steady rate (DeviceInfo::steadyRateHz) of a Pluto found at uri: 4 Msps on USB, 3 on its USB-gadget network address, 0 elsewhere
double plutoLinkRate(const std::string& uri);
// whether listing may ask the Pluto at uri which firmware it runs: only an "ip:" address the user added (never a scanned one, #215)
bool plutoProbeAllowed(const std::string& uri, bool userAdded);
DeviceInfo rtlTcpDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeRtlTcp(const DeviceInfo& d);
// An rtl_tcp greeting (12 bytes): any 4 printable characters ("RTL0", rsp_tcp's, ...), a tuner type and a gain count. other: not an RTL-SDR
// (not RTL0, or a tuner type outside librtlsdr's 1 to 6). rtlTcpNoteServer remembers that per address (nativeArgs) for the rate limits.
bool rtlTcpGreeting(const unsigned char* hdr, std::string& magic, bool& other);
void rtlTcpNoteServer(const std::string& addr, bool other);
// A SpyServer (source_spyserver.cpp) at host:port. spyServerProbe connects, says HELLO and waits for its DEVICE_INFO (remembered per address for
// the rate list); spyServerCaps sets d's rates, tuning and gain range from what was seen of the server.
DeviceInfo spyServerDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeSpyServer(const DeviceInfo& d);
bool spyServerProbe(const std::string& host, int port, int timeoutMs, std::string& err);
void spyServerCaps(DeviceInfo& d);
// The message formats without a socket (unit test): the bytes of a client command; the type, flags and body size of a server message header
// (20 bytes); the fields of a DEVICE_INFO body (12 little-endian 32-bit words)
std::vector<unsigned char> spyServerEncodeCommand(uint32_t type, const std::vector<unsigned char>& body);
bool spyServerDecodeHeader(const unsigned char* h, uint32_t& type, uint32_t& flags, uint32_t& size);
bool spyServerDecodeDeviceInfo(const unsigned char* b, uint32_t n, uint32_t& devType, uint32_t& maxRate, uint32_t& decStages, uint32_t& maxGainIndex);
// An SDR++ server (source_sdrpp.cpp): SDR++ in its headless mode (sdrpp --server), TCP port 5259. sdrppProbe connects and reads the server's
// menu (remembered per address, for the rates, the gain range and the server's own controls); sdrppCaps sets d's rates, gain range and
// radio settings from what was last seen of the server.
DeviceInfo sdrppDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeSdrpp(const DeviceInfo& d);
bool sdrppProbe(const std::string& host, int port, int timeoutMs, std::string& err);
void sdrppCaps(DeviceInfo& d);
// An SDRplay nRSP-ST through SDRconnect's WebSocket API (source_nrspst.cpp), port 5454: nrspStProbe connects and asks api_version (remembered per address with
// the radios, antennas and LNA range it names); nrspStCaps sets d's ranges and settings from that. nrspParseMessage / nrspMessage: the JSON without a socket.
// TCI (ExpertSDR3's Transceiver Control Interface over WebSocket, source_tci.cpp), port 50001, receive only: tciProbe connects and waits for "ready;" (remembering the
// receivers, rate limits and frequency range the greeting names, per address); tciCaps sets d's ranges from that. tciParseCommands: the wire pieces without a socket.
DeviceInfo tciDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeTci(const DeviceInfo& d);
bool tciProbe(const std::string& host, int port, int timeoutMs, std::string& err);
void tciCaps(DeviceInfo& d);
DeviceInfo nrspStDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeNrspSt(const DeviceInfo& d);
bool nrspStProbe(const std::string& host, int port, int timeoutMs, std::string& err);
void nrspStCaps(DeviceInfo& d);
// A KiwiSDR (source_kiwisdr.cpp, docs/kiwisdr.md), WebSocket port 8073: kiwiProbe connects, authenticates and waits for sample_rate, then lets the slot go.
// The source delivers the Kiwi's 12 kHz IQ interpolated to 21 x (252 kHz) or 84 x (1.008 MHz). kiwiSetBackoffForTest: the pauses before a new connection.
// An IQ stream another program serves (source_iqstream.cpp), receive only. iqStreamDecodeHeader: the 36 bytes in front of every packet
// (false: not such a header). iqStreamProbe: the TCP connection can be made.
struct IqStreamHeader {
    uint32_t size = 0, seq = 0, rateHz = 0, bandwidthHz = 0;   // the packet's bytes (header included), its number, the sample rate and the signal's width
    double centreHz = 0;
    uint64_t timeNs = 0;      // of the first sample, since 1970
    int bits = 0;             // per I and per Q: 32 (float), 16 (half float) or 8 (signed, after a float32 scale)
    size_t payloadAt = 0;     // where the samples start in the packet
    uint32_t samples = 0;     // IQ pairs in the packet
};
bool iqStreamDecodeHeader(const unsigned char* h, IqStreamHeader& out);
// udp: the packets come as datagrams to host:port of this computer (0.0.0.0: every network interface; a multicast group is joined);
// the probe then says whether that port can be listened on.
// raw: the text of an IqStreamRaw for a stream without a header ("": with one). It follows the address in nativeArgs after a '|'.
DeviceInfo iqStreamDevice(const std::string& host, int port, bool udp = false, const std::string& raw = "");
std::unique_ptr<IqSource> makeIqStream(const DeviceInfo& d);
bool iqStreamProbe(const std::string& host, int port, int timeoutMs, std::string& err, bool udp = false, const std::string& raw = "");
bool iqStreamStateOf(const std::string& addr, dect2::IqStreamState& out);
void iqStreamSetFirstPacketMsForTest(int ms);   // how long a start waits for the first packet (5 s)
DeviceInfo kiwiSdrDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeKiwiSdr(const DeviceInfo& d);
bool kiwiProbe(const std::string& host, int port, int timeoutMs, std::string& err);
void kiwiSdrCaps(DeviceInfo& d);
// An OpenWebRX web SDR (source_openwebrx.cpp), WebSocket port 8073: the server's demodulated 12 kHz audio as IQ. openWebRxProbe connects and reads the server's config.
DeviceInfo openWebRxDevice(const std::string& host, int port);
std::unique_ptr<IqSource> makeOpenWebRx(const DeviceInfo& d);
bool openWebRxProbe(const std::string& host, int port, int timeoutMs, std::string& err);
void openWebRxCaps(DeviceInfo& d);
void kiwiSetBackoffForTest(int minMs, int maxMs);
void kiwiSetStallForTest(int ms);   // how long without IQ samples before the connection counts as stalled and is opened again (8 s)
// a TCI text message "name:a,b;name2;" into (lower-case name, arguments); false when it has no complete command
bool tciParseCommands(const std::string& text, std::vector<std::pair<std::string, std::vector<std::string>>>& out);
bool nrspParseMessage(const std::string& json, std::map<std::string, std::string>& out);
std::string nrspMessage(const char* event, const std::string& prop, const std::string& value);
// One control of the server's menu (SmGui's draw list), as OnAir reads it
struct SdrppWidget {
    enum Kind { Combo, Checkbox, Radio, SliderInt, SliderFloat, InputInt, Text } kind = Text;
    std::string id;                      // the ImGui label the server knows it by ("Bias T##_airspy_Airspy Source"); UI_ACTION names it
    std::string label;                   // what it is called: its left label, the visible part of the id, or words made from the id
    std::vector<std::string> items;      // Combo: the entries
    int i = 0;                           // Combo: the entry chosen
    bool b = false;                      // Checkbox: on; Radio: this one is chosen
    double value = 0, minV = 0, maxV = 0, step = 0;   // the sliders and InputInt
    bool disabled = false;               // greyed out in the server's menu
};
// The gain as OnAir drives it: one gain slider, or the LNA / mixer / VGA stages moved together (indices into the menu). The gain range is
// the slider's own scale, or the sum of the stages' ranges.
struct SdrppGainPlan { std::vector<int> sliders; double lo = 0, hi = 0, span = 0; bool drivable = false; };
// The pieces without a socket (unit test): the menu from the bytes of a GET_UI answer (false: not a draw list), a rate text ("2.5MHz")
// in Hz (0: not a rate), which combo is the sample rate (-1: none), the gain plan, and where a slider goes for a gain
bool sdrppParseUi(const unsigned char* p, size_t n, std::vector<SdrppWidget>& out);
double sdrppParseRate(const std::string& text);
int sdrppRateCombo(const std::vector<SdrppWidget>& ui);
SdrppGainPlan sdrppGainPlan(const std::vector<SdrppWidget>& ui);
double sdrppSliderTarget(const SdrppWidget& w, const SdrppGainPlan& g, double gain);
// A Hermes Lite 2 (source_hermeslite2.cpp) at an IPv4 host and UDP port (1024). hermesLite2Probe sends it a discovery packet and waits for
// its answer (which says how many receivers it has). hermesLite2Device is its RX1, hermesLite2Devices one entry per receiver
// ("Hermes Lite 2 RX2 ..."): as many as it said it has, else four. The receivers of one radio share its stream and its sample rate.
DeviceInfo hermesLite2Device(const std::string& host, int port);
std::vector<DeviceInfo> hermesLite2Devices(const std::string& host, int port);
std::unique_ptr<IqSource> makeHermesLite2(const DeviceInfo& d);
bool hermesLite2Probe(const std::string& host, int port, int timeoutMs, std::string& err);
// A Red Pitaya running the HPSDR-compatible SDR transceiver (the same openHPSDR protocol 1 client, source_hermeslite2.cpp), UDP port 1024
// (three receivers: redPitayaDevices)
DeviceInfo redPitayaDevice(const std::string& host, int port);
std::vector<DeviceInfo> redPitayaDevices(const std::string& host, int port);
std::unique_ptr<IqSource> makeRedPitaya(const DeviceInfo& d);
bool redPitayaProbe(const std::string& host, int port, int timeoutMs, std::string& err);

// An OpenHPSDR Protocol 2 radio (source_hpsdr2.cpp: ANAN-7000DLE/8000DLE, G2 / Saturn, ANAN-100/200 with Protocol 2 firmware), UDP base port 1024. Receive only.
// The packet builders and parsers are plain functions so the tests can check the bytes.
struct Hpsdr2Info { bool busy = false; unsigned char mac[6] = {}; int board = 0, protocolVersion = 0, firmware = 0, adcs = 1; };
std::vector<unsigned char> hpsdr2DiscoveryPacket();
bool hpsdr2ParseDiscovery(const unsigned char* b, size_t n, Hpsdr2Info& out);
const char* hpsdr2BoardName(int board);
std::string hpsdr2Detail(const Hpsdr2Info& i);
std::vector<unsigned char> hpsdr2GeneralPacket(uint32_t seq, int basePort, int statusPort, int ddcPort);
std::vector<unsigned char> hpsdr2DdcSpecificPacket(uint32_t seq, int adcs, unsigned ddcMask, int rateKhz);
std::vector<unsigned char> hpsdr2HighPriorityPacket(uint32_t seq, bool run, double ddc0Hz, int attenuationDb);
uint32_t hpsdr2PhaseWord(double hz);
bool hpsdr2ParseIq(const unsigned char* b, size_t n, uint32_t& seq, std::vector<cf32>& out);
bool hpsdr2ParseStatus(const unsigned char* b, size_t n, bool& ptt, int& adcOverload);
DeviceInfo hpsdr2Device(const std::string& host, int port);
std::unique_ptr<IqSource> makeHpsdr2(const DeviceInfo& d);
bool hpsdr2Probe(const std::string& host, int port, int timeoutMs, std::string& err);

} // namespace native
} // namespace dect2
