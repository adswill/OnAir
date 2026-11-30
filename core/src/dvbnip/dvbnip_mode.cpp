// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP as an engine mode: the tuning (the DVB-S/S2 bands and rates) and the test signal the synthetic source plays.
#include "dect2/dvbnip/dvbnip_gen.h"
#include "dect2/dvbnip/dvbnip_rx.h"
#include "dect2/dvbs/dvbs_gen.h"
#include <algorithm>

namespace dect2 {

ModeTuning dvbnipTuning() {
    ModeTuning t = dvbsTuning();
    t.stdMode = 906; t.id = "dvbnip"; t.name = "DVB-NIP";
    return t;
}

namespace {
class DvbNipSynth : public ModeSynth {
public:
    DvbNipSynth(const SynthConfig& cfg, double fs)
        : car_(dvbnip::carouselDatagrams(dvbnip::makeTestStream(), dvbnip::AlcParams(), dvbnip::AlcParams()), dvbnip::GseKind::Lite) {
        dvbs::DvbsSignalConfig c = dvbnip::nipSignalConfig(dvbnip::GseKind::Lite, fs, cfg.snrDb);
        c.tx.symbolRate = std::min(c.tx.symbolRate, fs / (1.3 * 1.35));
        c.cfoHz = cfg.cfoHz;
        c.tx.gseField = car_.field();
        sig_ = std::make_unique<dvbs::DvbsSignal>(c);
        fs_ = fs;
    }
    double sampleRate() const override { return fs_; }
    void generate(cf32* out, size_t n) override { sig_->generate(out, n); }
private:
    dvbnip::NipCarousel car_;
    std::unique_ptr<dvbs::DvbsSignal> sig_;
    double fs_ = 0;
};
} // namespace

std::unique_ptr<ModeSynth> makeDvbNipSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate < 2e6) return nullptr;
    return std::make_unique<DvbNipSynth>(cfg, sampleRate);
}

} // namespace dect2
