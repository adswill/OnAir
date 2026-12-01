// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Starting programs and desktop notifications, for the Automations. No shell is used anywhere: a value from a decoded message can be any text,
// so every argument is passed to the program as one argument.
#include "dect2/common/thread_name.h"
#include "platform.h"
#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
extern char** environ;
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include "dect2/common/diag.h"

namespace plat {

std::string exePath() {
#if defined(_WIN32)
    char p[MAX_PATH * 2] = {0};
    return GetModuleFileNameA(nullptr, p, (DWORD)sizeof p - 1) ? std::string(p) : std::string();
#elif defined(__APPLE__)
    char p[4096]; uint32_t n = sizeof p;
    return _NSGetExecutablePath(p, &n) == 0 ? std::string(p) : std::string();
#else
    char p[4096]; const ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    return n > 0 ? std::string(p, (size_t)n) : std::string();
#endif
}

namespace {
std::string oneLine(const std::string& s, size_t n) {
    std::string o;
    for (unsigned char c : s) { if (o.size() >= n) break; o += (c < 0x20 || c == 0x7F) ? ' ' : (char)c; }
    return o;
}
}  // namespace

#ifdef _WIN32
namespace {
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}
// one argument as the C runtime reads it back (backslashes before a quote are doubled)
std::wstring quoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    for (size_t i = 0; i < a.size(); i++) {
        size_t bs = 0;
        while (i < a.size() && a[i] == L'\\') { bs++; i++; }
        if (i == a.size()) { o.append(bs * 2, L'\\'); break; }
        if (a[i] == L'"') { o.append(bs * 2 + 1, L'\\'); o += L'"'; }
        else { o.append(bs, L'\\'); o += a[i]; }
    }
    return o + L"\"";
}
}  // namespace

bool spawnProgram(const std::string& program, const std::vector<std::string>& args, std::string& err) {
    std::wstring cmd = quoteArg(wide(program));
    for (const std::string& a : args) cmd += L" " + quoteArg(wide(a));
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { DIAG(675776, "Windows could not start the program %s, so the helper does not run.", program.c_str()); err = "cannot start " + program; return false; }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

long spawnChild(const std::string& program, const std::vector<std::string>& args, const std::string& logFile, std::string& err) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE log = CreateFileW(wide(logFile).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) { DIAG(314863, "The log file %s for a helper program could not be created, so the helper is not started.", logFile.c_str()); err = "cannot write " + logFile; return 0; }
    std::wstring cmd = quoteArg(wide(program));
    for (const std::string& a : args) cmd += L" " + quoteArg(wide(a));
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log;
    si.hStdInput = INVALID_HANDLE_VALUE;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(log);
    if (!ok) { DIAG(254812, "Windows could not start the helper program %s with a log file, so it does not run.", program.c_str()); err = "cannot start " + program; return 0; }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (long)pi.dwProcessId;
}

bool childAlive(long pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return false;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

void stopChild(long pid) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
    if (!h) return;
    TerminateProcess(h, 0);
    CloseHandle(h);
}
void killChild(long pid) { stopChild(pid); }
std::string childName(long pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return {};
    char buf[MAX_PATH] = {0};
    DWORD n = MAX_PATH;
    std::string r;
    if (QueryFullProcessImageNameA(h, 0, buf, &n)) { r = buf; const size_t c = r.find_last_of("\\/"); if (c != std::string::npos) r = r.substr(c + 1); }
    CloseHandle(h);
    return r;
}

bool notify(const std::string& title, const std::string& body) {
    SetEnvironmentVariableW(L"ONAIR_NOTE_T", wide(oneLine(title, 120)).c_str());
    SetEnvironmentVariableW(L"ONAIR_NOTE_B", wide(oneLine(body, 240)).c_str());
    const char* script =
        "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] > $null;"
        "$t = [Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent([Windows.UI.Notifications.ToastTemplateType]::ToastText02);"
        "$x = $t.GetElementsByTagName('text');"
        "$x[0].AppendChild($t.CreateTextNode($env:ONAIR_NOTE_T)) > $null;"
        "$x[1].AppendChild($t.CreateTextNode($env:ONAIR_NOTE_B)) > $null;"
        "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('OnAir').Show([Windows.UI.Notifications.ToastNotification]::new($t))";
    std::string err;
    return spawnProgram("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command", script}, err);
}
#elif defined(__EMSCRIPTEN__)
// The browser build starts no program and has no child processes: every call says so and does nothing (platform_web.cpp has the rest).
bool spawnProgram(const std::string&, const std::vector<std::string>&, std::string& err) { err = "the browser cannot start programs"; return false; }
long spawnChild(const std::string&, const std::vector<std::string>&, const std::string&, std::string& err) { err = "the browser cannot start programs"; return 0; }
bool childAlive(long) { return false; }
void stopChild(long) {}
void killChild(long) {}
std::string childName(long) { return {}; }
bool notify(const std::string&, const std::string&) { return false; }
#else
bool spawnProgram(const std::string& program, const std::vector<std::string>& args, std::string& err) {
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid;
    const int rc = posix_spawnp(&pid, program.c_str(), nullptr, nullptr, argv.data(), environ);
    if (rc != 0) { DIAG(868959, "The program %s could not be started (error %d), so the helper does not run.", program.c_str(), rc); err = "cannot start " + program; return false; }
    dect2::namedThread("onair-reap", [pid] { int st = 0; waitpid(pid, &st, 0); }).detach();   // reaped when it ends, nobody waits for it
    return true;
}

long spawnChild(const std::string& program, const std::vector<std::string>& args, const std::string& logFile, std::string& err) {
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, logFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, program.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) { DIAG(991998, "The helper program %s could not be started with a log file (error %d), so it does not run.", program.c_str(), rc); err = "cannot start " + program; return 0; }
    dect2::namedThread("onair-reap", [pid] { int st = 0; waitpid(pid, &st, 0); }).detach();
    return (long)pid;
}

bool childAlive(long pid) { return pid > 0 && kill((pid_t)pid, 0) == 0; }

void stopChild(long pid) { if (pid > 0) kill((pid_t)pid, SIGTERM); }
void killChild(long pid) { if (pid > 0) kill((pid_t)pid, SIGKILL); }
std::string childName(long pid) {
    if (pid <= 1 || kill((pid_t)pid, 0) != 0) return {};
    std::string r;
    FILE* f = popen(("ps -p " + std::to_string(pid) + " -o comm= 2>/dev/null").c_str(), "r");   // the number is ours, no user text reaches the shell
    if (f) { char b[256] = {0}; if (fgets(b, sizeof b, f)) r = b; pclose(f); }
    while (!r.empty() && (r.back() == '\n' || r.back() == ' ')) r.pop_back();
    const size_t c = r.find_last_of('/');
    return c == std::string::npos ? r : r.substr(c + 1);
}

bool notify(const std::string& title, const std::string& body) {
    std::string err;
#ifdef __APPLE__
    auto q = [](const std::string& s) {   // inside an AppleScript string
        std::string o;
        for (char c : s) { if (c == '\\' || c == '"') o += '\\'; o += c; }
        return o;
    };
    const std::string script = "display notification \"" + q(oneLine(body, 240)) + "\" with title \"" + q(oneLine(title, 120)) + "\"";
    return spawnProgram("/usr/bin/osascript", {"-e", script}, err);
#else
    return spawnProgram("notify-send", {"--app-name=OnAir", "--", oneLine(title, 120), oneLine(body, 240)}, err);
#endif
}
#endif

}  // namespace plat
