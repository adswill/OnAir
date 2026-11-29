// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast LC3 sound: the SDUs of each BIS are cut into codec frames by the BASE settings and handed to liblc3; a lost SDU is concealed.
// Without the library the status says so in plain words. The library itself is replaced by a stand-in with the same three functions
// (the real one is never bundled and CI does not install it), so this checks the plumbing: frame cutting, rate, channels, concealment.
#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_lc3.h"
#include "dect2/auracast/auracast_rx.h"
#include <cmath>
#include <cstdio>
#include <string>
using namespace dect2;
#include "../common/test_util.h"

namespace {
int gPlc = 0;
unsigned fakeSize(int, int) { return 16; }
void* fakeSetup(int, int, int, void* mem) { return mem; }
// a frame is filled with its first octet / 255; a concealed one with -1
int fakeDecode(void*, const void* in, int nbytes, int fmt, void* pcm, int stride) {
    if (fmt != 3) return -1;
    const int ns = 480;
    float* o = static_cast<float*>(pcm);
    const float v = in ? static_cast<const uint8_t*>(in)[0] / 255.f : -1.f;
    if (in && nbytes != 100) return -1;
    for (int i = 0; i < ns; i++) o[i * stride] = v;
    if (!in) gPlc++;
    return in ? 0 : 1;
}

auracast::GenConfig mk(int dropPct) {
    auracast::GenConfig g;
    g.seconds = 1.0;
    auracast::BigGen& b = g.big;
    b.on = true; b.sduLen = 100; b.sduJitter = 0; b.dropPct = dropPct;
    auracast::BigInfo& i = b.info;
    i.numBis = 2; i.nse = 1; i.bn = 1; i.pto = 0; i.irc = 1; i.maxPdu = 100;
    i.isoIntervalUnits = 16;
    i.subInterval = 1200; i.bisSpacing = 1200;   // a 100 octet PDU is 880 us on the air
    i.seedAa = 0x78E52493; i.baseCrcInit = 0xA5C3; i.phy = 0;
    i.sduInterval = 20000; i.maxSdu = 100; i.framed = false;
    i.chMap = 1ull << 10 | 1ull << 11;
    return g;
}

struct Out { std::vector<float> pcm[2]; int rate = 0; int ch = 0; AuracastBroadcast bc; bool any = false; std::string status; };
Out run(const auracast::GenConfig& g) {
    AuracastReceiver rx;
    rx.configure(g.rate, g.centerHz);
    const auto cap = auracast::makeCapture(g);
    Out o;
    for (size_t i = 0; i < cap.size(); i += 4096) {
        rx.feed(cap.data() + i, std::min<size_t>(4096, cap.size() - i));
        for (int b = 1; b <= 2; b++) { int r = 0; if (rx.takeAudio(0, b, o.pcm[b - 1], r)) { o.rate = r; o.any = true; } }
    }
    const auto v = rx.broadcasts();
    if (!v.empty()) { o.bc = v[0]; o.status = v[0].audioStatus; }
    o.ch = rx.audioChannels(0, 1);
    return o;
}
}

int main() {
    // no library
    {
        auracast::lc3SetApiForTest(nullptr);
        auracast::lc3SetLibraryPath("/nonexistent/onair-test/liblc3-none");
        CHECK(!auracast::lc3Available(), "the missing library is reported");
        CHECK(auracast::lc3Status().find("install liblc3") != std::string::npos, "status: %s", auracast::lc3Status().c_str());
        const Out o = run(mk(0));
        printf("no library: status \"%s\"\n", o.status.c_str());
        CHECK(!o.any && !o.bc.audioReceived && o.bc.bigLocked, "no sound without the library, the BIG is still followed");
        CHECK(o.status.find("install liblc3") != std::string::npos && o.status.find("? help") != std::string::npos, "plain-words status: %s", o.status.c_str());
        auracast::lc3SetLibraryPath("");
    }
    // stand-in library
    auracast::Lc3Api fake; fake.decoderSize = fakeSize; fake.setupDecoder = fakeSetup; fake.decode = fakeDecode;
    auracast::lc3SetApiForTest(&fake);
    {
        gPlc = 0;
        const Out o = run(mk(0));
        printf("clean: rate %d, BIS1 %zu samples, BIS2 %zu samples, frames %llu, concealed %d\n", o.rate, o.pcm[0].size(), o.pcm[1].size(), (unsigned long long)o.bc.audioFrames, gPlc);
        CHECK(o.any && o.rate == 48000 && o.ch == 1 && o.bc.audioReceived, "sound received at the BASE sample rate, one channel");
        CHECK(o.pcm[0].size() % 480 == 0 && o.pcm[0].size() >= 40 * 480 && o.pcm[1].size() >= 40 * 480, "frames of 10 ms: %zu", o.pcm[0].size());
        bool flat = true;
        for (int b = 0; b < 2; b++) for (size_t k = 0; k + 480 <= o.pcm[b].size(); k += 480) for (size_t i = 1; i < 480; i++) if (o.pcm[b][k + i] != o.pcm[b][k]) flat = false;
        CHECK(flat, "every frame carries its own SDU");
        CHECK(o.pcm[0][0] != o.pcm[1][0] || o.pcm[0][480] != o.pcm[1][480], "the two BIS carry different audio");
        CHECK(gPlc == 0 && o.bc.audioConcealed == 0, "no concealment on a clean signal (%d)", gPlc);
        CHECK(o.status.find("LC3") != std::string::npos && o.status.find("48000") != std::string::npos, "status with sound: %s", o.status.c_str());
    }
    {
        gPlc = 0;
        const Out o = run(mk(30));
        printf("30%% PDUs lost: BIS1 %zu samples, concealed %d\n", o.pcm[0].size(), gPlc);
        CHECK(o.any && gPlc > 0 && o.bc.audioConcealed > 0, "lost SDUs are concealed (%d)", gPlc);
        size_t minus = 0;
        for (int b = 0; b < 2; b++) for (float v : o.pcm[b]) if (v < 0) minus++;
        CHECK(minus == (size_t)gPlc * 480, "every concealment call put one frame into the stream (%zu samples, %d calls)", minus, gPlc);
    }
    auracast::lc3SetApiForTest(nullptr);
    return testSummary("auracast_lc3");
}
