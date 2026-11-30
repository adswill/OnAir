// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// KAIT picture auto-save: the file name is the local time, zero padded, with .png. Only the tm it is given is read (no time zone).
#include "dect2/kait/kait_save.h"
#include <cstdio>
#include <ctime>
#include <string>

static int fails = 0;
#define CHECK_EQ(got, want) do { const std::string g_ = (got); if (g_ != (want)) { std::printf("FAIL line %d: got \"%s\", want \"%s\"\n", __LINE__, g_.c_str(), (want)); fails++; } } while (0)

static std::tm at(int y, int mo, int d, int h, int mi, int s) {
    std::tm t{};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    t.tm_isdst = -1;
    return t;
}

int main() {
    CHECK_EQ(dect2::kait::pictureFileName(at(2026, 11, 30, 12, 34, 56)), "20261130-123456.png");
    CHECK_EQ(dect2::kait::pictureFileName(at(2026, 1, 2, 3, 4, 5)), "20260102-030405.png");
    CHECK_EQ(dect2::kait::pictureFileName(at(2026, 12, 31, 23, 59, 59)), "20261231-235959.png");
    CHECK_EQ(dect2::kait::pictureFileName(at(2026, 11, 30, 0, 0, 0)), "20261130-000000.png");
    std::printf(fails ? "kait_save: FAIL\n" : "kait_save: ok\n");
    return fails ? 1 : 0;
}
