// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// C bridge for the iPhone app, modelled on android/native/src/jni_onair.cpp (same engine calls, no JNI).
#include "onair_bridge.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "dect2/audio/audio_ios.h"
#include "dect2/engine/engine.h"
#include "dect2/engine/mode_registry.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/fm/fm_rx.h"
#include "dect2/general/general_rx.h"
#include "dect2/net/netradio.h"
#include "results_json.h"

namespace dect2 { void applySubMode(Engine& e, const SubMode* s); }
using namespace dect2;

namespace {
enum Source { kSynth = 0, kRtlTcp = 2, kSpyServer = 3 };

struct Bridge {
    Engine eng;
    std::mutex mu;
    TuneSettings tune;
    DeviceInfo dev;
    FileOptions file;
    int std = 7;
    int source = kSynth;
    const SubMode* sub = nullptr;
    uint64_t specSeq = 0, rxSeq = 0;
    std::string err;
};
Bridge* gB = nullptr;

void applyTuning(Bridge& b) {
    TuneSettings& t = b.tune;
    t.synth.atsc = b.std == 3;
    t.synth.dab = b.std == 4;
    t.synth.mode = b.std >= 4 ? b.std : 0;
    t.basebandFilterHz = 0;
    if (b.std == 7) {
        t.bandwidthMhz = 0.25;
        t.sampleRate = b.source == kSynth ? 4e6 : 2.4e6;
    } else if (const ModeTuning* mt = modeTuning(b.std)) {
        t.bandwidthMhz = mt->bandwidthMhz; t.sampleRate = mt->sampleRate; t.basebandFilterHz = mt->basebandHz;
        if (b.source != kSynth && mt->minSampleRate <= 2.56e6 && t.sampleRate > 2.56e6) t.sampleRate = 2.4e6;
        if (b.sub) applySubModeSynth(t.synth, *b.sub);
    }
}

const char* start(int kind, const std::string& host, int port, double hz) {
    if (!gB) return "not initialised";
    Bridge& b = *gB;
    std::lock_guard<std::mutex> lk(b.mu);
    if (b.eng.running()) b.eng.stop();
    b.source = kind;
    b.dev = DeviceInfo();
    if (kind == kRtlTcp || kind == kSpyServer) {
        NetRadio r; r.type = kind == kRtlTcp ? NetRadio::RtlTcp : NetRadio::SpyServer; r.host = host; r.port = port;
        auto v = netRadioDevices({r});
        if (v.empty()) { b.err = "no radio at " + host; return b.err.c_str(); }
        b.dev = v[0];
    } else {
        b.dev.kind = DeviceInfo::Synthetic;
        b.dev.name = "Test signal";
    }
    b.tune.centerHz = hz;
    b.tune.gainDb = b.dev.isGeneric() ? std::max(0.0, std::min((double)b.dev.gainMaxDb, 30.0)) : 0;
    applyTuning(b);
    b.file = FileOptions();
    b.eng.setStandard(b.std);
    applySubMode(b.eng, b.sub);
    b.specSeq = 0; b.rxSeq = 0;
    const bool ok = b.eng.start(b.dev, b.tune, b.file);
    b.err = ok ? "" : (b.eng.sourceNote().empty() ? "could not start the source" : b.eng.sourceNote());
    return ok ? nullptr : b.err.c_str();
}
}  // namespace

extern "C" {

int onair_init(const char* resultsDir) {
    if (gB) return 1;
    gB = new Bridge();
    gB->eng.setSpectrumEnabled(true);
    if (resultsDir && *resultsDir) gB->eng.setResultsDir(resultsDir);
    return 1;
}

int onair_set_mode(const char* modeId) {
    if (!gB || !modeId) return 0;
    Bridge& b = *gB;
    std::lock_guard<std::mutex> lk(b.mu);
    const std::string id = modeId;
    if (id == "fm") { b.sub = nullptr; b.std = 7; }
    else {
        const SubMode* s = subModeById(id);
        if (!s) return 0;
        b.sub = s; b.std = s->stdMode;
    }
    b.eng.setStandard(b.std);
    applySubMode(b.eng, b.sub);
    return 1;
}

const char* onair_start_synthetic(double hz) { return start(kSynth, "", 0, hz); }
const char* onair_start_rtltcp(const char* host, int port, double hz) { return start(kRtlTcp, host ? host : "", port, hz); }
const char* onair_start_spyserver(const char* host, int port, double hz) { return start(kSpyServer, host ? host : "", port, hz); }

void onair_stop(void) {
    if (!gB) return;
    std::lock_guard<std::mutex> lk(gB->mu);
    gB->eng.stop();
}
int onair_running(void) { return gB && gB->eng.running() ? 1 : 0; }

void onair_tune(double hz) {
    if (!gB) return;
    Bridge& b = *gB;
    std::lock_guard<std::mutex> lk(b.mu);
    b.tune.centerHz = hz;
    if (b.eng.running()) b.eng.retune(b.tune);
}

int onair_spectrum(float* out, int n, double* meta) {
    if (!gB || !out || n <= 0) return 0;
    Bridge& b = *gB;
    SpectrumFrame f;
    if (!b.eng.latestSpectrum(f, b.specSeq)) return 0;
    b.specSeq = f.seq;
    const size_t N = f.dbfs.size(), m = (size_t)n;
    if (N == 0) return 0;
    for (size_t i = 0; i < m; i++) {
        const size_t a = i * N / m, c = std::max(a + 1, (i + 1) * N / m);
        float mx = f.dbfs[a];
        for (size_t k = a + 1; k < c && k < N; k++) mx = std::max(mx, f.dbfs[k]);
        out[i] = mx;
    }
    if (meta) { meta[0] = b.eng.captureCentreHz(); meta[1] = b.eng.sampleRate(); meta[2] = f.stats.rmsDbfs; meta[3] = f.stats.clipFraction; }
    return 1;
}

char* onair_telemetry_json(void) {
    if (!gB) return nullptr;
    Bridge& b = *gB;
    RxTelemetry rx;
    if (!b.eng.latestRx(rx, b.rxSeq)) return nullptr;
    b.rxSeq = rx.seq;
    const SampleLoss loss = b.eng.sampleLoss();
    const std::string s = onair::resultsJson(rx, b.eng.running(), nullptr, &loss, -1);
    return strdup(s.c_str());
}
void onair_free(char* p) { free(p); }

void onair_set_volume(float v, int mute) {
    if (!gB) return;
    gB->eng.fm().setVolume(v); gB->eng.fm().setMuted(mute != 0);
    gB->eng.general().setVolume(v); gB->eng.general().setMuted(mute != 0);
}

int onair_audio_pull(float* out, uint32_t frames, int channels) { return dect2_ios_audio_pull(out, frames, channels); }

}  // extern "C"
