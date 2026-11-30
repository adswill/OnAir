// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The user's HF ALE channel list: the built-in default, the settings round trip (with labels that need escaping), damaged records,
// the scan order with disabled channels skipped, moves at the ends, and the list handed to the receiver.
#include "dect2/ale/ale_channels.h"
#include "dect2/ale/ale_rx.h"
#include <cmath>
#include <cstdio>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    // the built-in list is the common channels, all on, in the preset order
    const std::vector<AleChannel> def = aleDefaultChannels();
    int n = 0;
    const AlePreset* p = alePresets(n);
    CHECK((int)def.size() == n && n > 0, "default size %zu vs presets %d", def.size(), n);
    for (int i = 0; i < n && (int)def.size() == n; i++)
        CHECK(std::fabs(def[i].khz - p[i].mhz * 1000.0) < 1e-6 && def[i].on && def[i].label == p[i].name, "default %d", i);

    // round trip, with labels that need escaping (comma, semicolon, percent, colon, non-ASCII)
    std::vector<AleChannel> v;
    CHECK(aleAddChannel(v, 14109.0, "20 m, main"), "add 14109");
    CHECK(aleAddChannel(v, 7102.0, "40;m 50%:x"), "add 7102");
    CHECK(aleAddChannel(v, 3596.5, "Ünïcode"), "add 3596.5");
    v[1].on = false;
    const std::string s = aleChannelsEncode(v);
    CHECK(s.rfind("v1:", 0) == 0, "prefix: %s", s.c_str());
    const std::vector<AleChannel> back = aleChannelsDecode(s);
    CHECK(back.size() == v.size(), "round trip size %zu vs %zu (%s)", back.size(), v.size(), s.c_str());
    for (size_t i = 0; i < back.size() && i < v.size(); i++) {
        CHECK(std::fabs(back[i].khz - v[i].khz) < 1e-6, "khz %zu: %.3f vs %.3f", i, back[i].khz, v[i].khz);
        CHECK(back[i].on == v[i].on, "on flag %zu", i);
        CHECK(back[i].label == v[i].label, "label %zu: '%s' vs '%s'", i, back[i].label.c_str(), v[i].label.c_str());
    }
    // an empty list saves and loads as empty; the built-in list is used only when nothing was saved
    CHECK(aleChannelsDecode(aleChannelsEncode({})).empty(), "empty list round trip");
    CHECK(aleChannelsDecode("").empty() && aleChannelsDecode("garbage").empty(), "unreadable text gives no channels");

    // damaged and out-of-range records are skipped, the rest is kept in order
    const std::vector<AleChannel> part = aleChannelsDecode("v1:14109.000,1,20 m;999.000,1,too low;7102.000,x,bad flag;7102.000,0,40 m;zz,1,bad;3596.000,1,80 m");
    CHECK(part.size() == 3, "damaged records kept %zu", part.size());
    if (part.size() == 3) {
        CHECK(part[0].khz == 14109.0 && part[0].label == "20 m", "first kept");
        CHECK(part[1].khz == 7102.0 && !part[1].on && part[1].label == "40 m", "disabled kept");
        CHECK(part[2].khz == 3596.0 && part[2].label == "80 m", "last kept");
    }

    // scan order: list order, disabled channels skipped
    std::vector<AleChannel> order;
    aleAddChannel(order, 14109.0, "a");
    aleAddChannel(order, 7102.0, "b");
    aleAddChannel(order, 3596.0, "c");
    aleAddChannel(order, 10145.0, "d");
    order[1].on = false;
    std::vector<double> hz = aleScanOrderHz(order);
    CHECK(hz.size() == 3 && hz[0] == 14109000.0 && hz[1] == 3596000.0 && hz[2] == 10145000.0, "scan order skips disabled, keeps list order");
    // moving a channel changes the order; the ends do not move
    aleMoveChannel(order, 2, -1);   // 3596 up above 7102
    hz = aleScanOrderHz(order);
    CHECK(hz.size() == 3 && hz[0] == 14109000.0 && hz[1] == 3596000.0 && hz[2] == 10145000.0, "moved up");
    aleMoveChannel(order, 0, -1);   // top: no-op
    aleMoveChannel(order, 3, +1);   // bottom: no-op
    CHECK(order[0].label == "a" && order[3].label == "d", "ends stay");
    aleMoveChannel(order, 0, +1);   // 14109 down to second
    hz = aleScanOrderHz(order);
    CHECK(hz.size() == 3 && hz[0] == 3596000.0 && hz[1] == 14109000.0 && hz[2] == 10145000.0, "moved down");

    // validation: outside the 1.5 to 30 MHz range is refused, the list is unchanged
    std::vector<AleChannel> bad;
    CHECK(!aleAddChannel(bad, 1000.0, "low") && !aleAddChannel(bad, 31000.0, "high") && !aleAddChannel(bad, NAN, "nan"), "range refused");
    CHECK(bad.empty(), "list unchanged");

    // the receiver's list: the built-in list until one is set, then the user's enabled channels
    aleSetChannels(order);
    const std::vector<double> active = aleActiveHz();
    CHECK(active.size() == 3 && active[0] == 3596000.0, "active list is the user's");
    aleSetChannels(def);
    CHECK(aleActiveChannels().size() == def.size(), "active list reset to defaults");

    printf(fails ? "ale channels: %d FAILED\n" : "ale channels: all passed\n", fails);
    return fails ? 1 : 0;
}
