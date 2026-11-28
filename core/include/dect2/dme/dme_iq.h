// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DME pulse pairs and ident from complex IQ (the engine's path; dme_rx.h keeps the envelope detector for TACAN and the level).
// Pairs: the IQ is summed down to about 1.25 MS/s and passed through a filter matched to the 3.5 us pulse (Gaussian, 1.5 us sigma;
// a cos2 pulse of the same width loses little). The pair statistic is |a|^2 + |b|^2 of the filter output at the two pulses (12 us apart
// for X, 30 / 36 us for Y), non-coherent so the carrier phase and a carrier offset of tens of kHz do not matter, over a running noise
// estimate (CFAR). Both pulses must be there (neither far below the other), the strongest point within 15 us is a candidate. The pair
// decision uses the amplitude form (|a| + |b|)^2 / 2, which favours two equal pulses over one strong pulse and noise. A candidate is a
// pair when that is over the threshold, clearly stronger than the two candidates that share one of its pulses (a pulse of a pair with
// the noise 12 / 30 / 36 us away), and no stronger pair lies within 40 us of it. The threshold follows the beacon: a fraction of the
// median statistic of the pairs found (strong signals need no low threshold), and a weak pair counts only when another pair was found
// in the last 0.25 s (a lone noise hit is not a beacon).
// Ident: every local maximum of the pair statistic above a low threshold is folded at the 1350 pairs/s period (740.7 us): while the
// ident is keyed its pairs pile up in one phase bin even when most of them are below the pair threshold. Key-down is that bin's count
// over the last 20 ms; dot and dash are told apart by a dot length that follows the beacon (0.1 - 0.16 s).
#pragma once
#include "dect2/dme/dme_rx.h"
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace dect2::dme {

class IqDetector {
public:
    void configure(double sampleRate);
    void reset();
    void feed(const std::complex<float>* x, size_t n);

    // detector settings (the defaults are the tuned ones)
    double pairK = 18.0;       // pair statistic over the noise of one filter output
    double minK = 1.0;         // each pulse at least this over the noise ...
    double minRatio = 0.12;    // ... and at least this fraction of the other pulse
    double identK = 7.0;       // candidates for the ident fold
    double marginK = 3.0;      // a pair must beat the candidates sharing one of its pulses by this
    double sureK = 22.0;       // a pair this strong needs no other pair near it ...
    double supportSec = 0.25;  // ... a weaker one needs another pair within this time before it
    double adaptFrac = 0.42;   // the threshold rises to this fraction of the median pair statistic ...
    double adaptMaxK = 24.0;   // ... up to this

    std::function<void(double)> pairCb;   // time (s) of the first pulse of every pair

    Channel channel = Channel::None;
    double pairRatePps = 0;
    int pairsX = 0, pairsY = 0, pairsYInterrogation = 0;
    bool identKeyed = false;
    std::string ident;
    double timeSec() const { return (double)outCount_ * dec_ / (fs_ > 0 ? fs_ : 1.0); }

private:
    void sample(std::complex<float> y);
    double extraK(int c) const;
    void candidate(int64_t idx, double z, double a, double b, int ch);
    void emit();
    void decide(double now);
    void tick();
    void element(double dur);
    void letter();

    double fs_ = 0, fo_ = 0;    // input and filter output rate
    int dec_ = 1;
    std::vector<float> taps_;
    std::vector<std::complex<float>> hist_;   // last taps_ inputs at the output rate (doubled ring)
    size_t hpos_ = 0;
    std::complex<float> acc_{0, 0};
    int accN_ = 0;
    int64_t outCount_ = 0;
    double delaySec_ = 0;
    std::vector<float> pw_;   // |y|^2 ring
    int sp_[3] = {0, 0, 0};
    double noise_ = 0;
    double alpha_ = 0;
    int64_t warm_ = 0;
    // local maximum
    bool pend_ = false;
    int64_t pIdx_ = 0;
    double pZ_ = 0, pA_ = 0, pB_ = 0;
    int pCh_ = 0;
    int64_t win_ = 0;
    struct Cand { double t, z; int ch; bool pair, done; };
    double lmed_ = 0;          // log of the running median pair statistic
    double lastSup_ = -1e9;    // time of the last pair (support for weak pairs)
    std::deque<Cand> nms_;   // candidates with the pair shape, for the 40 us suppression
    std::deque<std::pair<double, Channel>> recent_;
    // ident fold
    static constexpr int kBins = 370;
    std::vector<int> bins_;
    std::deque<std::pair<double, int>> folded_;
    int64_t tickN_ = 0, nextTick_ = 0;
    double onSec_ = 0, offSec_ = 0, dot_ = 0.125;
    bool wordDone_ = true;
    std::string code_;
};

} // namespace dect2::dme
