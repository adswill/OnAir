// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The fallback sound backend for Windows and Linux: miniaudio (ALSA / PulseAudio / PipeWire on Linux, WASAPI on Windows), used when our own
// backend (audioout_native.cpp) cannot open the sound device, or when DECT2_AUDIO=miniaudio is set. If no sound device can be opened (a
// headless machine, CI), a null device with correct timing is used so that playback and A/V sync still behave.
#include "audioout_impl.h"
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/threading.h>
#endif

namespace dect2 {

namespace {
struct Backend {
    ma_context ctx{};
    ma_device dev{};
    bool haveCtx = false, haveDev = false;
};

void dataCb(ma_device* d, void* out, const void*, ma_uint32 frames) {
    static_cast<AudioOut::Impl*>(d->pUserData)->render(static_cast<float*>(out), frames);
}

bool open(Backend* b, AudioOut::Impl* I, int rate, const ma_backend* backends, ma_uint32 nBackends) {
    ma_context_config cc = ma_context_config_init();
    if (ma_context_init(backends, nBackends, &cc, &b->ctx) != MA_SUCCESS) return false;
    b->haveCtx = true;
    ma_device_config dc = ma_device_config_init(ma_device_type_playback);
    dc.playback.format = ma_format_f32;
    dc.playback.channels = (ma_uint32)I->channels;   // miniaudio's default map for 6 / 8 is the WAVE order AudioOut uses
    dc.sampleRate = (ma_uint32)rate;
#ifdef __ANDROID__
    // Android (AAudio): the default asks for a low-latency stream with ~10 ms periods, which a phone under DSP load cannot keep filled (crackling).
    // A radio does not need low latency: big periods, and the media usage so that the system does not treat it as a game or a call.
    dc.performanceProfile = ma_performance_profile_conservative;
    dc.aaudio.usage = ma_aaudio_usage_media;
    dc.aaudio.contentType = ma_aaudio_content_type_music;
    dc.aaudio.noAutoStartAfterReroute = MA_FALSE;
#endif
    ma_device_id chosen{};
    if (!I->device.empty()) {   // a named output device; not found: the default
        ma_device_info* pb = nullptr; ma_uint32 npb = 0;
        if (ma_context_get_devices(&b->ctx, &pb, &npb, nullptr, nullptr) == MA_SUCCESS)
            for (ma_uint32 i = 0; i < npb; i++) if (I->device == pb[i].name) { chosen = pb[i].id; dc.playback.pDeviceID = &chosen; break; }
    }
    dc.dataCallback = dataCb;
    dc.pUserData = I;
    if (ma_device_init(&b->ctx, &dc, &b->dev) != MA_SUCCESS) return false;
    b->haveDev = true;
    return ma_device_start(&b->dev) == MA_SUCCESS;
}

void close(Backend* b) {
    if (b->haveDev) ma_device_uninit(&b->dev);
    if (b->haveCtx) ma_context_uninit(&b->ctx);
    b->haveDev = b->haveCtx = false;
}
}

std::vector<std::string> audioListOutputs() {
#ifdef __EMSCRIPTEN__
    return {"Browser audio"};   // the browser has one output: the Web Audio context miniaudio makes
#endif
    std::vector<std::string> v;
    ma_context ctx;
    if (ma_context_init(nullptr, 0, nullptr, &ctx) != MA_SUCCESS) return v;
    ma_device_info* pb = nullptr; ma_uint32 npb = 0;
    if (ma_context_get_devices(&ctx, &pb, &npb, nullptr, nullptr) == MA_SUCCESS) for (ma_uint32 i = 0; i < npb; i++) v.push_back(pb[i].name);
    ma_context_uninit(&ctx);
    return v;
}

bool audioMiniaudioStart(AudioOut::Impl* I, int rate) {
    auto* b = new Backend;
    if (!open(b, I, rate, nullptr, 0)) {
        close(b);
        *b = Backend{};
#ifdef __EMSCRIPTEN__
        delete b; return false;   // the browser has no null device (miniaudio: a background thread the browser lacks)
#endif
        const ma_backend nullOnly[] = {ma_backend_null};
        if (!open(b, I, rate, nullOnly, 1)) { close(b); delete b; return false; }
    }
    I->backend = b;
    return true;
}

void audioMiniaudioStop(AudioOut::Impl* I) {
    auto* b = static_cast<Backend*>(I->backend);
    if (!b) return;
    close(b);
    delete b;
    I->backend = nullptr;
}


#ifdef __EMSCRIPTEN__
// The browser (Emscripten): one Web Audio output through miniaudio's Web Audio backend, in its ScriptProcessorNode form (the callback runs on
// the main thread; no AudioWorklet, so no -sASYNCIFY / -sWASM_WORKERS). Browsers keep an AudioContext suspended until a user gesture.
namespace {
Backend* gWebBackend = nullptr;   // the running browser output, for onair_audio_resume()
}

int audioDeviceChannels(const std::string&) { return 0; }   // unknown: the browser does not say

bool audioBackendStart(AudioOut::Impl* I, int rate) {
    if (!emscripten_is_main_runtime_thread()) return false;   // the AudioContext is made on the main thread (a worker has no window)
    static bool registered = false;
    if (!registered) {   // the page's user-gesture hook
        registered = true;
        EM_ASM({ window.onairUserGesture = () => Module._onair_audio_resume(); });
    }
    if (!audioMiniaudioStart(I, rate)) return false;
    gWebBackend = static_cast<Backend*>(I->backend);
    I->backendKind = 2;
    return true;
}

void audioBackendStop(AudioOut::Impl* I) {
    gWebBackend = nullptr;
    audioMiniaudioStop(I);
    I->backendKind = 0;
}

// Called by the page from window.onairUserGesture (a click or key press): resumes the browser's AudioContext of the running output.
extern "C" EMSCRIPTEN_KEEPALIVE void onair_audio_resume() {
    Backend* b = gWebBackend;
    if (!b || !b->haveDev) return;
    EM_ASM({ var d = window.miniaudio && window.miniaudio.get_device_by_index($0); if (d && d.webaudio && d.webaudio.state !== 'running') d.webaudio.resume(); }, b->dev.webaudio.deviceIndex);
}
#endif

} // namespace dect2
