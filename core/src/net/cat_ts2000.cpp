// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Kenwood TS-2000 CAT subset that OmniRig's TS-2000 rig file polls and sets, and the serial port it is served on: see dect2/net/cat_ts2000.h.
#include "dect2/net/cat_ts2000.h"
#include "netcompat.h"
#include "dect2/common/diag.h"
#include "dect2/common/thread_name.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace dect2 {
namespace apipol {

int ts2000ModeOf(const std::string& m) {
    if (m == "LSB") return 1;
    if (m == "USB") return 2;
    if (m == "CW") return 3;
    if (m == "FM" || m == "NFM" || m == "WFM") return 4;
    if (m == "AM") return 5;
    if (m == "CWR" || m == "CW-R" || m == "CW-L") return 7;
    return 0;
}

namespace {
const char* rigModeOf(int n) {
    switch (n) {
    case 1: return "LSB";
    case 2: return "USB";
    case 3: return "CW";
    case 4: return "FM";
    case 5: return "AM";
    case 7: return "CWR";
    default: return nullptr;   // 6 / 9 (FSK) and 8 have no demodulator here
    }
}
bool allDigits(const std::string& s, size_t from, size_t n) {
    if (s.size() != from + n) return false;
    for (size_t i = from; i < s.size(); i++) if (s[i] < '0' || s[i] > '9') return false;
    return true;
}
std::string freq11(double hz) {
    char b[32];
    snprintf(b, sizeof b, "%011lld", (long long)(hz + 0.5));
    return b;
}
const char* kUnknown = "?;";
} // namespace

std::string ts2000IF(double hz, int mode, bool tx) {
    // IF P1 frequency(11) P2 step(4) P3 RIT/XIT offset(6, sign + 5) P4 RIT P5 XIT P6 memory bank P7 memory channel(2) P8 TX/RX P9 mode P10 VFO P11 scan P12 split P13 tone P14 tone number(2) P15 0
    std::string r = "IF" + freq11(hz);
    r += "0000";      // step
    r += "+00000";    // RIT / XIT offset
    r += "00";        // RIT off, XIT off
    r += "0";         // memory bank
    r += "00";        // memory channel
    r += tx ? "1" : "0";
    r += (char)('0' + (mode >= 1 && mode <= 9 ? mode : 2));
    r += "0";         // VFO A
    r += "0";         // scan off
    r += "0";         // split off
    r += "0";         // tone off
    r += "00";        // tone number
    r += "0";
    r += ";";
    return r;
}

std::string ts2000Handle(const std::string& cmd, RigctlRadio& radio, Ts2000Session& sess) {
    if (cmd.size() < 2) return kUnknown;
    const std::string c = cmd.substr(0, 2);
    const bool query = cmd.size() == 2;
    auto currentMode = [&](int& n) {
        std::string m; int pb = 0;
        if (!radio.getMode(m, pb)) return false;
        n = ts2000ModeOf(m);
        if (n == 0) n = 2;   // a demodulator the TS-2000 has no number for (RAW ...) reads as USB
        return true;
    };
    if (c == "FA" || c == "FB") {
        if (query) {
            double hz;
            if (c == "FB" && sess.vfoB > 0) return "FB" + freq11(sess.vfoB) + ";";
            if (!radio.getFreq(hz)) return kUnknown;
            return c + freq11(hz) + ";";
        }
        if (!allDigits(cmd, 2, 11)) return kUnknown;
        const double hz = (double)std::strtoll(cmd.c_str() + 2, nullptr, 10);
        if (hz <= 0) return kUnknown;
        if (c == "FB") { sess.vfoB = hz; return std::string(); }   // VFO B is only remembered: the receiver follows VFO A
        return radio.setFreq(hz) ? std::string() : std::string(kUnknown);
    }
    if (c == "IF") {
        if (!query) return kUnknown;
        double hz; int n = 2; bool tx = false;
        if (!radio.getFreq(hz) || !currentMode(n)) return kUnknown;
        radio.getPtt(tx);
        return ts2000IF(hz, n, tx);
    }
    if (c == "MD") {
        int n = 2;
        if (query) {
            if (!currentMode(n)) return kUnknown;
            return "MD" + std::to_string(n) + ";";
        }
        if (!allDigits(cmd, 2, 1)) return kUnknown;
        const char* m = rigModeOf(cmd[2] - '0');
        if (!m) return kUnknown;
        return radio.setMode(m, 0) ? std::string() : std::string(kUnknown);
    }
    if (c == "ID") return query ? "ID019;" : kUnknown;
    if (c == "PS") return query ? "PS1;" : (cmd == "PS1" ? std::string() : std::string(kUnknown));   // power on; a program switching it off is ignored
    if (c == "AI") return query ? "AI0;" : (allDigits(cmd, 2, 1) ? std::string() : std::string(kUnknown));   // auto information stays off
    if (c == "FR" || c == "FT") {
        if (query) return c + "0;";
        return cmd == c + "0" ? std::string() : std::string(kUnknown);   // VFO A only
    }
    return kUnknown;
}

std::string ts2000Feed(const std::string& bytes, RigctlRadio& radio, Ts2000Session& sess) {
    std::string out;
    for (char ch : bytes) {
        if (ch == '\r' || ch == '\n') continue;
        if (ch != ';') {
            sess.pending += ch;
            if (sess.pending.size() > 64) { sess.pending.clear(); out += "?;"; }   // line noise: not a command
            continue;
        }
        const std::string cmd = sess.pending;
        sess.pending.clear();
        out += cmd.empty() ? std::string(kUnknown) : ts2000Handle(cmd, radio, sess);
    }
    return out;
}

} // namespace apipol

// ------------------------------------------------------------------ the serial port
struct CatSerialServer::Impl {
    explicit Impl(apipol::RigctlRadio& r) : radio(r) {}
    apipol::RigctlRadio& radio;
    mutable std::mutex mu;
    CatSerialConfig cfg;
    std::string err;
    std::atomic<bool> isOpen{false};
    std::atomic<bool> stop{false};
    std::thread th;

#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
    bool openPort(const std::string& dev, int baud, std::string& e) {
        std::string path = dev;
        if (path.rfind("\\\\.\\", 0) != 0) path = "\\\\.\\" + path;
        h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) { e = "cannot open " + dev; return false; }
        DCB dcb{};
        dcb.DCBlength = sizeof dcb;
        if (!GetCommState(h, &dcb)) { closePort(); e = "cannot read COM settings for " + dev; return false; }
        dcb.BaudRate = (DWORD)baud; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT; dcb.fDtrControl = DTR_CONTROL_ENABLE;
        if (!SetCommState(h, &dcb)) { closePort(); e = "cannot configure " + dev; return false; }
        COMMTIMEOUTS t{};
        t.ReadIntervalTimeout = MAXDWORD; t.ReadTotalTimeoutMultiplier = MAXDWORD; t.ReadTotalTimeoutConstant = 200;   // wait up to 200 ms for a byte, return what has arrived
        SetCommTimeouts(h, &t);
        return true;
    }
    void closePort() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    int readSome(char* b, int n) { DWORD got = 0; return ReadFile(h, b, (DWORD)n, &got, nullptr) ? (int)got : -1; }
    void writeAll(const std::string& s) { DWORD w = 0; WriteFile(h, s.data(), (DWORD)s.size(), &w, nullptr); }
#else
    int fd = -1;
    bool openPort(const std::string& dev, int baud, std::string& e) {
        fd = ::open(dev.c_str(), O_RDWR | O_NOCTTY);
        if (fd < 0) { e = "cannot open " + dev; return false; }
        termios t{};
        if (tcgetattr(fd, &t) != 0) { closePort(); e = "cannot read serial settings for " + dev; return false; }
        cfmakeraw(&t);
        t.c_cflag |= CLOCAL | CREAD;
        t.c_cflag &= ~(CSIZE | PARENB | CSTOPB);
        t.c_cflag |= CS8;
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 2;
        speed_t spd = B57600;
        switch (baud) {
        case 9600: spd = B9600; break;
        case 19200: spd = B19200; break;
        case 38400: spd = B38400; break;
        case 115200: spd = B115200; break;
        default: break;
        }
        cfsetispeed(&t, spd);
        cfsetospeed(&t, spd);
        if (tcsetattr(fd, TCSANOW, &t) != 0) { closePort(); e = "cannot configure " + dev; return false; }
        return true;
    }
    void closePort() { if (fd >= 0) ::close(fd); fd = -1; }
    int readSome(char* b, int n) { const ssize_t r = ::read(fd, b, (size_t)n); return r < 0 ? -1 : (int)r; }
    void writeAll(const std::string& s) {
        size_t off = 0;
        while (off < s.size()) {
            const ssize_t w = ::write(fd, s.data() + off, s.size() - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
    }
#endif

    void setErr(const std::string& e) { std::lock_guard<std::mutex> lk(mu); err = e; }

    void run(CatSerialConfig c) {
        setThreadName("onair-cat");
        std::mutex radioMu;   // one command at a time on the radio (each goes through the main thread)
        apipol::Ts2000Session sess;
        while (!stop) {
            std::string e;
            if (!openPort(c.port, c.baud, e)) {
                DIAG_ERROR(738214, "The CAT serial port %s could not be opened, so a program that reads the radio through OmniRig sees nothing; trying again.", c.port.c_str());
                setErr(e);
                for (int i = 0; i < 20 && !stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            setErr(std::string());
            isOpen = true;
            sess = apipol::Ts2000Session();
            char buf[256];
            while (!stop) {
                const int n = readSome(buf, sizeof buf);
                if (n < 0) { setErr("the port was closed"); break; }
                if (n == 0) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
                std::string reply;
                { std::lock_guard<std::mutex> lk(radioMu); reply = apipol::ts2000Feed(std::string(buf, (size_t)n), radio, sess); }
                if (!reply.empty()) writeAll(reply);
            }
            isOpen = false;
            closePort();
        }
        isOpen = false;
        closePort();
    }

    void stopAll() {
        stop = true;
        if (th.joinable()) th.join();
        stop = false;
        isOpen = false;
    }
};

CatSerialServer::CatSerialServer(apipol::RigctlRadio& r) : p_(new Impl(r)) {}
CatSerialServer::~CatSerialServer() { p_->stopAll(); }

void CatSerialServer::configure(const CatSerialConfig& c) {
    {   // unchanged settings keep the port open (the settings window calls this on every edit)
        std::lock_guard<std::mutex> lk(p_->mu);
        if (p_->cfg.on == c.on && p_->cfg.port == c.port && p_->cfg.baud == c.baud && p_->th.joinable() == (c.on && !c.port.empty())) return;
    }
    p_->stopAll();
    { std::lock_guard<std::mutex> lk(p_->mu); p_->cfg = c; p_->err.clear(); }
    if (!c.on || c.port.empty()) return;
    if (!kBrowserNoNet) p_->th = std::thread([this, c] { p_->run(c); });
}
std::string CatSerialServer::error() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->err; }
bool CatSerialServer::open() const { return p_->isOpen; }

} // namespace dect2
