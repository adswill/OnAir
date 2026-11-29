// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE engine test signal: one generated frame (colour test picture), FM modulated at the engine rate, played round and round.
#include "dect2/muse/muse_gen.h"
#include "dect2/source/source.h"
#include <cmath>
#include <random>

namespace dect2 {

namespace {
class MuseSynth : public ModeSynth {
public:
    MuseSynth(const SynthConfig& cfg, double rate) : rate_(rate), rng_(5), nd_(0.f, 1.f) {
        using namespace muse;
        const MuseFrameOut fr = museGenerateFrame(museTestPicture());
        std::vector<float> bb3;
        bb3.reserve(fr.baseband.size() * 3);
        for (int k = 0; k < 3; k++) bb3.insert(bb3.end(), fr.baseband.begin(), fr.baseband.end());
        const std::vector<std::complex<float>> w = museFmIq(bb3, rate, 1.9e6, cfg.cfoHz);
        const size_t period = (size_t)std::llround((double)fr.baseband.size() * rate / kPixelHz);
        const size_t from = (w.size() - period) / 2;
        loop_.assign(w.begin() + (long)from, w.begin() + (long)(from + period));
        if (cfg.snrDb > -100) sigma_ = (float)std::sqrt(0.5 * rate / (20e6 * std::pow(10.0, cfg.snrDb / 10.0)));
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        for (size_t i = 0; i < n; i++) {
            cf32 v = loop_[pos_];
            if (++pos_ == loop_.size()) pos_ = 0;
            if (sigma_ > 0.f) { const float re = nd_(rng_) * sigma_; v += cf32(re, nd_(rng_) * sigma_); }
            out[i] = v * 0.5f;
        }
    }
private:
    double rate_;
    std::vector<cf32> loop_;
    size_t pos_ = 0;
    float sigma_ = 0.f;
    std::mt19937 rng_;
    std::normal_distribution<float> nd_;
};
} // namespace

std::unique_ptr<ModeSynth> makeMuseSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate < 20e6) return nullptr;
    return std::make_unique<MuseSynth>(cfg, sampleRate);
}

} // namespace dect2
