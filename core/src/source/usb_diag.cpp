// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Why a USB radio that is plugged in does not show up (Linux): the radio is on the bus, but this user may not open its device file, or the
// kernel's TV driver holds an RTL-SDR. Read from sysfs, which needs no root. The paths go under DECT2_SYSFS_ROOT when it is set (the tests
// build a fake /sys and /dev tree in a temp folder), so this code is compiled and tested on every platform.
#include "dect2/source/usb_diag.h"
#include "native_common.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace dect2 {
bool usbVendorPresent(uint16_t vid);   // hackrf_usb.cpp
bool usbDevicePresent(uint16_t vid, uint16_t pid);
void usbForEachDevice(const std::function<void(uint16_t, uint16_t, int)>& f, const std::function<bool(uint16_t, uint16_t)>& tryOpen);
namespace {

namespace fs = std::filesystem;

struct UsbId { uint16_t vid, pid; const char* radio; };   // pid 0: every product of that vendor

// The radios OnAir drives. The RTL ids are the ones of the osmocom rtl-sdr udev rules (rtl-sdr.rules).
const UsbId kRadios[] = {
    {0x1d50, 0x6089, "HackRF"}, {0x1d50, 0xcc15, "HackRF (rad1o)"}, {0x1d50, 0x604b, "HackRF Jawbreaker"},
    {0x0bda, 0x2832, "RTL-SDR"}, {0x0bda, 0x2838, "RTL-SDR"}, {0x0413, 0x6680, "RTL-SDR"}, {0x0413, 0x6f0f, "RTL-SDR"},
    {0x0458, 0x707f, "RTL-SDR"}, {0x0ccd, 0x00a9, "RTL-SDR"}, {0x0ccd, 0x00b3, "RTL-SDR"}, {0x0ccd, 0x00b4, "RTL-SDR"},
    {0x0ccd, 0x00b5, "RTL-SDR"}, {0x0ccd, 0x00b7, "RTL-SDR"}, {0x0ccd, 0x00b8, "RTL-SDR"}, {0x0ccd, 0x00b9, "RTL-SDR"},
    {0x0ccd, 0x00c0, "RTL-SDR"}, {0x0ccd, 0x00c6, "RTL-SDR"}, {0x0ccd, 0x00d3, "RTL-SDR"}, {0x0ccd, 0x00d7, "RTL-SDR"},
    {0x0ccd, 0x00e0, "RTL-SDR"}, {0x1554, 0x5020, "RTL-SDR"}, {0x15f4, 0x0131, "RTL-SDR"}, {0x15f4, 0x0133, "RTL-SDR"},
    {0x185b, 0x0620, "RTL-SDR"}, {0x185b, 0x0650, "RTL-SDR"}, {0x185b, 0x0680, "RTL-SDR"}, {0x1b80, 0xd393, "RTL-SDR"},
    {0x1b80, 0xd394, "RTL-SDR"}, {0x1b80, 0xd395, "RTL-SDR"}, {0x1b80, 0xd397, "RTL-SDR"}, {0x1b80, 0xd398, "RTL-SDR"},
    {0x1b80, 0xd39d, "RTL-SDR"}, {0x1b80, 0xd3a4, "RTL-SDR"}, {0x1b80, 0xd3a8, "RTL-SDR"}, {0x1b80, 0xd3af, "RTL-SDR"},
    {0x1b80, 0xd3b0, "RTL-SDR"}, {0x1d19, 0x1101, "RTL-SDR"}, {0x1d19, 0x1102, "RTL-SDR"}, {0x1d19, 0x1103, "RTL-SDR"},
    {0x1d19, 0x1104, "RTL-SDR"}, {0x1f4d, 0xa803, "RTL-SDR"}, {0x1f4d, 0xb803, "RTL-SDR"}, {0x1f4d, 0xc803, "RTL-SDR"},
    {0x1f4d, 0xd286, "RTL-SDR"}, {0x1f4d, 0xd803, "RTL-SDR"},
    {0x1d50, 0x60a1, "Airspy"}, {0x03eb, 0x800c, "Airspy HF+"},
    {0x2cf0, 0x5246, "bladeRF"}, {0x2cf0, 0x5250, "bladeRF 2.0"}, {0x1d50, 0x6066, "bladeRF"},
    {0x0403, 0x601f, "LimeSDR Mini"}, {0x1d50, 0x6108, "LimeSDR"},
    {0x0456, 0xb673, "PlutoSDR"}, {0x0456, 0xb674, "PlutoSDR"},
    {0x2500, 0x0020, "USRP B2xx"}, {0x2500, 0x0021, "USRP B2xx"}, {0x2500, 0x0022, "USRP B2xx"},
    {0x3923, 0x7813, "USRP B2xx"}, {0x3923, 0x7814, "USRP B2xx"},
    {0x1df7, 0, "SDRplay RSP"},
};

const char* radioOf(uint16_t vid, uint16_t pid) {
    for (const auto& r : kRadios) if (r.vid == vid && (r.pid == 0 || r.pid == pid)) return r.radio;
    return nullptr;
}

bool readHex(const fs::path& p, uint16_t& v) {
    std::ifstream f(p);
    std::string s;
    if (!(f >> s)) return false;
    v = (uint16_t)strtoul(s.c_str(), nullptr, 16);
    return true;
}
bool readInt(const fs::path& p, int& v) {
    std::ifstream f(p);
    return (bool)(f >> v);
}

bool canOpen(const std::string& path) {
#ifdef _WIN32
    return _access(path.c_str(), 6) == 0;   // read and write
#else
    return access(path.c_str(), R_OK | W_OK) == 0;
#endif
}

// one of the device's interfaces (<dev>:<config>.<interface>) is bound to that kernel driver
bool boundTo(const fs::path& devices, const std::string& dev, const char* driver) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(devices, ec)) {
        const std::string n = e.path().filename().string();
        if (n.compare(0, dev.size() + 1, dev + ":") != 0) continue;
        std::error_code ec2;
        const fs::path link = fs::read_symlink(e.path() / "driver", ec2);
        if (!ec2 && link.filename().string() == driver) return true;
    }
    return false;
}

std::vector<std::string> hintsUnder(const std::string& root) {
    std::vector<std::string> out;
    const fs::path devices = fs::path(root + "/sys/bus/usb/devices");
    std::error_code ec;
    const bool rtlTvDriver = fs::exists(fs::path(root + "/sys/module/dvb_usb_rtl28xxu"), ec);
    for (const auto& e : fs::directory_iterator(devices, ec)) {
        const std::string dev = e.path().filename().string();
        if (dev.find(':') != std::string::npos) continue;   // an interface, not a device
        uint16_t vid = 0, pid = 0;
        if (!readHex(e.path() / "idVendor", vid) || !readHex(e.path() / "idProduct", pid)) continue;
        if (vid == 0x08d0 && pid == 0xa001)   // AOR AR5700D / AR2300 / AR5001D / AR6000 I/Q output after the firmware download (docs/AOR-AR5700D.md)
            out.push_back("An AOR receiver's I/Q output is plugged in: OnAir SDR cannot stream it live (the vendor protocol is not published). Record it with AOR's ariq_rcv or AR-IQ3 and open the .bin as a file (1.125 Msps float IQ), or feed the receiver's audio/IF into OnAir SDR's Sound card source. See docs/AOR-AR5700D.md");
        const char* radio = radioOf(vid, pid);
        if (!radio) continue;
        if (rtlTvDriver && std::string(radio) == "RTL-SDR" && boundTo(devices, dev, "dvb_usb_rtl28xxu"))
            out.push_back("The Linux TV driver dvb_usb_rtl28xxu holds the RTL-SDR: run sudo modprobe -r dvb_usb_rtl28xxu, or install OnAir SDR's blacklist file (the .deb does it)");
        // an RSP is a Mirics MSi2500/MSi001 underneath: the kernel's Mirics driver (or its USB audio driver) takes it at boot and the SDRplay API
        // lists nothing (issue #17: the RSP showed up only after another program had pulled the kernel driver off it)
        if (std::string(radio) == "SDRplay RSP") {
            if (boundTo(devices, dev, "msi2500"))
                out.push_back("The Linux driver msi2500 holds the SDRplay RSP, so the SDRplay API cannot see it: run sudo modprobe -r msi2500 msi001, or install OnAir SDR's blacklist file (the .deb does it), then unplug and replug it");
            else if (boundTo(devices, dev, "snd-usb-audio"))
                out.push_back("The Linux sound driver snd-usb-audio holds the SDRplay RSP, so the SDRplay API cannot see it: unplug and replug it after installing OnAir SDR's blacklist file (the .deb does it), or restart the SDRplay API service (sudo systemctl restart sdrplay)");
        }
        int bus = 0, num = 0;
        if (!readInt(e.path() / "busnum", bus) || !readInt(e.path() / "devnum", num)) continue;
        char node[64];
        snprintf(node, sizeof node, "/dev/bus/usb/%03d/%03d", bus, num);
        if (!canOpen(root + node))
            out.push_back(std::string(radio) + " is plugged in but this user may not open it: install OnAir SDR's udev rules (the .deb does it, or run install-udev-rules.sh from the portable folder), then unplug and replug it");
    }
    return out;
}

} // namespace

std::vector<std::string> usbRadioHints() {
    const char* root = getenv("DECT2_SYSFS_ROOT");   // tests: a fake tree; on Linux the real one otherwise
#ifdef __linux__
    return hintsUnder(root ? root : "");
#else
    if (root && *root) return hintsUnder(root);
    return {};
#endif
}

std::vector<UsbRadio> usbRadiosPresent() {
    std::vector<UsbRadio> out;
    const auto tryOpen = [](uint16_t vid, uint16_t pid) {
#ifdef _WIN32
        // only the radios that use WinUSB: an SDRplay RSP has the SDRplay API's driver, the LimeSDR Mini FTDI's, the PlutoSDR its own (network)
        return radioOf(vid, pid) != nullptr && vid != 0x1df7 && vid != 0x0403 && vid != 0x0456;
#else
        (void)vid; (void)pid;
        return false;   // Linux: usbRadioHints reads the permissions from sysfs; macOS needs no driver
#endif
    };
    usbForEachDevice([&out](uint16_t vid, uint16_t pid, int openError) {
        const char* r = radioOf(vid, pid);
        if (!r) return;
        UsbRadio u;
        u.radio = r; u.vid = vid; u.pid = pid;
        // NOT_SUPPORTED / NOT_FOUND: Windows has no driver libusb can use (ACCESS is left out: OnAir itself may have the radio open)
        if (native::kOnWindows && (openError == -12 || openError == -5)) u.problem = native::windowsUsbDriverHint();
        out.push_back(u);
    }, tryOpen);
    return out;
}

std::vector<std::string> sdrplayApiHints() {
    if (native::sdrplayApiInstalled()) {
        const std::string why = native::sdrplayApiProblem(usbVendorPresent(0x1df7));
        return why.empty() ? std::vector<std::string>{} : std::vector<std::string>{why};
    }
    if (!usbVendorPresent(0x1df7)) return {};
    return {"An SDRplay RSP is plugged in but the SDRplay API is not installed: install the free Hardware API from sdrplay.com/hardware-api (separately from SDRconnect), then restart OnAir SDR"};
}

std::vector<std::string> spectranApiHints() {
    if (native::spectranApiInstalled() || !usbVendorPresent(0x2f72)) return {};
    return {"An Aaronia SPECTRAN is plugged in but the Aaronia RTSA-Suite PRO is not installed: install it from aaronia.com/downloads (it brings the RTSA API library OnAir SDR uses), then restart OnAir SDR"};
}

std::vector<std::string> rsaApiHints() {
    // the product ids are the ones of Tektronix's own USB driver (rsa3usb3.inf): a306 "RSA306", a500 "RSA500/600"
    if (native::rsaApiInstalled() || !(usbDevicePresent(0x0699, 0xa306) || usbDevicePresent(0x0699, 0xa500))) return {};
    return {"A Tektronix RSA spectrum analyser is plugged in but the Tektronix RSA API is not installed: download the free \"RSA Application Programming Interface (API)\" "
            "from tek.com (Support > Software, search for \"RSA API\") and install it, then restart OnAir SDR"};
}

std::vector<std::string> signalHoundApiHints() {
    // (the vendor id is the one of Signal Hound's udev rule, sh_usb.rules)
    if (native::signalHoundApiInstalled() || !usbVendorPresent(0x2817)) return {};
    return {"A Signal Hound device is plugged in but Signal Hound's API library (bb_api, sp_api or sm_api) was not found: it comes with Spike "
            "and with Signal Hound's SDK, from signalhound.com. Install Spike, or set ONAIR_SIGNALHOUND_DIR to the folder that holds the library, then restart OnAir SDR"};
}

std::vector<std::string> limeLibraryHints() {
    // the Mini (FTDI FT601, 0403:601f) is on the bus but the radio list has no LimeSDR: LimeSuite is missing, or it lists nothing
    if (!usbDevicePresent(0x0403, 0x601f)) return {};
    std::string path;
    int radios = -1;
    const bool loaded = native::limeLibraryState(&path, &radios);
    if (loaded && radios != 0) return {};
#if defined(_WIN32)
    const char* how = "install FTDI's FT60x USB 3 driver (Windows Update or ftdichip.com; not a WinUSB driver from Zadig)";
#elif defined(__APPLE__)
    const char* how = "install LimeSuite with: brew install limesuite";
#else
    const char* how = "install LimeSuite (sudo apt install limesuite, or your distribution's package) and OnAir SDR's udev rules";
#endif
    if (!loaded) return {std::string("A LimeSDR Mini is plugged in but the LimeSuite library is not installed: ") + how + ", then restart OnAir SDR"};
#if defined(_WIN32)
    // #169: a Mini V1 was listed with FTDI's FT60x driver 1.3 (2023) and not with 1.4 (2025)
    const char* older = "; if the newest FTDI driver is installed and it still lists nothing, try FTDI's previous driver version (1.3), which a Mini V1 user found to work";
#else
    const char* older = "";
#endif
    return {"A LimeSDR Mini is plugged in but LimeSuite (" + path + ") lists no radio: " + how + "; if that is done, run \"LimeUtil --update\" to match the board's firmware to the library" + older};
}

} // namespace dect2
