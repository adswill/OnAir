// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hebrew POCSAG: the 7-bit Hebrew code (letters on 0x60..0x7A), the right-to-left display order, the Hebrew hint, and a POCSAG page sent in the
// Hebrew code decoded end to end.
#include "dect2/pager/pager_gen.h"
#include "dect2/pager/pager_rx.h"
#include "dect2/pager/pager_tel.h"
#include <cstdio>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static const char* const ALEF = "\xD7\x90", *BET = "\xD7\x91", *SHIN = "\xD7\xA9", *LAMED = "\xD7\x9C", *FMEM = "\xD7\x9D", *VAV = "\xD7\x95", *TAV = "\xD7\xAA";

int main() {
    // the mapping: 27 letters in order, others untouched
    CHECK(hebrewMapLetters("`") == ALEF && hebrewMapLetters("a") == BET && hebrewMapLetters("z") == TAV, "alef, bet, tav");
    CHECK(hebrewMapLetters("y") == SHIN && hebrewMapLetters("l") == LAMED && hebrewMapLetters("m") == FMEM && hebrewMapLetters("e") == VAV, "shin lamed final-mem vav");
    CHECK(hebrewMapLetters("A1 :-{") == "A1 :-{", "capitals, digits, punctuation stay");
    std::string all;
    for (int c = 0x60; c <= 0x7A; c++) all += (char)c;
    CHECK(hebrewMapLetters(all).size() == 27 * 2, "27 letters");
    // display order
    const std::string shalom = std::string(SHIN) + LAMED + VAV + FMEM;   // logical "shalom"
    CHECK(hebrewVisual(shalom) == std::string(FMEM) + VAV + LAMED + SHIN, "pure Hebrew is reversed");
    CHECK(hebrewVisual("12:30") == "12:30" && hebrewVisual("Hello abc") == "Hello abc", "no Hebrew: unchanged");
    CHECK(hebrewVisual(shalom + " 12:30") == "12:30 " + hebrewVisual(shalom), "number stays left to right, goes to the left");
    CHECK(hebrewVisual(shalom + " 054-1234567 " + shalom) == hebrewVisual(shalom) + " 054-1234567 " + hebrewVisual(shalom), "phone number between two words");
    CHECK(hebrewVisual(std::string(ALEF) + " abc " + BET) == std::string(BET) + " abc " + ALEF, "Latin run inside Hebrew keeps its order");
    CHECK(hebrewVisual(std::string(ALEF) + "(" + BET + ")") == std::string("(") + BET + ")" + ALEF, "brackets mirror inside a Hebrew run");
    CHECK(hebrewVisual(hebrewVisual(shalom + " 12:30 ab")) == shalom + " 12:30 ab", "reordering twice gives the logical text back");
    // received in visual order -> logical
    CHECK(hebrewToLogical("my") == std::string(SHIN) + FMEM, "visual to logical reverses a Hebrew run");
    CHECK(hebrewToLogical("21:03 my") == std::string(SHIN) + FMEM + " 21:03", "number run keeps its order");
    CHECK(pagerApplyCharset("mdy 12", kPagerCharHebrew) == hebrewToLogical("mdy 12"), "charset hook");
    CHECK(pagerApplyCharset("a[b", kPagerCharAscii) == "a[b" && pagerApplyCharset("[", kPagerCharGerman) == "\xC3\x84", "other charsets unchanged");
    // hint
    CHECK(looksHebrewCode("mely ym"), "final forms only at word start (visual order): hint");
    CHECK(!looksHebrewCode("FIRE CALL"), "capitals: no hint");
    CHECK(!looksHebrewCode("some text"), "final form inside a word: no hint");
    CHECK(!looksHebrewCode("ab"), "too short: no hint");
    // end to end
    const std::string sent = "mol y 12:30";
    const double rate = 1.2e6;
    PagerReceiver rx;
    rx.configure(rate);
    rx.setSignalOffset(-pagerTuning().tuneOffsetHz);
    SynthConfig cfg;
    cfg.snrDb = 25;
    auto syn = makePagerSynthPage(cfg, rate, kPocsag1200, 1234567, 3, kPagerAlpha, sent);
    std::vector<cf32> buf(65536);
    PagerTelemetry t;
    uint64_t seq = 0;
    for (double done = 0; done < 12 * rate; done += (double)buf.size()) {
        syn->generate(buf.data(), buf.size());
        rx.feed(buf.data(), buf.size());
        PagerTelemetry n;
        if (rx.telemetry(n, seq)) { seq = n.seq; t = n; }
    }
    bool got = false;
    if (t.messages)
        for (const PagerMessage& m : *t.messages)
            if (m.address == 1234567 && !m.flex && m.text == sent) {
                got = true;
                CHECK(pagerApplyCharset(m.text, kPagerCharHebrew) == hebrewToLogical(sent), "decoded page converts to Hebrew");
                CHECK(pagerApplyCharset(m.text, kPagerCharAscii) == sent, "Latin keeps the received text");
            }
    CHECK(got, "the Hebrew-code page was decoded");
    return testSummary("pager_hebrew");
}
