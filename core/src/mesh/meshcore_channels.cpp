// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/mesh/meshcore_channels.h"

#include <algorithm>
#include <cctype>

namespace dect2 {

namespace {
std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
}  // namespace

std::vector<const MeshCoreKnownChannel*> meshCoreKnownChannels(const std::string& country, const std::string& filter) {
    std::vector<const MeshCoreKnownChannel*> out;
    const std::string f = lower(filter);
    for (int i = 0; i < kMeshCoreKnownChannelCount; i++) {
        const MeshCoreKnownChannel& e = kMeshCoreKnownChannels[i];
        if (!country.empty() && country != e.country) continue;
        if (!f.empty() && lower(e.name).find(f) == std::string::npos && lower(e.description).find(f) == std::string::npos) continue;
        out.push_back(&e);
    }
    return out;
}

std::vector<std::string> meshCoreKnownCountries() {
    std::vector<std::string> v;
    for (int i = 0; i < kMeshCoreKnownChannelCount; i++) v.push_back(kMeshCoreKnownChannels[i].country);
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

}  // namespace dect2
