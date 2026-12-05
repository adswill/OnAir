// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Crash reports. The handlers do as little as they can: the text is built in a fixed buffer and written with plain system calls,
// because the heap and the C library may be what is broken. The binaries are stripped, so a report names module+offset and the
// image base; those can be looked up against the matching symbols later.
#include "dect2/engine/crash_report.h"
#include "dect2/common/diag.h"
#include "dect2/engine/debug_dump.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#else
#include <fcntl.h>
#include <unistd.h>
#if defined(__has_include) && __has_include(<execinfo.h>) && !defined(__ANDROID__)   // bionic declares backtrace() only from API 33
#include <execinfo.h>
#define DECT2_HAVE_BACKTRACE 1
#endif
#endif

#ifndef ONAIR_VERSION
#define ONAIR_VERSION "?"
#endif

namespace fs = std::filesystem;

namespace dect2::crash {

namespace {

// Paths are UTF-8 strings outside; the file system wants the native form.
fs::path toPath(const std::string& s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size())); }
std::string fromPath(const fs::path& p) { const std::u8string u = p.u8string(); return std::string(reinterpret_cast<const char*>(u.data()), u.size()); }

// A text buffer that never allocates.
struct Out {
    char* p; size_t n, cap;
    void put(const char* s) { while (*s && n + 1 < cap) p[n++] = *s++; }
    void hex(uint64_t v) {
        put("0x");
        char d[16]; int k = 0;
        do { d[k++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v);
        while (k && n + 1 < cap) p[n++] = d[--k];
    }
    void dec(long long v) {
        if (v < 0) { put("-"); v = -v; }
        char d[24]; int k = 0;
        do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k && n + 1 < cap) p[n++] = d[--k];
    }
};

char gVersion[32] = ONAIR_VERSION;
// An illegal instruction at start is nearly always a part built for newer processors (AVX2 on a 2nd-generation Core i5, #226): said in
// plain words in the report, on standard error and (Windows) in a message box, as the user sees no console.
[[maybe_unused]] const char kIllegalNote[] = "This computer's processor does not have an instruction a part of OnAir SDR uses (most often AVX2, which Intel "
                            "processors before 2013 and AMD before about 2015 lack). Please send this report: a build for older processors can be made.";
bool gPrevCrashed = false;
std::string gPrevReport;
std::string gPrevDump;
int gFailedStarts = 0;
std::string gBootMark;   // <dir>/<name>.booting while a start is not yet finished (UTF-8)

#ifdef _WIN32

wchar_t gReportW[1024], gDumpW[1024];
char gBuf[8192];
volatile LONG gBusy = 0;

void putAddr(Out& o, uintptr_t a) {   // module+offset, or the bare address when no module holds it
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &m) && m) {
        char path[260];
        DWORD n = GetModuleFileNameA(m, path, sizeof path);
        if (n == 0 || n >= sizeof path) n = 0;
        path[n] = 0;
        const char* base = path;
        for (DWORD i = 0; i < n; i++) if (path[i] == '\\' || path[i] == '/') base = path + i + 1;
        o.put(base); o.put("+"); o.hex(a - (uintptr_t)m);
    } else o.hex(a);
}

void writeAll(HANDLE h, const Out& o) {
    DWORD done = 0;
    WriteFile(h, o.p, (DWORD)o.n, &done, nullptr);
}

void report(EXCEPTION_POINTERS* ep, const char* what) {
    if (InterlockedExchange(&gBusy, 1)) return;   // a second fault inside the handler: give up quietly
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    HANDLE h = CreateFileW(gReportW, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        Out o{gBuf, 0, sizeof gBuf};
        o.put("OnAir SDR "); o.put(gVersion); o.put(" crashed: exception "); o.hex(r->ExceptionCode);
        o.put(", address "); putAddr(o, (uintptr_t)r->ExceptionAddress);
        if (what) { o.put(" ["); o.put(what); o.put("]"); }
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
            o.put(r->ExceptionInformation[0] == 0 ? ", reading " : r->ExceptionInformation[0] == 1 ? ", writing " : ", executing ");
            o.hex(r->ExceptionInformation[1]);
        }
        o.put("\nimage base of OnAir.exe: "); o.hex((uintptr_t)GetModuleHandleW(nullptr));
        o.put("\n");
        if (r->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION || r->ExceptionCode == EXCEPTION_PRIV_INSTRUCTION) { o.put(kIllegalNote); o.put("\n"); }
        writeAll(h, o);   // the header first: it is kept even if walking the stack fails

        o.n = 0;
        o.put("stack:\n");
#if defined(__x86_64__) || defined(_M_X64)
        CONTEXT ctx = *ep->ContextRecord;   // walk with the unwind tables, from the faulting instruction
        for (int i = 0; i < 48 && ctx.Rip; i++) {
            o.put("  "); putAddr(o, (uintptr_t)ctx.Rip); o.put("\n");
            DWORD64 base = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
            if (fn) {
                PVOID handlerData = nullptr; DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handlerData, &frame, nullptr);
            } else {   // a leaf function: the return address is on top of the stack
                ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8;
            }
        }
#else
        void* frames[48];
        const USHORT n = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
        for (USHORT i = 0; i < n; i++) { o.put("  "); putAddr(o, (uintptr_t)frames[i]); o.put("\n"); }
#endif
        writeAll(h, o);
        CloseHandle(h);
    }
    HANDLE d = CreateFileW(gDumpW, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (d != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId(); mei.ExceptionPointers = ep; mei.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), d, MiniDumpNormal, &mei, nullptr, nullptr);
        CloseHandle(d);
    }
    if (r->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION) {   // the program would vanish without a word (#226)
        wchar_t msg[600];
        MultiByteToWideChar(CP_UTF8, 0, kIllegalNote, -1, msg, 600);
        MessageBoxW(nullptr, msg, L"OnAir SDR cannot run on this processor", MB_OK | MB_ICONERROR | MB_TOPMOST);
    }
}

LONG WINAPI onException(EXCEPTION_POINTERS* ep) {
    report(ep, nullptr);
    return EXCEPTION_EXECUTE_HANDLER;
}

void onAbort(int) {   // abort() and std::terminate do not raise an exception
    CONTEXT c;
    RtlCaptureContext(&c);
    EXCEPTION_RECORD r{};
    r.ExceptionCode = 0x40000015;   // STATUS_FATAL_APP_EXIT
    r.ExceptionAddress = __builtin_return_address(0);
    EXCEPTION_POINTERS ep{&r, &c};
    report(&ep, "abort");
    TerminateProcess(GetCurrentProcess(), 3);
}

void arm(const fs::path& txt, const fs::path& dmp) {
    if (getenv("ONAIR_NO_CRASH_REPORT")) return;   // leave crashes to a debugger such as WinDbg (#291)
    wcsncpy(gReportW, txt.wstring().c_str(), 1023);
    wcsncpy(gDumpW, dmp.wstring().c_str(), 1023);
    SetUnhandledExceptionFilter(onException);
    signal(SIGABRT, onAbort);
}

#else

char gReport[1024];
char gDump[1024];   // <dir>/<name>.dmp: the stacks of all threads (debug_dump.h), Linux x86-64
char gAlt[65536];   // a stack of its own, so a stack overflow can still be reported

#ifdef DECT2_HAVE_BACKTRACE
const char* sigName(int s) {
    switch (s) {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS: return "SIGBUS";
    case SIGILL: return "SIGILL";
    case SIGFPE: return "SIGFPE";
    case SIGABRT: return "SIGABRT";
    }
    return "signal";
}

void onSignal(int sig, siginfo_t* si, void* uctx) {
    char buf[768];
    Out o{buf, 0, sizeof buf};
    o.put("OnAir SDR "); o.put(gVersion); o.put(" crashed: signal "); o.dec(sig);
    o.put(" ("); o.put(sigName(sig)); o.put("), address "); o.hex((uintptr_t)(si ? si->si_addr : nullptr));
    if (sig == SIGILL) { o.put("\n"); o.put(kIllegalNote); }
    o.put("\nstack:\n");
    void* frames[64];
    const int n = backtrace(frames, 64);
    int fd = gReport[0] ? open(gReport, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    if (fd >= 0) {
        (void)!write(fd, buf, o.n);
        backtrace_symbols_fd(frames, n, fd);
        close(fd);
    }
    (void)!write(STDERR_FILENO, buf, o.n);   // and in the log, which on these systems is standard error
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    if (gDump[0] && dump::supported()) {   // then the stacks of all threads, for a debugger with the symbols of this build
        const int dfd = open(gDump, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (dfd >= 0) {
            dump::writeFromSignal(dfd, sig, si, uctx);
            close(dfd);
        }
    }
    raise(sig);   // the handler was reset when it started (SA_RESETHAND): this ends the process the usual way
}
#endif

void arm(const fs::path& txt, const fs::path& dmp) {
    const std::string s = fromPath(txt);
    snprintf(gReport, sizeof gReport, "%s", s.c_str());
    const std::string d = fromPath(dmp);
    snprintf(gDump, sizeof gDump, "%s", d.c_str());
    dump::prepare();
#ifdef DECT2_HAVE_BACKTRACE
    void* warm[2];
    backtrace(warm, 2);   // the first call loads code: do it now, not inside the handler
    stack_t st{};
    st.ss_sp = gAlt; st.ss_size = sizeof gAlt;
    sigaltstack(&st, nullptr);
    struct sigaction sa{};
    sa.sa_sigaction = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    for (int s2 : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(s2, &sa, nullptr);
#endif
}

#endif

}

std::string logDir() {
#ifdef _WIN32
    wchar_t w[1024];
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", w, 1024);
    if (n == 0 || n >= 1024) return ".";
    return fromPath(fs::path(w) / L"OnAir");
#else
    const char* h = getenv("HOME");
    const std::string home = h && *h ? h : ".";
#ifdef __APPLE__
    return home + "/Library/Logs/OnAir";
#else
    const char* x = getenv("XDG_CONFIG_HOME");   // where the settings are (a test or screenshot run with its own folder writes its log there)
    if (x && x[0] == '/') return std::string(x) + "/onair";
    return home + "/.config/onair";
#endif
#endif
}

void install(const char* name, const char* dir) {
    const std::string d = dir ? dir : logDir();
    const std::string base = name && *name ? name : "crash";
    std::error_code ec;
    fs::create_directories(toPath(d), ec);
    const fs::path txt = toPath(d) / (base + ".txt");
    const fs::path stamp = toPath(d) / (base + ".started");
    gPrevCrashed = false;
    gPrevReport.clear();
    // a report newer than the last start means that run ended in a crash
    if (fs::exists(txt, ec)) {
        std::error_code e1, e2;
        const auto ct = fs::last_write_time(txt, e1);
        const auto st = fs::last_write_time(stamp, e2);
        // >=: a crash right after the start can get the same file time as the start mark (the clock of some file systems, the Docker
        // volumes of the Linux CI among them, is coarser than that)
        if (!e1 && (e2 || ct >= st)) { gPrevCrashed = true; gPrevReport = fromPath(txt); }
    }
    {   // starts that never reached startupDone(): a crash, a hang or a kill while starting leaves the mark, with the count of such starts
        const fs::path boot = toPath(d) / (base + ".booting");
        gBootMark = fromPath(boot);
        gFailedStarts = 0;
        if (fs::exists(boot, ec)) {
            std::ifstream f(boot);
            int n = 0;
            if (!(f >> n) || n < 1) n = 1;
            gFailedStarts = n;
        }
        std::ofstream f(boot, std::ios::trunc);
        if (!f) DIAG_DEBUG(283055, "The start marker file %s could not be written, so a crash while starting will not be counted.", boot.string().c_str());
        f << gFailedStarts + 1 << "\n";
    }
    {   // mark this start
        std::ofstream f(stamp, std::ios::trunc);
        if (!f) DIAG_DEBUG(306519, "The version stamp file %s could not be written, so a crash report from this run may be shown again.", stamp.string().c_str());
        f << ONAIR_VERSION << "\n";
    }
    {   // and make sure the mark is newer than an old report, so that the next start does not report it again
        std::error_code e1, e2;
        const auto ct = fs::last_write_time(txt, e1);
        const auto st = fs::last_write_time(stamp, e2);
        if (!e1 && !e2 && st <= ct) fs::last_write_time(stamp, ct + std::chrono::milliseconds(1), e2);
    }
    gPrevDump.clear();
    if (gPrevCrashed) {   // the dump of that crash: only when it is from the same crash as the report (not an older one)
        const fs::path dmp = toPath(d) / (base + ".dmp");
        std::error_code e1, e2;
        const auto dt = fs::last_write_time(dmp, e1);
        const auto ct = fs::last_write_time(txt, e2);
        if (!e1 && !e2 && dt + std::chrono::seconds(60) >= ct) gPrevDump = fromPath(dmp);
    }
    arm(txt, toPath(d) / (base + ".dmp"));
}

bool lastRunCrashed(std::string& reportPath) {
    if (gPrevCrashed) reportPath = gPrevReport;
    return gPrevCrashed;
}

int failedStarts() { return gFailedStarts; }

std::string lastCrashDump() { return gPrevDump; }

void startupDone() {
    if (gBootMark.empty()) return;
    std::error_code ec;
    fs::remove(toPath(gBootMark), ec);
    gFailedStarts = 0;
}

void rotateLog(const std::string& dir) {
    const fs::path cur = toPath(dir) / "onair.log", prev = toPath(dir) / "onair-prev.log";
    std::error_code ec;
    if (!fs::exists(cur, ec)) return;
    fs::remove(prev, ec);
    fs::rename(cur, prev, ec);
}

#ifdef _WIN32
namespace { bool gLogStarted = false; }

void startLog() {
    if (!_wgetenv(L"APPDATA")) return;
    const std::string d = logDir();
    std::error_code ec;
    fs::create_directories(toPath(d), ec);
    rotateLog(d);
    FILE* unused = _wfreopen((toPath(d) / "onair.log").c_str(), L"w", stderr);
    (void)unused;
    gLogStarted = true;
}

void appendLog(const std::string& text) {
    if (!gLogStarted || text.empty()) return;
    fwrite(text.data(), 1, text.size(), stderr);
    fflush(stderr);
}
#else
namespace { int gLogFd = -1; }

void startLog() {
    if (gLogFd >= 0) return;
    const std::string d = logDir();
    std::error_code ec;
    fs::create_directories(toPath(d), ec);
    rotateLog(d);
    gLogFd = open((toPath(d) / "onair.log").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
}

void appendLog(const std::string& text) {
    size_t done = 0;
    while (gLogFd >= 0 && done < text.size()) {
        const ssize_t r = write(gLogFd, text.data() + done, text.size() - done);
        if (r <= 0) break;
        done += (size_t)r;
    }
}
#endif

}
