// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Bluetooth LE advertising data that used to be dropped: AD types without a confirmed layout, manufacturer payloads and service data
// without a decoder. They are shown as raw bytes under the name of the field, vendor or service (ble_proto.cpp).
#include "dect2/ble/ble_proto.h"
#include <string>
#include <vector>
using namespace dect2;
using namespace dect2::ble;
#include "../common/test_util.h"

static bool has(const std::string& s, const char* x) { return s.find(x) != std::string::npos; }

static Adv decode(const AdBuilder& ab) {
    Adv o;
    parseAd(ab.b.data(), ab.b.size(), o);
    return o;
}

int main() {
    {   // Advertising Interval (0x1A), two bytes
        AdBuilder ab; ab.add(0x1A, {0x20, 0x00});
        Adv o = decode(ab);
        CHECK(has(o.beacon, "Advertising Interval (0x1A): 2000"), "0x1A: %s", o.beacon.c_str());
    }
    {   // LE Bluetooth Device Address (0x1B): six address bytes and the address type byte
        AdBuilder ab; ab.add(0x1B, {0x56, 0x34, 0x12, 0xEE, 0xFF, 0xC0, 0x00});
        Adv o = decode(ab);
        CHECK(has(o.beacon, "LE Bluetooth Device Address (0x1B): 563412EEFFC000"), "0x1B: %s", o.beacon.c_str());
    }
    {   // Peripheral Connection Interval Range (0x12): shown as raw bytes
        AdBuilder ab; ab.add(0x12, {0x06, 0x00, 0x40, 0x00});
        Adv o = decode(ab);
        CHECK(has(o.beacon, "Peripheral Connection Interval Range (0x12): 06004000"), "0x12: %s", o.beacon.c_str());
    }
    {   // Service data of a 16-bit UUID with no decoder (0xFE95 is Xiaomi): the bytes as hex
        AdBuilder ab; ab.serviceData16(0xFE95, {0xAA, 0xBB});
        Adv o = decode(ab);
        CHECK(has(o.beacon, "Xiaomi (0xFE95) data: AABB"), "FE95: %s", o.beacon.c_str());
    }
    {   // Manufacturer data of a company with no decoder (Microsoft, 0x0006): the bytes as hex under the vendor name
        AdBuilder ab; ab.mfr(0x0006, {0x03, 0x00, 0x80});
        Adv o = decode(ab);
        CHECK(o.vendor == "Microsoft" && has(o.beacon, "Microsoft data: 030080"), "Swift Pair: %s / %s", o.vendor.c_str(), o.beacon.c_str());
    }
    {   // Apple AirPods / Beats (type 0x07): no confirmed layout, so the payload is shown as hex
        AdBuilder ab; ab.mfr(0x004C, {0x07, 0x19, 0x01, 0x02});
        Adv o = decode(ab);
        CHECK(o.vendor == "Apple: AirPods / Beats" && has(o.beacon, "Apple: AirPods / Beats data: 07190102"), "AirPods: %s / %s", o.vendor.c_str(), o.beacon.c_str());
    }
    return testSummary("ble gap");
}
