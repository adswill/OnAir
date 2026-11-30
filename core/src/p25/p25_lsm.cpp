// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/p25/p25_lsm.h"
#include "dect2/p25/p25_cqpsk.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace {
using cf = std::complex<float>;
constexpr double kPi = 3.14159265358979323846;
constexpr int kSpan = 6;            // matched filter half length in symbols (as the generator)
constexpr double kAlpha = 0.2;      // RRC roll-off
constexpr double kKp = 0.05, kKi = 0.001;   // Gardner loop gains (samples per unit error, per symbol)
constexpr int kCma = 200;           // symbols of constant-modulus equalisation before decision-directed
constexpr float kMuCma = 0.05f, kMuDd = 0.02f, kEps = 1e-3f;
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

void P25LsmDemod::reset() {
    xb_.clear(); mf_.clear(); h_.clear();
    xBase_ = mfNext_ = mfBase_ = hBase_ = hNext_ = 0;
    pos_ = integ_ = w_ = 0;
    for (auto& t : w_eq_) t = cf(0.f, 0.f);
    w_eq_[3] = cf(1.f, 0.f);
    symbolsSeen_ = 0;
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

        if (hi % 2 == 1 && hi >= 6) {   // symbol k = (hi - 3) / 2 has its equaliser window (half-symbol spacing) complete
            cf xw[7];
            cf y(0.f, 0.f);
            for (int i = 0; i < 7; i++) {
                xw[i] = H(hi - 6 + i);
                y += w_eq_[i] * xw[i];
            }
            if (havePrev_) {
                // differential decision on the equaliser output: nearest of the four pi/4-DQPSK steps
                const double a = std::arg(y * std::conj(prevY_));
                const double u = a / (kPi / 2);
                const int dibit = (u >= 0 && u < 1) ? 0 : (u >= 1) ? 1 : (u >= -1) ? 2 : 3;
                out.push_back((uint8_t)dibit);
                const cf target = prevTarget_ * std::polar(1.f, (float)kStep[dibit]);
                if (eq_) {
                    const cf err = symbolsSeen_ < kCma ? -(std::norm(y) - 1.f) * y : target - y;
                    float pw = kEps;
                    for (auto v : xw) pw += std::norm(v);
                    const float mu = symbolsSeen_ < kCma ? kMuCma : kMuDd;
                    for (int i = 0; i < 7; i++) w_eq_[i] += (mu / pw) * err * std::conj(xw[i]);
                }
                prevTarget_ = symbolsSeen_ < kCma ? y / std::abs(y) : target;
            } else {
                prevTarget_ = y / std::abs(y);
            }
            prevY_ = y;
            havePrev_ = true;
            symbolsSeen_++;
        }
    }
    trim();
}

void P25LsmDemod::trim() {
    // drop what no later sample needs (the buffers stay small over a long stream)
    const int64_t keepMf = (int64_t)std::floor(pos_) - 4;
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
