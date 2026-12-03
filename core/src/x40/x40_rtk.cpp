// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RTK radio (RTCM3): UHF correction links (400 - 470 MHz, typically 439 - 440 MHz) that carry RTCM 3 from a survey base station to its rovers in transparent mode:
// GMSK or 2-FSK at 9600 or 19200 bit/s, 4-FSK at 19200 bit/s (9600 baud), 12.5 or 25 kHz channels. The channel is FM-discriminated at about 100 kHz and every
// combination is tried at once: two baud rates (9600, 19200), four sampling phases per symbol, 2-level slicing and 4-level slicing (two dibit mappings), and
// for every bit stream six data codings (NRZ, NRZI, G3RUH x^17 + x^12 + 1 descrambled, each in both polarities). Each of the resulting bit streams feeds an RTCM 3
// framer that looks for 0xD3 + six zero bits at every bit offset and accepts a frame only when its CRC-24Q passes. The coding that produces valid frames names the link.
#include "x40_int.h"
#include "dect2/x40/rtk_proto.h"
#include <cstdint>
#include <deque>
#include <map>

namespace dect2::x40 {

namespace {

constexpr double kWorkRate = 100000, kChanCut = 13000;
constexpr int kPhases = 4, kRing = 16384, kVariants = 6, kPipes = 4, kLinks = kPipes * kVariants;
constexpr double kBauds[2] = {9600, 19200};

uint64_t getBits(const uint8_t* p, size_t start, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) { const size_t b = start + (size_t)i; v = (v << 1) | ((p[b >> 3] >> (7 - (b & 7))) & 1u); } return v; }
int64_t getSigned(const uint8_t* p, size_t start, int n) { uint64_t v = getBits(p, start, n); if (v >> (n - 1)) v |= ~0ull << n; return (int64_t)v; }
int popc(uint64_t v) { int c = 0; while (v) { v &= v - 1; c++; } return c; }

struct Framer {
    std::vector<uint8_t> ring = std::vector<uint8_t>(kRing, 0);
    uint64_t n = 0; uint32_t sr = 0; std::vector<uint64_t> cand;
    // returns true and fills `frame` (the bytes from the preamble to the CRC) when a frame with a valid CRC ends at this bit
    bool push(int bit, std::vector<uint8_t>& frame) {
        ring[n & (kRing - 1)] = (uint8_t)bit; n++;
        sr = (sr << 1) | (uint32_t)bit;
        if (n >= 14 && (sr & 0x3FFF) == 0x34C0) cand.push_back(n - 14);
        bool ok = false;
        for (size_t i = 0; i < cand.size();) {
            const uint64_t c = cand[i];
            if (n < c + 24) { i++; continue; }
            uint32_t L = 0; for (int k = 0; k < 10; k++) L = (L << 1) | ring[(c + 14 + (uint64_t)k) & (kRing - 1)];
            const uint64_t total = 8ull * (L + 6);
            if (L < 2 || total > (uint64_t)kRing - 16) { cand.erase(cand.begin() + (long)i); continue; }
            if (n < c + total) { i++; continue; }
            frame.assign(L + 6, 0);
            for (uint64_t k = 0; k < total; k++) if (ring[(c + k) & (kRing - 1)]) frame[k >> 3] |= (uint8_t)(0x80 >> (k & 7));
            const uint32_t want = (uint32_t)frame[L + 3] << 16 | (uint32_t)frame[L + 4] << 8 | frame[L + 5];
            if (rtk::crc24q(frame.data(), L + 3) == want) {
                ok = true;
                const uint64_t end = c + total;
                for (size_t j = 0; j < cand.size();) { if (cand[j] < end) cand.erase(cand.begin() + (long)j); else j++; }
                return ok;
            }
            cand.erase(cand.begin() + (long)i);
        }
        return ok;
    }
    void reset() { std::fill(ring.begin(), ring.end(), 0); n = 0; sr = 0; cand.clear(); }
};

// One bit stream and its six codings
struct Pipe {
    Framer fr[kVariants];
    int prev = 0; uint32_t hist = 0;
    void reset() { for (auto& f : fr) f.reset(); prev = 0; hist = 0; }
    template <class F> void bit(int b, F&& found) {
        std::vector<uint8_t> frame;
        const int nrzi = b == prev ? 1 : 0; prev = b;
        const int g = b ^ (int)((hist >> 11) & 1) ^ (int)((hist >> 16) & 1); hist = (hist << 1) | (uint32_t)b;
        const int v[kVariants] = {b, 1 - b, nrzi, 1 - nrzi, g, 1 - g};
        for (int k = 0; k < kVariants; k++) if (fr[k].push(v[k], frame)) found(k, frame);
    }
};

struct Chain {      // one baud rate: boxcar, level tracking, and the sampling phases
    double sps = 0; int box = 2; std::vector<float> ring; int pos = 0; float acc = 0;
    float mid = 0, absd = 0; double ph[kPhases] = {};
    Pipe pipe[kPhases][3];     // pipes of baud rate 0: 2-level, 4-level A, 4-level B; the 19200 chain uses pipe 0 only (2-level)
};

const char* kCoding[kVariants] = {"NRZ", "NRZ, inverted", "NRZI", "NRZI, inverted", "G3RUH scrambled", "G3RUH scrambled, inverted"};

class RtkDec : public Decoder {
public:
    bool configure(double fs) override {
        const int d = std::max(1, (int)std::floor(fs / kWorkRate));
        if (!dec_.configure(fs, d, std::min(kChanCut, 0.45 * fs / d))) return false;
        rate_ = dec_.outRate();
        if (rate_ < 3.0 * kBauds[1]) return false;
        for (int c = 0; c < 2; c++) {
            Chain& ch = ch_[c];
            ch.sps = rate_ / kBauds[c]; ch.box = std::max(2, (int)std::lround(ch.sps));
            ch.ring.assign((size_t)ch.box, 0.f);
        }
        am_ = 1.0 / (0.25 * rate_); aa_ = 1.0 / (0.25 * rate_);   // slow, so that runs of equal symbols inside a frame do not move the thresholds
        reset();
        return true;
    }
    void reset() override {
        dec_.reset(); prev_ = cf32(1, 0); cnt_ = 0;
        for (int c = 0; c < 2; c++) {
            Chain& ch = ch_[c];
            std::fill(ch.ring.begin(), ch.ring.end(), 0.f); ch.pos = 0; ch.acc = 0; ch.mid = 0; ch.absd = 0;
            for (int p = 0; p < kPhases; p++) { ch.ph[p] = ch.sps * p / kPhases; for (auto& q : ch.pipe[p]) q.reset(); }
        }
        pw_ = 0; floor_ = 1e30; frames_ = 0; stn_ = -1; hasPos_ = false; counts_.clear(); recent_.clear(); score_.assign(kLinks * 2, 0); sats_.clear();
        ant_.clear(); rcv_.clear(); fw_.clear(); serial_.clear(); antHeight_ = -1; snr_ = 0; cfoHz_ = 0;
    }
    void feed(const cf32* x, size_t n) override { dec_.process(x, n, [&](cf32 z) { sample(z); }); }
    void fill(X40Telemetry& t) const override {
        if (frames_ == 0) { t.headline = cnt_ ? "searching for RTCM 3 frames (preamble 0xD3, length, CRC-24Q)" : "waiting for data"; return; }
        t.headline = fmt("%d RTCM 3 frame(s), station %d%s", frames_, stn_, hasPos_ ? fmt(", at %.6f %.6f", lat_, lon_).c_str() : "");
        t.facts.push_back({"frames", fmt("%d with a valid CRC-24Q, %d message types", frames_, (int)counts_.size())});
        const int best = bestLink();
        if (best >= 0) t.facts.push_back({"link", describe(best)});
        t.facts.push_back({"carrier offset", fmt("%+.0f Hz", cfoHz_)});
        if (stn_ >= 0) t.facts.push_back({"reference station ID", fmt("%d", stn_)});
        if (hasPos_) {
            t.facts.push_back({"ECEF", fmt("%.4f %.4f %.4f", x_, y_, z_)});
            t.facts.push_back({"position", fmt("%.8f %.8f  height %.3f m", lat_, lon_, h_)});
        }
        if (antHeight_ >= 0) t.facts.push_back({"antenna height", fmt("%.4f m", antHeight_)});
        if (!ant_.empty()) t.facts.push_back({"antenna", ant_});
        if (!rcv_.empty()) t.facts.push_back({"receiver", rcv_ + (fw_.empty() ? "" : "  firmware " + fw_) + (serial_.empty() ? "" : "  serial " + serial_)});
        for (auto& s : sats_) t.facts.push_back({s.first, s.second});
        for (auto& c : counts_) t.facts.push_back({fmt("type %d", c.first), fmt("%d  %s", c.second, rtk::messageName(c.first).c_str())});
    }

private:
    struct Rec { uint32_t crc; size_t len; double t; };

    void sample(cf32 z) {
        cnt_++;
        const float p = std::norm(z);
        pw_ += (p - pw_) * (float)(1.0 / (0.02 * rate_));
        if (cnt_ > (uint64_t)(0.05 * rate_)) floor_ = std::min(floor_ * (1.0f + 1e-6f), pw_);
        const float y = std::arg(z * std::conj(prev_)); prev_ = z;
        for (int c = 0; c < 2; c++) {
            Chain& ch = ch_[c];
            ch.acc += y - ch.ring[(size_t)ch.pos]; ch.ring[(size_t)ch.pos] = y; if (++ch.pos == ch.box) ch.pos = 0;
            const float v = ch.acc / (float)ch.box;
            ch.mid += (v - ch.mid) * (float)am_;
            ch.absd += (std::fabs(v - ch.mid) - ch.absd) * (float)aa_;
            for (int ph = 0; ph < kPhases; ph++) {
                ch.ph[ph] += 1;
                if (ch.ph[ph] >= ch.sps) { ch.ph[ph] -= ch.sps; symbol(c, ph, v); }
            }
        }
    }
    void symbol(int c, int ph, float v) {
        Chain& ch = ch_[c];
        const float m = ch.mid, a = ch.absd;
        const int p2 = v > m ? 1 : 0;
        emit(c, ph, 0, p2);
        if (c != 0) return;
        const int lvl = v > m + a ? 3 : v > m ? 1 : v > m - a ? -1 : -3;    // levels +3 +1 -1 -3 (thresholds at the mean absolute deviation)
        const int dA = lvl == 3 ? 1 : lvl == 1 ? 0 : lvl == -1 ? 2 : 3;      // 01 00 10 11
        const int dB = lvl == 3 ? 3 : lvl == 1 ? 2 : lvl == -1 ? 0 : 1;      // 11 10 00 01
        emit(c, ph, 1, dA >> 1); emit(c, ph, 1, dA & 1);
        emit(c, ph, 2, dB >> 1); emit(c, ph, 2, dB & 1);
    }
    void emit(int c, int ph, int pipe, int bit) {
        const int idx = c == 0 ? pipe : 3;
        ch_[c].pipe[ph][c == 0 ? pipe : 0].bit(bit, [&](int var, const std::vector<uint8_t>& f) { onFrame(idx, var, ph, f); });
    }
    int linkId(int idx, int var) const { return idx * kVariants + var; }
    std::string describe(int id) const {
        const int idx = id / kVariants, var = id % kVariants;
        static const char* kind[kPipes] = {"2-level (GMSK / 2-FSK) 9600 bit/s", "4-FSK 19200 bit/s (9600 baud, mapping A)", "4-FSK 19200 bit/s (9600 baud, mapping B)", "2-level (GMSK / 2-FSK) 19200 bit/s"};
        return fmt("%s, %s", kind[idx], kCoding[var]);
    }
    int bestLink() const { int b = -1, bn = 0; for (int i = 0; i < kLinks; i++) if (score_[(size_t)i] > bn) { bn = score_[(size_t)i]; b = i; } return b; }

    void onFrame(int idx, int var, int ph, const std::vector<uint8_t>& f) {
        (void)ph;
        score_[(size_t)linkId(idx, var)]++;
        const double t = (double)cnt_ / rate_;
        const uint32_t crc = (uint32_t)f[f.size() - 3] << 16 | (uint32_t)f[f.size() - 2] << 8 | f[f.size() - 1];
        for (auto it = recent_.begin(); it != recent_.end();) { if (t - it->t > 0.3) it = recent_.erase(it); else { if (it->crc == crc && it->len == f.size()) return; ++it; } }
        recent_.push_back({crc, f.size(), t});
        frames_++;
        snr_ = floor_ > 0 && floor_ < 1e29f ? toDb(pw_) - toDb(floor_) : 0;
        cfoHz_ = (double)ch_[0].mid * rate_ / (2 * kPi);
        parse(f.data() + 3, f.size() - 6, (int)f.size());
        out->good(snr_, cfoHz_);
    }

    void parse(const uint8_t* p, size_t len, int total) {
        if (len < 2) return;
        const int m = (int)getBits(p, 0, 12);
        counts_[m]++;
        std::string txt = fmt("%s, %d bytes", rtk::messageName(m).c_str(), total);
        const size_t bits = len * 8;
        const bool withStn = (m >= 1001 && m <= 1013 && m != 1013) || m == 1033 || m == 1029 || (m >= 1071 && m <= 1137);
        if (withStn && bits >= 24) stn_ = (int)getBits(p, 12, 12);
        if ((m == 1005 || m == 1006) && bits >= 152) {
            x_ = (double)getSigned(p, 34, 38) * 1e-4; y_ = (double)getSigned(p, 74, 38) * 1e-4; z_ = (double)getSigned(p, 114, 38) * 1e-4;
            hasPos_ = true; toGeodetic();
            txt += fmt(", ECEF %.4f %.4f %.4f, %.7f %.7f %.2f m", x_, y_, z_, lat_, lon_, h_);
            if (m == 1006 && bits >= 168) { antHeight_ = (double)getBits(p, 152, 16) * 1e-4; txt += fmt(", antenna height %.4f m", antHeight_); }
        } else if ((m == 1007 || m == 1008) && bits >= 32) {
            size_t o = 24; const int n = (int)getBits(p, o, 8); o += 8;
            ant_ = text(p, bits, o, n); o += (size_t)n * 8;
            if (m == 1008 && o + 16 <= bits) { o += 8; const int ns = (int)getBits(p, o, 8); o += 8; serial_ = text(p, bits, o, ns); }
            txt += ", " + ant_;
        } else if (m == 1033 && bits >= 32) {
            size_t o = 24; int n = (int)getBits(p, o, 8); o += 8; ant_ = text(p, bits, o, n); o += (size_t)n * 8;
            if (o + 16 <= bits) { o += 8; n = (int)getBits(p, o, 8); o += 8; const std::string as = text(p, bits, o, n); o += (size_t)n * 8; if (!as.empty()) ant_ += "  serial " + as; }
            if (o + 8 <= bits) { n = (int)getBits(p, o, 8); o += 8; rcv_ = text(p, bits, o, n); o += (size_t)n * 8; }
            if (o + 8 <= bits) { n = (int)getBits(p, o, 8); o += 8; fw_ = text(p, bits, o, n); o += (size_t)n * 8; }
            if (o + 8 <= bits) { n = (int)getBits(p, o, 8); o += 8; serial_ = text(p, bits, o, n); }
            txt += ", " + ant_ + ", " + rcv_;
        } else if ((m == 1019 || m == 1020) && bits >= 18) {
            txt += fmt(", satellite %d", (int)getBits(p, 12, 6));
        } else if (m >= 1071 && m <= 1137 && (m - 1071) % 10 >= 1 && (m - 1071) % 10 <= 7 && bits >= 169) {
            const int ns = popc(getBits(p, 73, 64)), nsig = popc(getBits(p, 137, 32));
            static const char* sys[] = {"GPS", "GLONASS", "Galileo", "SBAS", "QZSS", "BeiDou", "NavIC"};
            const int s = (m - 1071) / 10;
            if (s <= 6) { sats_[std::string("satellites ") + sys[s]] = fmt("%d satellites, %d signals (MSM%d)", ns, nsig, (m - 1071) % 10); }
            txt += fmt(", %d satellites, %d signals", ns, nsig);
        }
        out->row("RTCM3", fmt("%d", m), txt, (float)toDb(pw_));
    }
    static std::string text(const uint8_t* p, size_t bits, size_t o, int n) {
        std::string s;
        for (int i = 0; i < n && o + 8 <= bits; i++, o += 8) { const char ch = (char)getBits(p, o, 8); s += (ch >= 32 && ch < 127) ? ch : '?'; }
        return s;
    }
    void toGeodetic() {
        const double a = 6378137.0, f = 1 / 298.257223563, e2 = f * (2 - f);
        const double r = std::hypot(x_, y_);
        lon_ = std::atan2(y_, x_) * 180 / kPi;
        double lat = std::atan2(z_, r * (1 - e2)), N = a;
        for (int i = 0; i < 6; i++) { const double s = std::sin(lat); N = a / std::sqrt(1 - e2 * s * s); h_ = r / std::cos(lat) - N; lat = std::atan2(z_, r * (1 - e2 * N / (N + h_))); }
        lat_ = lat * 180 / kPi;
        h_ = std::fabs(lat) < 1.4 ? r / std::cos(lat) - N : z_ / std::sin(lat) - N * (1 - e2);
    }

    Decimator dec_; double rate_ = 0, am_ = 0, aa_ = 0; cf32 prev_{1, 0}; uint64_t cnt_ = 0;
    Chain ch_[2];
    float pw_ = 0, floor_ = 1e30f; double snr_ = 0, cfoHz_ = 0;
    int frames_ = 0, stn_ = -1; bool hasPos_ = false;
    double x_ = 0, y_ = 0, z_ = 0, lat_ = 0, lon_ = 0, h_ = 0, antHeight_ = -1;
    std::map<int, int> counts_; std::deque<Rec> recent_; std::vector<int> score_;
    std::map<std::string, std::string> sats_;
    std::string ant_, rcv_, fw_, serial_;
};

} // namespace

std::unique_ptr<Decoder> makeRtk() { return std::make_unique<RtkDec>(); }

} // namespace dect2::x40
