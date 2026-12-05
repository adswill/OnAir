// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DRM xHE-AAC next to a packet mode data service (issues #516 #795): the audio service must be the one that plays, and its access units must
// come out of the receiver complete and in order, with the data service in the multiplex. Random bytes as access units, as in test_drm_xhe_tx.
#include "dect2/drm/drm_audio.h"
#include "dect2/drm/drm_gen.h"
#include "dect2/drm/drm_rx.h"
#include <map>
#include <vector>
using namespace dect2;
using namespace dect2::drm;

#include "../common/test_util.h"

static void run(const char* what, DrmTxConfig c, int wantShort) {
    c.audioCoding = 3; c.audioMode = 0; c.audioRateHz = 32000; c.seed = 77; c.audioXheConfig = {0x00};
    DrmTransmitter tx(c, nullptr);
    CHECK(tx.ok(), "%s: the transmitter accepts the configuration", what);
    if (!tx.ok()) return;
    std::unique_ptr<DrmAudioSource> ref = makeDrmXhePatternSource(c.seed);
    std::vector<std::vector<uint8_t>> units;
    std::map<std::vector<uint8_t>, size_t> index;
    for (size_t i = 0; i < 6000; i++) { std::vector<uint8_t> au; ref->nextAccessUnit(au); index.emplace(au, i); units.push_back(au); }
    DrmReceiver rx;
    rx.setSilent(true);
    rx.configure(tx.sampleRate());
    XheSuperFrameParser ps;
    int good = 0, inOrder = 0, bad = 0, audioFrames = 0, dataFrames = 0;
    long last = -1;
    rx.setStreamCallback([&](int stream, const uint8_t* b, int len, int, const DrmTelemetry& t) {
        if (stream != wantShort) { dataFrames++; return; }
        audioFrames++;
        (void)t;
        std::vector<XheFrame> fr;
        if (len <= 4 || !ps.parse(b, len - 4, fr)) { bad++; return; }
        for (const XheFrame& f : fr) {
            const auto it = index.find(f.au);
            if (!f.crcOk || it == index.end()) { bad++; continue; }
            good++;
            if ((long)it->second == last + 1) inOrder++;
            last = (long)it->second;
        }
    });
    std::vector<cf32> out;
    for (int i = 0; i < 16; i++) { out.clear(); tx.superFrame(out); rx.feed(out.data(), out.size()); }
    CHECK(dataFrames > 0, "%s: the data stream arrives (%d frames)", what, dataFrames);
    CHECK(good >= 20, "%s: access units came back (%d good, %d bad, %d audio frames)", what, good, bad, audioFrames);
    CHECK(inOrder >= good - 3, "%s: in order (%d of %d)", what, inOrder, good);
    DrmTelemetry t; rx.telemetry(t, 0);
    CHECK(t.serviceAudioSelected == wantShort, "%s: the audio service plays (short id %d)", what, t.serviceAudioSelected);
}

int main() {
    DrmTxConfig c;
    c.mode = 1;
    c.dataApp = 0x002;
    c.dataSource = makeDrmMotSource({}, 60, false);
    run("xHE-AAC and a data service", c, 0);
    c.dataFirst = true;
    run("xHE-AAC on service 1, data on service 0", c, 1);
    return testSummary("drm_xhe_data");
}
