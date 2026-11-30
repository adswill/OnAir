// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/p25/p25_lsm.h"
#include "dect2/p25/p25_cqpsk.h"
#include "dect2/p25/p25_proto.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace {
using cf = std::complex<float>;
constexpr double kPi = 3.14159265358979323846;
constexpr int kSpan = 6;            // matched filter half length in symbols (as the generator)
constexpr double kAlpha = 0.2;      // RRC roll-off
constexpr double kKp = 0.05, kKi = 0.001;   // Gardner loop gains (samples per unit error, per symbol)
constexpr int kTaps = 11;           // equaliser taps at half-symbol spacing
constexpr int kCen = 5;             // centre tap index
constexpr int kSyncLen = 24;        // the P25 frame sync in dibits
constexpr int kTrainPasses = 4;     // LMS passes over the frame sync when it is seen
constexpr int kTrainMaxMism = 2;    // dibit mismatches allowed for the sync correlator to fire
constexpr int kResetSyms = 200;     // symbols with the decision error above 0.5 before the taps are reset
constexpr float kMu = 0.02f, kEps = 1e-3f;
const double kStep[4] = {kPi / 4, 3 * kPi / 4, -kPi / 4, -3 * kPi / 4};   // dibit 00 01 10 11 as phase steps
}  // namespace

P25LsmDemod::P25LsmDemod(double rate, bool equalizer) : rate_(rate), ts_(rate / 4800.0), half_(rate / 4800.0 / 2), eq_(equalizer) {
    H_ = (int)std::lround(kSpan * ts_);
    g_.assign((size_t)(2 * H_ + 1), 0.0);
    double e = 0;
    for (int i = 0; i <= 2 * H_; i++) {
        g_[(size_t)i] = p25Rrc((double)(i - H_) / ts_, kAlpha);
        e += g_[(size_t)i] * g_[(size_t)i];
    }
    for (auto& v : g_) v /= e;   // a symbol comes out of the matched filter at unit amplitude
    reset();
}

void P25LsmDemod::resetTaps() {
    for (auto& t : w_eq_) t = cf(0.f, 0.f);
    w_eq_[kCen] = cf(1.f, 0.f);
}

void P25LsmDemod::reset() {
    xb_.clear(); mf_.clear(); h_.clear(); hist_.clear();
    xBase_ = mfNext_ = mfBase_ = hBase_ = hNext_ = 0;
    pos_ = integ_ = w_ = 0;
    resetTaps();
    errAvg_ = 0.f;
    badRun_ = 0;
    prevY_ = prevTarget_ = cf(1.f, 0.f);
    havePrev_ = false;
}

void P25LsmDemod::setEqualizer(bool on) { eq_ = on; }

std::complex<float> P25LsmDemod::interp(double p) const {
    const int64_t fp = (int64_t)std::floor(p);
    const float mu = (float)(p - (double)fp);
    const int64_t mfEnd = mfBase_ + (int64_t)mf_.size();
    auto get = [&](int64_t i) -> cf {
        return (i < mfBase_ || i >= mfEnd) ? cf(0.f, 0.f) : mf_[(size_t)(i - mfBase_)];
    };
    const cf xm1 = get(fp - 1), x0 = get(fp), x1 = get(fp + 1), x2 = get(fp + 2);
    // cubic Lagrange (Farrow form) through the four samples around p
    const cf c0 = x0;
    const cf c1 = -xm1 / 3.f - x0 / 2.f + x1 - x2 / 6.f;
    const cf c2 = xm1 / 2.f - x0 + x1 / 2.f;
    const cf c3 = -xm1 / 6.f + x0 / 2.f - x1 / 2.f + x2 / 6.f;
    return ((c3 * mu + c2) * mu + c1) * mu + c0;
}

void P25LsmDemod::process(const cf* x, size_t n, std::vector<uint8_t>& out) {
    xb_.insert(xb_.end(), x, x + n);
    pump(out);
}

// normalised LMS step on the taps, for one input window x
void P25LsmDemod::lms(const cf* x, cf err) {
    float pw = kEps;
    for (int i = 0; i < kTaps; i++) pw += std::norm(x[i]);
    const float mu = kMu / pw;
    for (int i = 0; i < kTaps; i++) w_eq_[i] += mu * err * std::conj(x[i]);
}

// data-aided training on the frame sync: the 24 known dibits give the target phase of each symbol, and a few LMS passes fit the taps
void P25LsmDemod::train() {
    cf t[kSyncLen];
    t[0] = hist_[0].y / std::abs(hist_[0].y);
    for (int j = 1; j < kSyncLen; j++) {
        const int known = p25::symToDibit(p25::kSync[j]);
        t[j] = t[j - 1] * std::polar(1.f, (float)kStep[known]);
    }
    for (int pass = 0; pass < kTrainPasses; pass++) {
        for (int j = 0; j < kSyncLen; j++) {
            cf y(0.f, 0.f);
            for (int i = 0; i < kTaps; i++) y += w_eq_[i] * hist_[(size_t)j].x[i];
            lms(hist_[(size_t)j].x, t[j] - y);
        }
    }
    cf yl(0.f, 0.f);
    for (int i = 0; i < kTaps; i++) yl += w_eq_[i] * hist_.back().x[i];
    prevY_ = yl;
    prevTarget_ = t[kSyncLen - 1];
}

void P25LsmDemod::pump(std::vector<uint8_t>& out) {
    // matched filter: output m uses input m - H .. m + H
    const int64_t xEnd = xBase_ + (int64_t)xb_.size();
    while (mfNext_ + H_ < xEnd) {
        cf acc(0.f, 0.f);
        for (int i = 0; i <= 2 * H_; i++) {
            const int64_t idx = mfNext_ - H_ + i;
            if (idx < xBase_ || idx < 0) continue;
            acc += xb_[(size_t)(idx - xBase_)] * (float)g_[(size_t)i];
        }
        mf_.push_back(acc);
        mfNext_++;
    }
    const int64_t mfEnd = mfBase_ + (int64_t)mf_.size();
    auto H = [&](int64_t i) -> cf { return h_[(size_t)(i - hBase_)]; };

    // timing: half-symbol samples at pos_, advanced by half a symbol less the loop correction
    while ((int64_t)std::floor(pos_) + 2 < mfEnd) {
        h_.push_back(interp(pos_));
        hNext_++;
        const int64_t hi = hNext_ - 1;
        if (hi % 2 == 0 && hi >= 2) {   // symbol instant: Gardner error on (previous symbol, midpoint, this symbol)
            const cf d = H(hi) - H(hi - 2);
            const double e = (double)(H(hi - 1) * std::conj(d)).real();
            integ_ += kKi * e;
            w_ = kKp * e + integ_;
        }
        pos_ += half_ - w_;

        if (hi % 2 == 1 && hi >= 2 * kCen + 1) {   // symbol whose equaliser window (half-symbol spacing) is complete
            Sym s{};
            for (int i = 0; i < kTaps; i++) s.x[i] = H(hi - 2 * kCen + i);
            s.y = cf(0.f, 0.f);
            for (int i = 0; i < kTaps; i++) s.y += w_eq_[i] * s.x[i];
            if (havePrev_) {
                // differential decision on the equaliser output: nearest of the four pi/4-DQPSK steps
                const double a = std::arg(s.y * std::conj(prevY_));
                const double u = a / (kPi / 2);
                const int dibit = (u >= 0 && u < 1) ? 0 : (u >= 1) ? 1 : (u >= -1) ? 2 : 3;
                s.d = (uint8_t)dibit;
                out.push_back(s.d);
                const cf target = prevTarget_ * std::polar(1.f, (float)kStep[dibit]);
                const cf err = target - s.y;
                if (eq_) {
                    lms(s.x, err);
                    errAvg_ = 0.99f * errAvg_ + 0.01f * std::norm(err);
                    badRun_ = errAvg_ > 0.5f ? badRun_ + 1 : 0;
                    if (badRun_ >= kResetSyms) { resetTaps(); badRun_ = 0; errAvg_ = 0.f; }
                }
                prevTarget_ = target;
                hist_.push_back(s);
                if ((int)hist_.size() > kSyncLen) hist_.erase(hist_.begin());
            } else {
                s.d = 0;
                prevTarget_ = s.y / std::abs(s.y);
            }
            prevY_ = s.y;
            havePrev_ = true;

            // the frame sync just ended: train the equaliser on it before the payload
            if (eq_ && (int)hist_.size() == kSyncLen) {
                int m = 0;
                for (int j = 0; j < kSyncLen; j++) m += hist_[(size_t)j].d != (uint8_t)p25::symToDibit(p25::kSync[j]);
                if (m <= kTrainMaxMism) train();
            }
        }
    }
    trim();
}

void P25LsmDemod::trim() {
    // drop what no later sample needs (the buffers stay small over a long stream)
    // pos_ can end the timing loop a few samples past mfEnd (the loop checks before each step), so clamp: erasing beyond the buffer
    // is a heap overrun
    const int64_t mfEnd = mfBase_ + (int64_t)mf_.size();
    const int64_t keepMf = std::min<int64_t>((int64_t)std::floor(pos_) - 4, mfEnd);
    if (keepMf - mfBase_ > 4096) {
        const size_t k = (size_t)(keepMf - mfBase_);
        mf_.erase(mf_.begin(), mf_.begin() + (std::ptrdiff_t)k);
        mfBase_ += (int64_t)k;
    }
    const int64_t keepX = mfNext_ - H_;
    if (keepX - xBase_ > 4096) {
        const size_t k = (size_t)(keepX - xBase_);
        xb_.erase(xb_.begin(), xb_.begin() + (std::ptrdiff_t)k);
        xBase_ += (int64_t)k;
    }
    if (h_.size() > 64) {
        const size_t k = h_.size() - 16;
        h_.erase(h_.begin(), h_.begin() + (std::ptrdiff_t)k);
        hBase_ += (int64_t)k;
    }
}

} // namespace dect2
