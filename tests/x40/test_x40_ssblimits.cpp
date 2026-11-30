// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Limit check of the SSB transmitter test: PASS / FAIL per product against the user's limits, and the limits saved as text with the test settings. Pure logic, no signals.
#include "dect2/x40/ssb_limits.h"
#include <cstdio>

using namespace dect2::x40;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static SsbReading rd(double db, bool floorOnly = false) { SsbReading r; r.present = true; r.depthDb = db; r.floorOnly = floorOnly; return r; }

int main() {
    // measured against the limit: at the limit passes, a tenth of a dB short fails, deeper passes
    { SsbLimit l{40, true};
      CHECK(ssbPasses(l, rd(40)), "exactly at the limit must pass");
      CHECK(ssbPasses(l, rd(55.5)), "deeper than the limit must pass");
      CHECK(!ssbPasses(l, rd(39.9)), "0.1 dB short must fail"); }

    // not measured: fails
    { SsbLimit l{30, true}; SsbReading none;
      CHECK(!ssbPasses(l, none), "a missing reading must fail"); }

    // floor reading "under -X dB" is a lower bound: X >= limit passes, X < limit fails
    { SsbLimit l{60, true};
      CHECK(ssbPasses(l, rd(70, true)), "floor at 70 dB must pass a 60 dB limit");
      CHECK(!ssbPasses(l, rd(50, true)), "floor at 50 dB cannot prove a 60 dB limit: fail"); }

    // rows: only products with a limit are checked, in product order, with PASS / FAIL each
    { std::array<SsbLimit, kSsbProducts> lim{};
      lim[(int)SsbProduct::Carrier] = {50, true};
      lim[(int)SsbProduct::Imd3] = {30, true};
      std::array<SsbReading, kSsbProducts> r{};
      r[(int)SsbProduct::Carrier] = rd(48);     // short: FAIL
      r[(int)SsbProduct::Imd3] = rd(31.2);      // over: PASS
      r[(int)SsbProduct::Imd5] = rd(60);        // no limit: not checked
      auto res = ssbCheck(lim, r);
      CHECK(res.size() == (size_t)kSsbProducts, "one row per product, got %zu", res.size());
      CHECK(res[0].checked && !res[0].pass && res[0].product == SsbProduct::Carrier, "carrier row must be checked and FAIL");
      CHECK(!res[1].checked, "opposite sideband has no limit: not checked");
      CHECK(res[2].checked && res[2].pass && res[2].product == SsbProduct::Imd3, "IMD3 row must be checked and PASS");
      CHECK(!res[3].checked && !res[4].checked, "IMD5 and IMD7 have no limit: not checked"); }

    // limits saved as text: round trip, and the empty and bad forms
    { std::array<SsbLimit, kSsbProducts> lim{};
      lim[(int)SsbProduct::Carrier] = {40, true};
      lim[(int)SsbProduct::OppositeSideband] = {35, true};
      lim[(int)SsbProduct::Imd3] = {30, true};
      const std::string t = ssbLimitsToText(lim);
      CHECK(t == "carrier=40;opp=35;imd3=30;imd5=-;imd7=-", "text %s", t.c_str());
      auto back = ssbLimitsFromText(t);
      for (int i = 0; i < kSsbProducts; i++)
          CHECK(back[i].set == lim[i].set && (!lim[i].set || back[i].depthDb == lim[i].depthDb), "round trip product %d", i);

      CHECK(ssbLimitsToText({}) == "carrier=-;opp=-;imd3=-;imd5=-;imd7=-", "all unset text");
      auto junk = ssbLimitsFromText("imd3=abc;foo=3;carrier=-5;opp=;imd5=200");
      for (int i = 0; i < kSsbProducts; i++) CHECK(!junk[i].set, "junk must leave product %d unset", i);
      auto empty = ssbLimitsFromText("");
      CHECK(!empty[0].set && !empty[4].set, "empty text sets nothing");
      auto trail = ssbLimitsFromText("imd5=44;");
      CHECK(trail[(int)SsbProduct::Imd5].set && trail[(int)SsbProduct::Imd5].depthDb == 44, "trailing separator ok"); }

    printf(fails ? "ssblimits: %d FAILED\n" : "ssblimits: all checks passed\n", fails);
    return fails ? 1 : 0;
}
