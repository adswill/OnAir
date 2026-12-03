// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The text a screen reader user hears (#667): label, kind, state and value of the focused item, and the rate limit of the announcements.
#include "ui/a11y_speech.h"
#include <cstdio>
using namespace a11y;
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)
#define EQ(got, want) do { const std::string g_ = (got); if (g_ != (want)) { failures++; std::printf("FAIL line %d: got \"%s\" want \"%s\"\n", __LINE__, g_.c_str(), std::string(want).c_str()); } } while (0)

int main() {
    EQ(visibleLabel("Start##go"), "Start");
    EQ(visibleLabel("##go"), "");
    EQ(visibleLabel("Gain:##g1"), "Gain");
    EQ(visibleLabel("  Frequency"), "Frequency");
    EQ(announcement("Start##go", "", Kind::Button), "Start, button");
    EQ(announcement("Gain##g", "30 dB", Kind::Slider), "Gain, slider, 30 dB");
    EQ(announcement("Auto start", "", Kind::Checkbox, true), "Auto start, checkbox, checked");
    EQ(announcement("Auto start", "", Kind::Checkbox, false), "Auto start, checkbox, not checked");
    EQ(announcement("Options", "", Kind::Tree, true), "Options, group, expanded");
    EQ(announcement("File", "", Kind::Menu, false), "File, menu, collapsed");
    EQ(announcement("##x", "", Kind::Button), "unlabelled button");
    EQ(announcement("Mode", "FM", Kind::Item), "Mode, FM");
    Words de; de.button = "Schaltfl\xc3\xa4" "che";
    EQ(announcement("Start", "", Kind::Button, false, de), "Start, Schaltfl\xc3\xa4" "che");
    EQ(idName("##Play"), "Play");
    EQ(idName("Name###id"), "");
    EQ(idName("Plain"), "");
    MessageQueue q; std::string out;
    q.offer("first"); q.offer("second");
    CHECK(q.due(10.0, out) && out == "second", "newest waiting message is spoken");
    q.offer("third");
    CHECK(!q.due(11.0, out), "no second message within 3 s");
    CHECK(q.due(13.0, out) && out == "third", "the next one after the gap");
    CHECK(!q.due(20.0, out), "nothing waiting");
    RateLimit r;
    CHECK(r.allow(10.0, "a", 0.5), "first announcement allowed");
    CHECK(!r.allow(10.2, "b", 0.5), "too soon");
    CHECK(r.allow(10.7, "b", 0.5), "after the gap");
    CHECK(!r.allow(11.5, "b", 0.5), "same text within 2 s");
    CHECK(r.allow(13.0, "b", 0.5), "same text after 2 s");
    CHECK(!r.allow(20.0, "", 0.5), "empty text never");
    CHECK(a11y::spokenFrequency(522.0) == "522.0000 MHz", "frequency in MHz");
    CHECK(a11y::spokenFrequency(0.711) == "711.000 kHz", "frequency below 1 MHz in kHz");
    {
        a11y::MessageQueue q;
        CHECK(q.last.empty(), "no last message at first");
        q.offer("DMR: hello"); q.offer("");
        std::string o; q.due(100.0, o);
        CHECK(q.last == "DMR: hello" && q.pending.empty(), "last survives being spoken");
    }
    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("a11y speech: ok\n");
    return 0;
}
