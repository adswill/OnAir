// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/amss/amss.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace dect2::amss {
namespace {

constexpr uint32_t kG = 0x941;                 // g(x) = x^11 + x^8 + x^6 + 1
constexpr uint64_t kMask36 = (1ULL << 36) - 1;
constexpr uint64_t kMask47 = (1ULL << 47) - 1;
constexpr double kPi = 3.14159265358979323846;
constexpr double kTb = 1.0 / kBitRate;         // bit period t_d
constexpr int kLpTaps = 127;                   // carrier low-pass: keeps the data band (up to 2 / t_d) and nothing of the audio
constexpr double kLpHz = 150.0;
constexpr int kBitSamples3 = 64;               // 3000 Hz / 46.875 bit/s
constexpr int kTmplLo = -64, kTmplHi = 128;    // template support in 3 kHz samples: -1 bit .. +2 bits

// H_T as an impulse response, computed in closed form from H_T(f) = cos(pi f t_d / 4) for |f| <= 2 / t_d.
double impulseH(double t) {
    auto term = [](double a) {
        return std::fabs(a) < 1e-12 ? 2.0 / kTb : std::sin(4 * kPi * a / kTb) / (2 * kPi * a);
    };
    return term(t + kTb / 8) + term(t - kTb / 8);
}

} // namespace

double shapingImpulse(double t) { return impulseH(t); }

uint16_t crc16Sdc(const uint8_t* d, size_t n) {
    uint16_t r = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        r ^= (uint16_t)((uint16_t)d[i] << 8);
        for (int b = 0; b < 8; b++) r = (r & 0x8000) ? (uint16_t)((r << 1) ^ 0x1021) : (uint16_t)(r << 1);
    }
    return r;
}

uint16_t blockRemainder(uint64_t b) {
    uint32_t r = 0;
    for (int i = 46; i >= 0; i--) {
        r = (r << 1) | (uint32_t)((b >> i) & 1);
        if (r & 0x800) r ^= kG;
    }
    return (uint16_t)(r & 0x7FF);
}

bool blockValid(uint64_t block47, uint16_t offset) { return blockRemainder(block47) == offset; }

bool blockCorrect(uint64_t& b, uint16_t offset) {
    const uint32_t s = (uint32_t)blockRemainder(b) ^ offset;
    if (s == 0) return true;
    uint32_t p = 1;                            // x^i mod g(x): the syndrome of an error at bit i
    for (int i = 0; i < 47; i++) {
        if (p == s) {
            b ^= (1ULL << i);
            return blockValid(b, offset);
        }
        p <<= 1;
        if (p & 0x800) p ^= kG;
    }
    return false;
}

uint64_t blockEncode(uint64_t payload36, uint16_t offset) {
    const uint64_t hi = (payload36 & kMask36) << 11;
    const uint16_t c = (uint16_t)(blockRemainder(hi) ^ offset);
    return hi | c;
}

bool parseEntityGroup(const uint8_t* d, size_t n, std::string& label) {
    label.clear();
    if (n < 4) return false;
    const uint16_t want = (uint16_t)((d[n - 2] << 8) | d[n - 1]);
    if ((uint16_t)(crc16Sdc(d, n - 2) ^ 0xFFFF) != want) return false;
    const size_t end = n - 2;
    size_t pos = 0;
    while (pos + 2 <= end) {
        const size_t len = d[pos] >> 1;        // 7 bits: label / body bytes
        const unsigned type = d[pos + 1] >> 4; // 4 bits
        const size_t body = pos + 2;           // the 4 bits after the type are the body's Short Id and rfu
        if (body + len > end) break;
        if (type == 1 && len > 0) {
            size_t s = body;
            if (d[s] < 0x10) s++;              // text control byte, when present
            for (size_t i = s; i < body + len; i++) {
                const uint8_t c = d[i];
                if (c >= 0x20 && c != 0x7F) label.push_back((char)c);   // UTF-8 bytes pass through
            }
            break;
        }
        pos = body + len;
    }
    return true;
}

void AmssDecoder::reset(double rate) {
    st_ = AmssStatus();
    ok_ = rate > 0 && std::fmod(rate, 12000.0) == 0.0;
    d1_ = ok_ ? (int)(rate / 12000.0) : 1;
    acc_ = {0, 0};
    accN_ = 0;
    lpTaps_.assign(kLpTaps, 0.f);
    const int M = kLpTaps / 2;
    const double fc = kLpHz / 12000.0;
    double sum = 0;
    for (int k = 0; k < kLpTaps; k++) {
        const double x = k - M;
        const double sinc = x == 0 ? 2 * fc : std::sin(2 * kPi * fc * x) / (kPi * x);
        const double w = 0.54 - 0.46 * std::cos(2 * kPi * k / (kLpTaps - 1));
        lpTaps_[(size_t)k] = (float)(sinc * w);
        sum += sinc * w;
    }
    for (auto& t : lpTaps_) t = (float)(t / sum);
    lp_.assign(2 * (size_t)kLpTaps, {0.f, 0.f});
    lpPos_ = 0;
    th_ = fr_ = 0;
    n12_ = 0;
    phAcc_ = 0;
    phN_ = 0;
    phi3_.clear();
    p3Base_ = 0;
    nextM_ = kBitSamples3 - kTmplLo;   // first correlation whose window starts at sample 0
    tmpl_.assign((size_t)(kTmplHi - kTmplLo), 0.f);
    const double half = kTb / 2;
    for (int j = kTmplLo; j < kTmplHi; j++) {
        const double t = j / 3000.0;
        tmpl_[(size_t)(j - kTmplLo)] = (float)(impulseH(t) - impulseH(t - half));
    }
    energy_.assign(kBitSamples3, 0.0);
    timing_ = 0;
    sync_[0] = Sync();
    sync_[1] = Sync();
    activePol_ = -1;
    gVersion_ = -1;
    gNseg_ = 0;
    segMask_ = 0;
    for (auto& s : seg_) for (auto& b : s) b = 0;
}

void AmssDecoder::feed(const std::complex<float>* x, size_t n) {
    if (!ok_) return;
    const size_t L = lpTaps_.size();
    for (size_t i = 0; i < n; i++) {
        acc_ += x[i];
        if (++accN_ < d1_) continue;
        const std::complex<float> z = acc_ / (float)d1_;
        acc_ = {0, 0};
        accN_ = 0;
        // carrier low-pass at 12 kHz
        lp_[lpPos_] = z;
        lp_[lpPos_ + L] = z;
        lpPos_ = (lpPos_ + 1) % L;
        std::complex<float> y{0, 0};
        for (size_t k = 0; k < L; k++) y += lpTaps_[k] * lp_[lpPos_ + k];
        // carrier PLL: wide while it pulls in (1.5 s), then narrow so the data does not pull it
        const double bw = n12_ < 18000 ? 25.0 : 4.0;
        const double wn = 2 * kPi * bw / 12000.0, al = 2 * 0.707 * wn, be = wn * wn;
        const std::complex<float> u = y * std::complex<float>((float)std::cos(th_), (float)-std::sin(th_));
        const double e = std::atan2((double)u.imag(), (double)u.real());   // the phase modulation
        fr_ += be * e;
        th_ += fr_ + al * e;
        while (th_ > kPi) th_ -= 2 * kPi;
        while (th_ < -kPi) th_ += 2 * kPi;
        n12_++;
        // 3 kHz: the phase averaged over 4 samples
        phAcc_ += (float)e;
        if (++phN_ < 4) continue;
        phi3_.push_back(phAcc_ / 4);
        dbgPhi.push_back(phAcc_ / 4);
        phAcc_ = 0;
        phN_ = 0;
        bitStep();
    }
}

void AmssDecoder::bitStep() {
    // matched filter for every sample of the 3 kHz stream; the timing is the bit-phase with the most energy
    const uint64_t endAbs = p3Base_ + phi3_.size();
    while (nextM_ + (kTmplHi - 1) < endAbs) {
        double yv = 0;
        const size_t base = (size_t)(nextM_ + kTmplLo - p3Base_);
        for (int j = 0; j < kTmplHi - kTmplLo; j++) yv += (double)phi3_[base + (size_t)j] * tmpl_[(size_t)j];
        const size_t r = (size_t)(nextM_ % kBitSamples3);
        energy_[r] += yv * yv;
        if (r == 0) {
            // once per bit: the bit phase with the most energy is kept for the whole bit
            for (auto& e : energy_) e *= 0.98;
            timing_ = 0;
            for (size_t k = 1; k < energy_.size(); k++) if (energy_[k] > energy_[timing_]) timing_ = k;
        }
        if (r == timing_) {
            const int bit = yv > 0 ? 1 : 0;
            dbgBits.push_back((uint8_t)bit);
            dbgPhase.push_back((int)r);
            stepSync(0, bit);
            stepSync(1, 1 - bit);
        }
        nextM_++;
    }
    // drop what is no longer needed
    const uint64_t keepFrom = nextM_ + kTmplLo;
    if (keepFrom > p3Base_ + 1024) {
        const size_t drop = (size_t)(keepFrom - p3Base_);
        phi3_.erase(phi3_.begin(), phi3_.begin() + (std::ptrdiff_t)drop);
        p3Base_ += drop;
    }
}

void AmssDecoder::stepSync(int idx, int bit) {
    Sync& s = sync_[idx];
    s.hist = (s.hist << 1) | (uint64_t)bit;
    s.cnt++;
    const uint64_t w = s.hist & kMask47;
    if (activePol_ >= 0 && activePol_ != idx) return;   // the other polarity holds the lock
    if (!s.locked) {
        if (s.cand >= 0 && (int64_t)s.cnt == s.cand + 47) {
            if (blockValid(w, kOffsetBlock2)) {
                s.locked = true;
                activePol_ = idx;
                st_.locked = true;
                s.nextB1 = s.cand + 94;
                s.fails = 0;
                onGroup(s.candBlock, w);
            }
            s.cand = -1;
        } else if (s.cand < 0 && blockValid(w, kOffsetBlock1)) {
            s.cand = (int64_t)s.cnt;
            s.candBlock = w;
        }
        return;
    }
    if ((int64_t)s.cnt == s.nextB1) {
        s.b1 = w;
        s.b1ok = blockCorrect(s.b1, kOffsetBlock1);
    }
    if ((int64_t)s.cnt == s.nextB1 + 47) {
        uint64_t b2 = w;
        const bool ok2 = blockCorrect(b2, kOffsetBlock2);
        if (s.b1ok && ok2) {
            s.fails = 0;
            onGroup(s.b1, b2);
        } else if (++s.fails >= 4) {
            s.locked = false;
            s.cand = -1;
            activePol_ = -1;
            st_.locked = false;
        }
        s.nextB1 += 94;
    }
}

void AmssDecoder::onGroup(uint64_t b1, uint64_t b2) {
    const uint64_t p1 = (b1 >> 11) & kMask36;   // block 1: version 1, carrier mode 3, segments 4, language 4, service 24
    const uint64_t p2 = (b2 >> 11) & kMask36;   // block 2: segment address 4, segment 32
    const int version = (int)((p1 >> 35) & 1);
    const int nseg = (int)((p1 >> 28) & 0xF) + 1;
    st_.carrierMode = (int)((p1 >> 32) & 7);
    st_.language = (int)((p1 >> 24) & 0xF);
    st_.serviceId = (uint32_t)(p1 & 0xFFFFFF);
    if (version != gVersion_ || nseg != gNseg_) {   // a new data entity group: the old segments are discarded
        gVersion_ = version;
        gNseg_ = nseg;
        segMask_ = 0;
    }
    const int addr = (int)((p2 >> 32) & 0xF);
    if (addr < gNseg_) {
        for (int i = 0; i < 4; i++) seg_[addr][i] = (uint8_t)(p2 >> (24 - 8 * i));
        segMask_ |= 1u << addr;
    }
    const uint32_t full = (1u << gNseg_) - 1;
    st_.segmentsOf = gNseg_;
    st_.segmentsGot = std::popcount(segMask_ & full);
    if ((segMask_ & full) == full) {
        uint8_t buf[64];
        const size_t n = (size_t)gNseg_ * 4;
        for (int s = 0; s < gNseg_; s++) for (int i = 0; i < 4; i++) buf[4 * s + i] = seg_[s][i];
        std::string label;
        if (parseEntityGroup(buf, n, label)) {
            st_.groupsOk++;
            if (!label.empty()) st_.label = label;
        }
    }
}

} // namespace dect2::amss
