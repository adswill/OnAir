// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DME pairs and ident from IQ: matched filter, non-coherent pair statistic over a running noise floor, ident by folding at the
// 1350 pairs/s period. See dme_iq.h.
#include "dect2/dme/dme_iq.h"

#include <algorithm>
#include <cmath>

namespace dect2::dme {

namespace {
constexpr int kRing = 128;              // |y|^2 history (output samples); holds the 36 us spacing and the 15 us peak window
constexpr double kNoiseTau = 0.05;      // noise floor time constant, s
constexpr double kFoldSec = 0.02;       // the ident fold counts the last 20 ms
constexpr double kTickSec = 0.001;
constexpr size_t kIdentMax = 40;
constexpr double kNmsSec = 40e-6;       // a pair suppresses the weaker candidates this close to it
} // namespace

void IqDetector::configure(double sampleRate) {
    fs_ = sampleRate;
    dec_ = std::max(1, (int)std::floor(fs_ / 1.2e6));
    fo_ = fs_ / dec_;
    const double sig = 1.5e-6 * fo_;
    const int h = std::max(1, (int)std::ceil(2.7 * sig));
    taps_.assign((size_t)(2 * h + 1), 0.f);
    for (int k = -h; k <= h; k++) taps_[(size_t)(k + h)] = (float)std::exp(-(double)k * k / (2 * sig * sig));
    delaySec_ = (double)h * dec_ / fs_ - (dec_ - 1) / (2.0 * fs_);
    const double us[3] = {kSpacingXUs, kSpacingYUs, kSpacingYInterrogationUs};
    for (int c = 0; c < 3; c++) sp_[c] = (int)std::lround(us[c] * 1e-6 * fo_);
    alpha_ = 1.0 / (kNoiseTau * fo_);
    win_ = (int64_t)std::lround(15e-6 * fo_);
    reset();
}

void IqDetector::reset() {
    hist_.assign(taps_.size() * 2, std::complex<float>(0, 0));
    hpos_ = 0;
    acc_ = {0, 0};
    accN_ = 0;
    outCount_ = 0;
    pw_.assign(kRing, 0.f);
    noise_ = 0;
    warm_ = (int64_t)(0.002 * fo_) + (int64_t)taps_.size();
    pend_ = false;
    nms_.clear();
    lmed_ = 0;
    lastSup_ = -1e9;
    recent_.clear();
    bins_.assign(kBins, 0);
    folded_.clear();
    tickN_ = (int64_t)std::max(1.0, std::round(kTickSec * fo_));
    nextTick_ = tickN_;
    onSec_ = offSec_ = 0;
    dot_ = 0.125;
    wordDone_ = true;
    code_.clear();
    channel = Channel::None;
    pairRatePps = 0;
    pairsX = pairsY = pairsYInterrogation = 0;
    identKeyed = false;
    ident.clear();
}

void IqDetector::feed(const std::complex<float>* x, size_t n) {
    if (fs_ <= 0) return;
    for (size_t k = 0; k < n; k++) {
        acc_ += x[k];
        if (++accN_ < dec_) continue;
        sample(acc_);
        acc_ = {0, 0};
        accN_ = 0;
    }
}

void IqDetector::sample(std::complex<float> v) {
    const size_t L = taps_.size();
    hpos_ = hpos_ + 1 == L ? 0 : hpos_ + 1;
    hist_[hpos_] = hist_[hpos_ + L] = v;
    const std::complex<float>* w = hist_.data() + hpos_ + 1;
    float re = 0, im = 0;
    for (size_t k = 0; k < L; k++) { re += taps_[k] * w[k].real(); im += taps_[k] * w[k].imag(); }
    const float p = re * re + im * im;
    const int64_t m = outCount_++;
    pw_[(size_t)(m & (kRing - 1))] = p;
    if (m < warm_) {   // the first 2 ms: the noise floor is the plain mean
        noise_ += (p - noise_) / (double)(m + 1);
        return;
    }
    if (p < 6.0 * noise_) noise_ += alpha_ * (p - noise_);   // pulses do not lift the floor
    const int64_t i = m - sp_[2];                             // first pulse of the pair; the 36 us one ends now
    if (pend_ && i - pIdx_ > win_) emit();
    if (noise_ > 0) {
        const double a = pw_[(size_t)(i & (kRing - 1))];
        double best = 0, bb = 0;
        int bc = 0;
        for (int c = 0; c < 3; c++) {
            const double b = pw_[(size_t)((i + sp_[c]) & (kRing - 1))];
            const double z = (a + b) / noise_ - extraK(c);
            if (z > best) { best = z; bb = b; bc = c; }
        }
        if (best >= identK) candidate(i, best, a / noise_, bb / noise_, bc);
    }
    if (m >= nextTick_) { nextTick_ += tickN_; tick(); }
}

// the channel the beacon is on keeps the plain threshold; the others need a little more (fewer false pairs)
double IqDetector::extraK(int c) const {
    return channel == Channel::None ? (c ? 3.0 : 0.0) : ((c == 0) == (channel == Channel::X) ? 0.0 : 3.0);
}

void IqDetector::candidate(int64_t idx, double z, double a, double b, int ch) {
    if (pend_ && idx - pIdx_ <= win_) {
        if (z <= pZ_) return;
    } else if (pend_) emit();
    pend_ = true;
    pIdx_ = idx; pZ_ = z; pA_ = a; pB_ = b; pCh_ = ch;
}

void IqDetector::emit() {
    pend_ = false;
    auto S = [&](int64_t k) { return (double)pw_[(size_t)(k & (kRing - 1))] + pw_[(size_t)((k + sp_[pCh_]) & (kRing - 1))]; };
    const double sm = S(pIdx_ - 1), s0 = S(pIdx_), sp = S(pIdx_ + 1);
    const double den = sm - 2 * s0 + sp;
    const double frac = den < 0 ? std::clamp(0.5 * (sm - sp) / den, -0.5, 0.5) : 0.0;
    const double t = ((double)pIdx_ + frac) * dec_ / fs_ - delaySec_;
    // the ident fold takes every candidate
    double ph = t * kIdentRatePps;
    ph -= std::floor(ph);
    const int bin = std::min(kBins - 1, (int)(ph * kBins));
    bins_[(size_t)bin]++;
    folded_.push_back({t, bin});
    // the pair shape: both pulses there; a pair when strong enough, clearly stronger than the candidates sharing a pulse with it and
    // the strongest within 40 us
    const double lo = std::min(pA_, pB_), hi = std::max(pA_, pB_);
    if (lo < minK || lo < minRatio * hi) return;
    // amplitude statistic of the pair starting at k on channel c, less the off-channel extra (as in sample())
    const int64_t last = outCount_ - 1;
    auto Z = [&](int64_t k, int c) {
        const double r = std::sqrt((double)pw_[(size_t)(k & (kRing - 1))]) + std::sqrt((double)pw_[(size_t)((k + sp_[c]) & (kRing - 1))]);
        return 0.5 * r * r / noise_ - extraK(c);
    };
    const double z = Z(pIdx_, pCh_);
    // the candidates sharing one of its pulses, on every channel (those whose later pulse is not in yet are left out)
    double nb = -1e9;
    for (const int64_t P : {pIdx_, pIdx_ + sp_[pCh_]})
        for (int c = 0; c < 3; c++)
            for (const int64_t k0 : {P - sp_[c], P}) {
                if (k0 == pIdx_ && c == pCh_) continue;
                for (int j = -1; j <= 1; j++)
                    if (k0 + j + sp_[c] <= last && last - (k0 + j) < kRing) nb = std::max(nb, Z(k0 + j, c));
            }
    const double kEff = std::clamp(adaptFrac * std::exp(lmed_), pairK, std::max(pairK, adaptMaxK));
    nms_.push_back({t, z, pCh_, z >= kEff && z - nb >= marginK, false});
    decide(t);
}

void IqDetector::decide(double now) {
    for (size_t k = 0; k < nms_.size(); k++) {
        Cand& c = nms_[k];
        if (c.done) continue;
        if (now - c.t <= kNmsSec) break;
        c.done = true;
        if (!c.pair) continue;
        bool best = true;
        for (size_t j = 0; j < nms_.size() && best; j++) {
            const Cand& o = nms_[j];
            if (j != k && std::fabs(o.t - c.t) <= kNmsSec && (o.z > c.z || (o.z == c.z && j < k))) best = false;
        }
        if (!best) continue;
        const bool lone = c.z < sureK && c.t - lastSup_ > supportSec;
        lastSup_ = c.t;
        if (lone) continue;
        lmed_ += std::log(c.z) > lmed_ ? 0.02 : -0.02;
        const Channel ch = c.ch == 0 ? Channel::X : Channel::Y;
        if (ch == Channel::X) pairsX++;
        else { pairsY++; if (c.ch == 2) pairsYInterrogation++; }
        recent_.push_back({c.t, ch});
        if (pairCb) pairCb(c.t);
    }
    while (!nms_.empty() && nms_.front().done && now - nms_.front().t > 3 * kNmsSec) nms_.pop_front();
}

void IqDetector::tick() {
    const double now = timeSec();
    decide(now - 100e-6);   // candidates are emitted about 50 us behind the input
    while (!folded_.empty() && folded_.front().first < now - kFoldSec) { bins_[(size_t)folded_.front().second]--; folded_.pop_front(); }
    int c = 0;
    for (int k = 0; k < kBins; k++) c = std::max(c, bins_[(size_t)((k + kBins - 1) % kBins)] + bins_[(size_t)k] + bins_[(size_t)((k + 1) % kBins)]);
    const double th = 10.0 + 3.0 * (double)folded_.size() / kBins;
    if (!identKeyed && c >= th) { identKeyed = true; onSec_ = now; }
    else if (identKeyed && c < 0.6 * th) { identKeyed = false; element(now - onSec_); }
    if (!identKeyed) {
        const double off = now - offSec_;
        if (!code_.empty() && off > 2 * dot_) letter();
        if (!wordDone_ && !ident.empty() && off > 5 * dot_) { ident += ' '; wordDone_ = true; }
    }
    // rate and channel over the last second
    while (!recent_.empty() && recent_.front().first < now - 1.0) recent_.pop_front();
    int nx = 0;
    for (const auto& r : recent_) nx += r.second == Channel::X;
    const int ny = (int)recent_.size() - nx;
    pairRatePps = (double)recent_.size() / std::max(0.05, std::min(1.0, now));
    channel = recent_.size() < 5 ? Channel::None : nx >= ny ? Channel::X : Channel::Y;
}

void IqDetector::element(double dur) {
    if (dur < 0.04) return;                    // a blip, not an element
    if (dur > 8 * dot_) { code_.clear(); offSec_ = onSec_ + dur; return; }   // a steady key-down is not Morse
    if (!code_.empty() && onSec_ - offSec_ > 2 * dot_) letter();
    if (dur < 2 * dot_) { code_ += '.'; dot_ = 0.75 * dot_ + 0.25 * dur; }
    else { code_ += '-'; dot_ = 0.75 * dot_ + 0.25 * dur / 3; }
    dot_ = std::clamp(dot_, 0.07, 0.22);
    offSec_ = onSec_ + dur;
}

void IqDetector::letter() {
    ident += morseLetter(code_);
    code_.clear();
    wordDone_ = false;
    if (ident.size() > kIdentMax) ident.erase(0, ident.size() - kIdentMax);
}

} // namespace dect2::dme
