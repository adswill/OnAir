// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Yaesu Fusion through the whole-span bank (mode 129, the receivers the app's telemetry comes from): the codec plug-in must reach the
// per-carrier receiver, or every voice frame is counted but none decoded and the call shows "no voice codec" (Discord report). A fake
// plug-in records the frames; they must equal what the generator sent.
#include "fusion_test_util.h"
#include "dect2/engine/wide_modes.h"
#include "dect2/codec/speech_codec.h"
#include <mutex>
using namespace dect2;
using namespace dect2::fusion;
#include "../common/test_util.h"
using namespace fusiontest;

struct Log { std::mutex mu; std::vector<std::vector<uint8_t>> frames; };
class FakeCodec : public codec::SpeechCodec {
public:
    explicit FakeCodec(Log* l) : l_(l) {}
    int sampleRate() const override { return 8000; }
    std::vector<int16_t> decode(const std::vector<uint8_t>& coded) override {
        std::lock_guard<std::mutex> lk(l_->mu);
        l_->frames.push_back(coded);
        return std::vector<int16_t>(160, (int16_t)1000);
    }
private:
    Log* l_;
};

int main() {
    GenParams p;
    p.dt = 2; p.commFrames = 10; p.src = "DH2ID"; p.dest = "CQCQCQ"; p.seed = 21;
    Log log;
    WideModes w;
    w.setCenterHz(145500000.0);
    w.setExtraPriors({145500000.0 + kOff});
    w.setFusionCodecFactory([&log] { return std::unique_ptr<codec::SpeechCodec>(new FakeCodec(&log)); });
    w.configure(129, kRate, 0);
    WideTuning tun; tun.cpuBudget = 0; w.setTuning(tun);
    const std::vector<cf32> x = signal({p}, 0, 25);
    for (size_t i = 0; i < x.size(); i += 4096) w.feed(129, x.data() + i, std::min<size_t>(4096, x.size() - i));
    std::vector<uint8_t> bits;
    std::vector<FrameContent> sent;
    genTransmissionBits(p, bits, &sent);
    std::vector<std::vector<uint8_t>> want;
    for (const auto& c : sent) for (const auto& v : c.voice) want.push_back(v.bytes);
    std::lock_guard<std::mutex> lk(log.mu);
    CHECK(!want.empty() && log.frames.size() >= want.size() / 2, "the bank's receiver handed %zu of %zu voice frames to the plug-in", log.frames.size(), want.size());
    size_t bad = 0;
    for (size_t i = 0; i < log.frames.size() && i < want.size(); i++) if (log.frames[i] != want[i]) bad++;
    CHECK(bad == 0, "%zu frames differ from the generator's bits", bad);
    return testSummary("test_fusion_wide_codec");
}
