// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Signal Hound driver (source_signalhound.cpp) when none of Signal Hound's API libraries is there: nothing is listed, and opening
// a receiver of any of the three families fails with a message that says what to install (docs/SIGNAL-HOUND.md).
#include "../../core/src/source/native_common.h"
#include <filesystem>
#include <iostream>
using namespace dect2;

namespace dect2 { namespace native {
void listSignalHound(std::vector<DeviceInfo>& out);
std::unique_ptr<IqSource> makeSignalHound(const DeviceInfo& d);
} }

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c << '\n'; ++failures; } } while (0)

int main() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("onair-sh-miss-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
    // the folder is empty: no API library
#ifdef _WIN32
    _putenv_s("DECT2_NATIVE_LIBDIR", dir.string().c_str());
#else
    setenv("DECT2_NATIVE_LIBDIR", dir.string().c_str(), 1);
#endif
    std::vector<DeviceInfo> v;
    native::listSignalHound(v);
    CHECK(v.empty());
    CHECK(!native::signalHoundApiInstalled());
    for (const char* args : {"bb|BB60D|23000001", "sp|SP145|24000001", "sm|SM200B|22000001"}) {
        DeviceInfo d;
        d.kind = DeviceInfo::Native; d.board = "signalhound"; d.nativeArgs = args;
        auto rx = native::makeSignalHound(d);
        CHECK(rx != nullptr);
        IqRing ring(1 << 16);
        TuneSettings t;
        std::string err;
        if (rx) {
            CHECK(!rx->start(t, ring, err));
            CHECK(err.find("Signal Hound API is not installed") != std::string::npos);
            std::cerr << "receive: " << err << '\n';
        }
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "signalhound_missing: all checks passed\n";
    return 0;
}
