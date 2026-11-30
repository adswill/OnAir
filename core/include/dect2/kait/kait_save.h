// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// KAIT picture auto-save: the file name a fully received picture is saved under, from its local time (YYYYMMDD-HHMMSS.png).
// Pure: the caller converts the time to local time and writes the file; nothing here reads the clock or the file system.
#pragma once
#include <ctime>
#include <string>

namespace dect2::kait {

inline std::string pictureFileName(const std::tm& local) {
    std::tm t = local;   // strftime takes a non-const pointer
    char b[40];
    std::strftime(b, sizeof b, "%Y%m%d-%H%M%S", &t);
    return std::string(b) + ".png";
}

} // namespace dect2::kait
