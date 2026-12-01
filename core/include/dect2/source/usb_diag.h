// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Why a USB radio that is plugged in does not show up: permissions, a kernel driver that holds it (Linux).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

// One plain sentence per radio that is on the USB bus but cannot be opened, with what to do about it. Empty when nothing is wrong
// or the platform has no such check. Cheap enough to call when the radio list is refreshed.
// Linux only; with DECT2_SYSFS_ROOT set, the /sys and /dev paths are read under that folder instead (tests, on every platform).
std::vector<std::string> usbRadioHints();
// The radios OnAir drives that are on the USB bus now (any OS; Help > Hardware). On Windows each WinUSB radio is opened for a moment, so
// one without a usable driver gets `problem` (install WinUSB with Zadig). The other problems come from the hint functions here.
struct UsbRadio {
    std::string radio;      // "RTL-SDR", "HackRF", "SDRplay RSP", ...
    uint16_t vid = 0, pid = 0;
    std::string problem;    // empty when nothing is known to be wrong
};
std::vector<UsbRadio> usbRadiosPresent();
// An SDRplay RSP is plugged in but the SDRplay API (its driver, which OnAir cannot ship) is not installed: the one hint, or none (any OS)
std::vector<std::string> sdrplayApiHints();
// An Aaronia SPECTRAN (USB vendor 2f72) is plugged in but the RTSA-Suite PRO (its RTSA API library) is not installed: the one hint, or none
std::vector<std::string> spectranApiHints();
// A Tektronix RSA306 / RSA500A / RSA600A (USB 0699:a306, 0699:a500) is plugged in but Tektronix's RSA API is not installed: the one hint,
// or none. By product id, not by vendor: Tektronix's oscilloscopes have the same vendor id.
std::vector<std::string> rsaApiHints();
// A Signal Hound device (USB vendor 2817) is plugged in but none of Signal Hound's API libraries was found: the one hint, or none
std::vector<std::string> signalHoundApiHints();
// A LimeSDR Mini is plugged in but LimeSuite is missing or lists no radio: the one hint, or none (any OS)
std::vector<std::string> limeLibraryHints();

} // namespace dect2
