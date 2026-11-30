// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The nearest memory or known frequency name for the waterfall readout (app/general/general_names.h).
#include "../../app/general/general_names.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {
int fails = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); fails++; }
}
}  // namespace

int main() {
    using gennames::NamedMhz;
    using gennames::nearestName;

    const double tol = 0.003;   // 3 kHz
    const std::vector<NamedMhz> list = {{93.9, "Noor"}, {93.902, "Near"}, {101.5, "Far"}};

    check(nearestName(list, 101.5005, tol) == "Far", "a name within tolerance is found");
    check(nearestName(list, 93.9, tol) == "Noor", "an exact hit gives its name");
    check(nearestName(list, 93.9015, tol) == "Near", "of two names in tolerance the nearer one wins");
    check(nearestName(list, 101.506, tol).empty(), "no name outside the tolerance gives empty");
    check(nearestName(list, 88.0, tol).empty(), "a frequency far from every entry gives empty");
    check(nearestName({}, 93.9, tol).empty(), "an empty list gives empty");

    if (fails) { std::fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    std::printf("general_names: all checks passed\n");
    return 0;
}
