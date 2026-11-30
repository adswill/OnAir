// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The DAB record failure is queued as an error line: the queue keeps the level and picks it by priority (app/ui/kit/warn_queue.h).
#include "../../app/ui/kit/warn_queue.h"
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    using kit::warnq::Line;
    using kit::warnq::pick;

    Line plain{1, "plain", false};
    CHECK(!plain.error);                                    // a plain warning keeps the warning colour

    std::vector<Line> q;
    q.push_back({2, "signal lost", false});
    q.push_back({3, "Record failed: disk full", true});     // the record failure, queued at prio 3
    const Line* p = pick(q);
    CHECK(p && p->text == "Record failed: disk full");       // the error line wins on priority
    CHECK(p && p->error);                                   // and it still carries the error level

    std::vector<Line> one = {{0, "info", false}};
    CHECK(pick(one) && !pick(one)->error);                  // no error level leaks into an ordinary line

    std::printf(fails ? "test_dab_record_error_level: %d FAIL\n" : "test_dab_record_error_level: OK\n", fails);
    return fails ? 1 : 0;
}
