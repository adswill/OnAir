// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// kit::warnLine / warnFlush: a panel shows one warning line, the highest priority (app/ui/kit/warn_queue.h).
#include "../../app/ui/kit/warn_queue.h"
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    using kit::warnq::Line;
    using kit::warnq::pick;

    std::vector<Line> q;
    CHECK(pick(q) == nullptr);                       // empty queue draws nothing

    q.push_back({1, "low"});
    q.push_back({3, "high"});
    q.push_back({2, "mid"});
    const Line* p = pick(q);
    CHECK(p && p->text == "high");                   // prios 1,3,2 -> only prio 3

    std::vector<Line> tie = {{2, "first"}, {2, "second"}};
    CHECK(pick(tie) && pick(tie)->text == "first");  // tie: queued first wins

    std::printf(fails ? "test_kit_warn: %d FAIL\n" : "test_kit_warn: OK\n", fails);
    return fails ? 1 : 0;
}
