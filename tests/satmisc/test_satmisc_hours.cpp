// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hour-of-day activity profile of the satellite channels: accumulation, bar heights, the saved text and its reading back.
#include "dect2/satmisc/sat_hours.h"
#include <cmath>
#include <cstdio>
using namespace dect2::satmisc;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // accumulation: seconds land in the hour given, and add up across calls
    {
        HourProfile p;
        p.add("UHF 1", 9, 30);
        p.add("UHF 1", 9, 12.5);
        p.add("UHF 1", 23, 5);
        const HourProfile::Bins* b = p.get("UHF 1");
        CHECK(b && std::fabs((*b)[9] - 42.5) < 1e-9, "hour 9 sum %.2f", b ? (*b)[9] : -1.0);
        CHECK(b && std::fabs((*b)[23] - 5) < 1e-9, "hour 23 %.2f", b ? (*b)[23] : -1.0);
        CHECK(b && (*b)[0] == 0, "hour 0 should be empty");
        CHECK(p.dirty(), "adding should mark the profile dirty");
        p.clearDirty();
        CHECK(!p.dirty(), "clearDirty did not clear");
        CHECK(p.get("missing") == nullptr, "unknown channel should have no bins");
    }
    // bad input is ignored
    {
        HourProfile p;
        p.add("x", -1, 3);
        p.add("x", 24, 3);
        p.add("x", 5, 0);
        p.add("x", 5, -2);
        p.add("", 5, 3);
        CHECK(p.all().empty(), "bad input stored %zu channels", p.all().size());
        CHECK(!p.dirty(), "ignored input should not dirty the profile");
    }
    // the channel cap bounds the number of names
    {
        HourProfile p;
        for (size_t i = 0; i < HourProfile::kMaxChannels + 10; i++) p.add("ch" + std::to_string(i), 1, 1);
        CHECK(p.all().size() == HourProfile::kMaxChannels, "cap gave %zu channels", p.all().size());
        p.add("ch0", 1, 1);
        CHECK(p.get("ch0") && std::fabs((*p.get("ch0"))[1] - 2) < 1e-9, "existing channel still accepted past the cap");
    }
    // bar heights: share of the busiest hour
    {
        HourProfile::Bins b{};
        b[3] = 10; b[4] = 40; b[20] = 20;
        auto h = HourProfile::bars(b);
        CHECK(std::fabs(h[4] - 1.0) < 1e-9, "busiest hour %.3f", h[4]);
        CHECK(std::fabs(h[3] - 0.25) < 1e-9, "quarter hour %.3f", h[3]);
        CHECK(std::fabs(h[20] - 0.5) < 1e-9, "half hour %.3f", h[20]);
        CHECK(h[0] == 0, "empty hour %.3f", h[0]);
        HourProfile::Bins z{};
        auto hz = HourProfile::bars(z);
        bool allZero = true;
        for (double v : hz) allZero = allZero && v == 0;
        CHECK(allZero, "never-active channel should give all zero bars");
    }
    // save and read back: same channels, same values
    {
        HourProfile p;
        p.add("UHF 1", 0, 12.5);
        p.add("UHF 1", 23, 3.25);
        p.add("tab\there", 7, 60);
        const std::string text = p.serialize();
        HourProfile q;
        q.parse(text);
        CHECK(q.all().size() == 2, "read back %zu channels", q.all().size());
        const HourProfile::Bins* a = q.get("UHF 1");
        CHECK(a && std::fabs((*a)[0] - 12.5) < 1e-9 && std::fabs((*a)[23] - 3.25) < 1e-9, "values lost in round trip");
        CHECK(q.get("tab here") && std::fabs((*q.get("tab here"))[7] - 60) < 1e-9, "tab in a name not turned into a space");
        CHECK(!q.dirty(), "a loaded profile should not be dirty");
        CHECK(q.serialize() == text, "second save differs");
    }
    // a damaged file: bad lines skipped, good ones kept
    {
        HourProfile p;
        std::string good = "ok";
        for (int h = 0; h < 24; h++) good += h ? " 1" : "\t1";
        const std::string text = "nohours\n\n\t1 2 3\n" + std::string("short\t1 2 3\n") + "neg\t" + std::string(24 * 2, '-') + "\n" +
                                 good + "\n" + "nan\tnan 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1\n";
        p.parse(text);
        CHECK(p.all().size() == 1 && p.get("ok"), "damaged file kept %zu channels", p.all().size());
        CHECK(p.get("ok") && std::fabs((*p.get("ok"))[5] - 1) < 1e-9, "good line lost");
    }
    printf(fails ? "FAILED %d\n" : "OK\n", fails);
    return fails ? 1 : 0;
}
