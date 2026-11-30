// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The learning state of one hunt session (4.9): the noise model and channel activity (Learn), the learned steady carriers (SpurDb), the
// lockouts and the noise guard. The hunter reads it in stage 1 and writes to it after each sweep and each proof result. save()/load() keep
// the learned parts in files named per location and radio serial (Learn::fileName, SpurDb::fileName), in the directory given.
#pragma once
#include "dect2/scan/learn.h"
#include "dect2/scan/lockout.h"
#include "dect2/scan/spur_db.h"
#include <string>

namespace dect2 {
namespace scan {

struct ScanLearn {
    Learn learn;
    SpurDb spurs;
    LockoutBook locks;
    NoiseGuard guard;

    // false when a file cannot be written. Learn is saved for this location and serial, SpurDb for this serial.
    bool save(const std::string& dir, const std::string& location, const std::string& serial) const;
    // true when the learn file was read for this location and serial; a missing or foreign file leaves the state as it was.
    bool load(const std::string& dir, const std::string& location, const std::string& serial);
};

}  // namespace scan
}  // namespace dect2
