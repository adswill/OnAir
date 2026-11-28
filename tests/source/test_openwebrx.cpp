// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The pure pieces of the OpenWebRX source (source_openwebrx.cpp): the IMA ADPCM decoder against a vector computed with a separate python implementation of
// standard IMA ADPCM, the JSON number/string finder, the client's message texts, and the network radio list entry. No real server was used.
#include "../../core/src/source/openwebrx_proto.h"
#include "dect2/net/netradio.h"
#include <cstdio>
#include <string>
#include <vector>

using namespace dect2;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main() {
    // sync block: step index 10, predictor 100, then 12 bytes = 24 nibbles (low nibble first)
    const int nib[24] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 7, 7, 7, 7, 15, 15, 0, 0};
    const std::vector<int16_t> want = {102, 108, 118, 129, 143, 165, 201, 277, 266, 236, 191, 134, 67, -33, -206, -561, 204, 1846, 5366, 12914, -3266, -32768, -28673, -24949};
    std::vector<unsigned char> frame = {'S', 'Y', 'N', 'C', 10, 0, 100, 0};
    for (int i = 0; i < 24; i += 2) frame.push_back((unsigned char)(nib[i] | nib[i + 1] << 4));
    owrx::ImaAdpcm a;
    std::vector<int16_t> got;
    a.decode(frame.data(), frame.size(), got);
    CHECK(got == want);
    // the same bytes in odd pieces give the same samples (a frame boundary can fall anywhere)
    owrx::ImaAdpcm b;
    std::vector<int16_t> got2;
    for (size_t i = 0; i < frame.size(); i += 3) b.decode(frame.data() + i, std::min<size_t>(3, frame.size() - i), got2);
    CHECK(got2 == want);
    // bytes before a sync word are skipped
    owrx::ImaAdpcm c;
    std::vector<int16_t> got3;
    std::vector<unsigned char> junk = {1, 2, 'S', 'S', 3};
    junk.insert(junk.end(), frame.begin(), frame.end());
    c.decode(junk.data(), junk.size(), got3);
    CHECK(got3 == want);

    const std::string cfg = "{\"type\":\"config\",\"value\":{\"center_freq\": 14100000, \"samp_rate\":2400000.0,\"audio_compression\":\"adpcm\",\"start_mod\":\"usb\"}}";
    double v = 0;
    std::string s;
    CHECK(owrx::jsonNumber(cfg, "center_freq", v) && v == 14100000.0);
    CHECK(owrx::jsonNumber(cfg, "samp_rate", v) && v == 2400000.0);
    CHECK(owrx::jsonString(cfg, "audio_compression", s) && s == "adpcm");
    CHECK(!owrx::jsonNumber(cfg, "missing", v));
    CHECK(!owrx::jsonNumber(cfg, "type", v));   // a string, not a number
    CHECK(!owrx::jsonString(cfg, "center_freq", s));
    CHECK(owrx::jsonNumber("{\"center_freq\":-5e3}", "center_freq", v) && v == -5000.0);

    CHECK(owrx::helloText() == "SERVER DE CLIENT client=onair type=receiver");
    CHECK(owrx::connPropsText() == "{\"type\":\"connectionproperties\",\"params\":{\"output_rate\":12000,\"hd_output_rate\":12000}}");
    CHECK(owrx::startText() == "{\"type\":\"dspcontrol\",\"action\":\"start\"}");
    CHECK(owrx::paramsText(100, 3100, -2500, "usb") == "{\"type\":\"dspcontrol\",\"params\":{\"low_cut\":100,\"high_cut\":3100,\"offset_freq\":-2500,\"mod\":\"usb\"}}");

    const auto list = netRadiosFromString("openwebrx,sdr.example.org,0,/ws2/");
    CHECK(list.size() == 1 && list[0].type == NetRadio::OpenWebRx && list[0].remote == "/ws2/");
    CHECK(netRadioDefaultPort(NetRadio::OpenWebRx) == 8073);
    CHECK(std::string(netRadioTypeName(NetRadio::OpenWebRx)) == "Web SDR: OpenWebRX");
    CHECK(netRadiosToString(list) == "openwebrx,sdr.example.org,0,/ws2/" || netRadiosToString(list) == "openwebrx,sdr.example.org,8073,/ws2/");

    if (fails) return 1;
    printf("openwebrx: ok\n");
    return 0;
}
