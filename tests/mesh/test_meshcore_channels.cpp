// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MeshCore channel directory (issue #768): every built-in entry is a hashtag channel the node accepts, none repeats inside its country,
// and the filters find entries by country, name and description.
#include "dect2/mesh/meshcore_channels.h"
#include "dect2/mesh/meshcore_node.h"
#include <cstdio>
#include <set>
#include <string>
using namespace dect2;

#include "../common/test_util.h"

int main() {
    CHECK(kMeshCoreKnownChannelCount > 100, "count %d", kMeshCoreKnownChannelCount);
    std::set<std::string> seen;
    for (int i = 0; i < kMeshCoreKnownChannelCount; i++) {
        const MeshCoreKnownChannel& e = kMeshCoreKnownChannels[i];
        const std::string n = e.name;
        CHECK(n.size() >= 2 && n[0] == '#', "entry %d '%s' is not a hashtag channel", i, e.name);
        CHECK(seen.insert(std::string(e.country) + n).second, "entry %d '%s' repeats in %s", i, e.name, e.country);
        Channel c;
        std::string why;
        CHECK(makeChannel(n, "", c, &why), "entry %d '%s' refused: %s", i, e.name, why.c_str());
    }
    const auto countries = meshCoreKnownCountries();
    CHECK(countries.size() > 5, "countries %zu", countries.size());
    const auto first = meshCoreKnownChannels(countries.front(), "");
    CHECK(!first.empty(), "country has no entries");
    for (const auto* e : first) CHECK(countries.front() == e->country, "country filter leaks %s", e->country);
    const auto byName = meshCoreKnownChannels("", first.front()->name);
    CHECK(!byName.empty(), "name filter finds nothing");
    CHECK(meshCoreKnownChannels("", "NO-SUCH-CHANNEL-QQQ").empty(), "nonsense filter matched");
    printf(fails ? "%d failure(s)\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
