// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers, SIB14 extended access barring as shown on the screen: the barred access classes of the 10-bit bitmap (AC 0 is the most
// significant bit) and the category letter. Pure text helpers, no signal.
#include "dect2/cell/cell_tel.h"
#include <string>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    CHECK(cellEabAcText(0) == "none", "no bit set: %s", cellEabAcText(0).c_str());
    CHECK(cellEabAcText(0x3FF) == "AC 0, 1, 2, 3, 4, 5, 6, 7, 8, 9", "all barred: %s", cellEabAcText(0x3FF).c_str());
    CHECK(cellEabAcText(0x200) == "AC 0", "MSB is AC 0: %s", cellEabAcText(0x200).c_str());
    CHECK(cellEabAcText(0x001) == "AC 9", "LSB is AC 9: %s", cellEabAcText(0x001).c_str());
    CHECK(cellEabAcText(0x2A0 /* 10 1010 1000 */) == "AC 0, 2, 4", "AC 0, 2, 4: %s", cellEabAcText(0x2A0).c_str());
    CHECK(cellEabCategoryName(0) == "a" && cellEabCategoryName(1) == "b" && cellEabCategoryName(2) == "c", "category letters");
    CHECK(cellEabCategoryName(3) == "3", "unknown category shown as the number: %s", cellEabCategoryName(3).c_str());
    CellTower t;
    CHECK(!t.hasSib14 && t.eabPlmns.empty() && t.eabPerRsrp == -1, "a fresh tower has no EAB");
    return testSummary("cell eab text");
}
