// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The sound backend on iOS (DECT2_IOS): no device is opened here. audioBackendStart() registers the AudioOut::Impl; the app's AVAudioEngine
// source node pulls audio through dect2_ios_audio_pull() (audio_ios.h), which calls Impl::render(). There is no sound input, no bitstream
// output and no device list: the system chooses the route.
#include "audioout_impl.h"
#include "audioin_impl.h"
#include "bitstream_out.h"
#include "dect2/audio/audio_ios.h"
#include <atomic>
#include <cstring>

namespace dect2 {

namespace {
std::atomic<AudioOut::Impl*> g_active{nullptr};
std::atomic<int> g_pulling{0};   // pulls in progress: stop waits for them before the Impl may go away
}

std::vector<std::string> audioListOutputs() { return {}; }
int audioDeviceChannels(const std::string&) { return 0; }

bool audioBackendStart(AudioOut::Impl* I, int) {
    I->backendKind = 1;
    g_active.store(I);
    return true;
}

void audioBackendStop(AudioOut::Impl* I) {
    AudioOut::Impl* want = I;
    g_active.compare_exchange_strong(want, nullptr);
    while (g_pulling.load() != 0) {}   // a render callback in flight is a few milliseconds at most
    I->backendKind = 0;
}

bool audioMiniaudioStart(AudioOut::Impl*, int) { return false; }
void audioMiniaudioStop(AudioOut::Impl*) {}

bool audioInMicStart(AudioIn::Impl*, int, const std::string&, std::string& err) { err = "the microphone is not available in this build"; return false; }
void audioInMicStop(AudioIn::Impl*) {}
std::vector<AudioInputDevice> audioInListMic() { return {}; }

std::unique_ptr<BitstreamDevice> bitstreamOpen(const std::string&, int, int, std::string& err) {
    err = "bitstream output is not available on iOS";
    return nullptr;
}

} // namespace dect2

extern "C" int dect2_ios_audio_pull(float* out, uint32_t frames, int channels) {
    using namespace dect2;
    g_pulling.fetch_add(1);
    AudioOut::Impl* I = g_active.load();
    int ch = 0;
    if (I && I->channels == channels) {
        I->render(out, frames);
        ch = I->channels;
    } else {
        std::memset(out, 0, sizeof(float) * (size_t)frames * (size_t)(channels > 0 ? channels : 0));
    }
    g_pulling.fetch_sub(1);
    return ch;
}
