// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DARC (Data Radio Channel): the data subcarrier some FM broadcasters carry at 76 kHz in the FM multiplex. 16 kbit/s MSK (+4 kHz is a one), blocks of 288 bits:
// a 16-bit block identification code (BIC), then 272 scrambled bits (176 information bits, a 14-bit CRC and 82 parity bits). The receiver demodulates the FM
// multiplex, mixes the 76 kHz subcarrier to zero, takes the phase step of every sample, sums it over each bit, hunts the BICs on eight bit-clock phases in both
// polarities, locks on three BICs 288 bits apart, then descrambles, checks the CRC and corrects one or two bit errors with the parity code. Only blocks that pass
// the CRC are shown. Layer 2 is read for the first nibble: the service block header (TYPE, CID, NID, BLN) and the short, long and block message channels.
#include "dect2/x40/darc_code.h"
#include <array>
#include <cstring>
#include "x40_dsp.h"

namespace dect2::x40 {

namespace {
constexpr double kWork = 250000, kCut = 100000, kSub = 76000, kBitRate = 16000;
constexpr int kTaps = 127, kPhases = 8, kRing = 1024;

int popc(uint32_t v) { return __builtin_popcount(v); }

class DarcRx : public Decoder {
public:
    bool configure(double fs) override {
        const int d = std::max(1, (int)std::floor(fs / kWork));
        if (!dec_.configure(fs, d, kCut)) return false;
        r1_ = dec_.outRate();
        d2_ = std::max(1, (int)std::floor(r1_ / 64000.0));
        rs_ = r1_ / d2_;
        spb_ = rs_ / kBitRate;
        // 127-tap Blackman low-pass at 15 kHz, complex input: MSK at 16 kbit/s fills +-12 kHz (an 11 kHz cut smeared isolated bits); RDS starts 21.6 kHz away
        h_.assign(kTaps, 0.f);
        const double fc = 15000.0 / r1_; double s = 0;
        for (int i = 0; i < kTaps; i++) {
            const double m = i - (kTaps - 1) / 2.0;
            const double sinc = m == 0 ? 2 * fc : std::sin(2 * kPi * fc * m) / (kPi * m);
            const double w = 0.42 - 0.5 * std::cos(2 * kPi * i / (kTaps - 1)) + 0.08 * std::cos(4 * kPi * i / (kTaps - 1));
            h_[i] = (float)(sinc * w); s += h_[i];
        }
        for (auto& v : h_) v = (float)(v / s);
        winc_ = 2 * kPi * kSub / r1_;
        reset();
        return true;
    }
    void reset() override {
        dec_.reset(); prev_ = cf32(1, 0); ph_ = 0; buf_.assign(2 * kTaps, cf32(0, 0)); pos_ = 0; cntD_ = 0; zprev_ = cf32(1, 0); mean_ = 0; cum_ = 0; incPrev_ = 0; nSamp_ = 0;
        for (auto& p : p_) p = Phase();
        for (int i = 0; i < kPhases; i++) p_[i].next = (double)(i + 1) / kPhases * spb_ + 4.0;
        locked_ = false; lockP_ = 0; lockPol_ = 0; end_ = 0; miss_ = 0; nBic_ = nGood_ = nFix_ = nBad_ = nLost_ = 0; variant_ = 0; lvl_ = 0; rows_ = 0; havePrev_ = false; recent_.clear();
        energyAt_ = -1;
    }
    void feed(const cf32* x, size_t n) override {
        dec_.process(x, n, [&](cf32 a) {
            const cf32 dd = a * std::conj(prev_); prev_ = a;
            const float f = (float)(std::atan2(dd.imag(), dd.real()) * r1_ / (2 * kPi));      // MPX as Hz of deviation
            const cf32 m = cf32((float)std::cos(ph_), (float)-std::sin(ph_)) * f;
            ph_ += winc_; if (ph_ > 2 * kPi) ph_ -= 2 * kPi;
            buf_[pos_] = m; buf_[pos_ + kTaps] = m;
            if (++pos_ == kTaps) pos_ = 0;
            if (++cntD_ < d2_) return;
            cntD_ = 0;
            cf32 z(0, 0);
            const cf32* b = &buf_[pos_];       // oldest first
            for (int i = 0; i < kTaps; i++) z += b[i] * h_[kTaps - 1 - i];
            sample(z);
        });
    }
    void fill(X40Telemetry& t) const override {
        t.headline = locked_ ? fmt("locked, %d blocks good, %d corrected, %d bad", nGood_, nFix_, nBad_)
                             : (nBic_ ? fmt("%d block markers seen, looking for the block timing", nBic_) : std::string("no 76 kHz data subcarrier heard yet"));
        t.facts.push_back({"block timing", locked_ ? fmt("locked, bit clock phase %d of 8, %s", lockP_ + 1, lockPol_ ? "inverted" : "normal") : "not locked"});
        t.facts.push_back({"block markers (BIC)", fmt("%d", nBic_)});
        t.facts.push_back({"blocks good", fmt("%d", nGood_)});
        t.facts.push_back({"blocks corrected", fmt("%d (one or two bit errors repaired)", nFix_)});
        t.facts.push_back({"timing losses", fmt("%d", nLost_)});
        t.facts.push_back({"blocks bad", fmt("%d (CRC failed, not shown)", nBad_)});
        t.facts.push_back({"subcarrier level", fmt("%.1f dB", lvl_ > 0 ? 20 * std::log10(lvl_) : -99.0)});
        for (auto& r : recent_) t.facts.push_back({"frame", r});
        t.facts.push_back({"help", "DARC is a small data channel some FM stations add above the stereo and RDS signals, at 76 kHz. Tune an FM station that carries it; the radio needs the whole FM channel (200 kHz or more). Each block is 288 bits and only blocks that pass their error check are listed."});
    }

private:
    // per bit-clock phase; the marker runs are kept per position in the block (cnt mod 288), so a chance marker match in the data does not break the run of real ones
    struct Phase {
        double next = 0, cprev = 0; uint32_t w = 0; uint64_t cnt = 0; std::array<uint8_t, kRing> ring{};
        std::array<uint64_t, darc::kBlockBits> last{}; std::array<uint8_t, darc::kBlockBits> run{}; std::array<int8_t, darc::kBlockBits> pol{};
    };

    void sample(cf32 z) {
        const float mag = std::abs(z);
        lvl_ = lvl_ * 0.999f + mag * 0.001f;
        nSamp_++;
        if (nSamp_ < 4) { zprev_ = z; return; }
        const double inc0 = std::atan2((double)(z * std::conj(zprev_)).imag(), (double)(z * std::conj(zprev_)).real());
        zprev_ = z;
        mean_ += (inc0 - mean_) * (1.0 / 4000.0);
        const double inc = inc0 - mean_;
        const double cPrevSample = cum_;
        cum_ += inc;
        const double n = (double)nSamp_;
        for (int p = 0; p < kPhases; p++) {
            Phase& ph = p_[p];
            while (ph.next <= n) {
                const double frac = ph.next - (n - 1);                    // 0..1 within this sample
                const double c = cPrevSample + frac * inc;
                const int bit = (c - ph.cprev) > 0 ? 1 : 0;
                ph.cprev = c; ph.next += spb_;
                bitIn(p, bit);
            }
        }
        (void)incPrev_;
    }
    int bicDist(uint32_t w16, int* pol) const {
        int best = 99; *pol = 0;
        for (int k = 0; k < 4; k++) {
            const int d0 = popc((w16 ^ darc::kBic[k]) & 0xFFFF), d1 = popc((~w16 ^ darc::kBic[k]) & 0xFFFF);
            if (d0 < best) { best = d0; *pol = 0; }
            if (d1 < best) { best = d1; *pol = 1; }
        }
        return best;
    }
    void bitIn(int p, int bit) {
        Phase& ph = p_[p];
        ph.w = ((ph.w << 1) | (uint32_t)bit) & 0xFFFF;
        ph.ring[ph.cnt % kRing] = (uint8_t)bit;
        ph.cnt++;
        if (!locked_) {
            if (ph.cnt < 16) return;
            int pol; if (bicDist(ph.w, &pol) > 1) return;
            nBic_++;
            if (out) out->energy();
            const int slot = (int)(ph.cnt % darc::kBlockBits);
            if (ph.run[slot] && ph.pol[slot] == pol && ph.last[slot] + darc::kBlockBits == ph.cnt) { if (ph.run[slot] < 255) ph.run[slot]++; } else ph.run[slot] = 1;
            ph.last[slot] = ph.cnt; ph.pol[slot] = (int8_t)pol;
            if (ph.run[slot] >= 5) {
                // lock to the middle of the run of bit-clock phases that all find the block markers: an edge phase decodes isolated bit flips wrongly
                auto good = [&](int q) { const Phase& o = p_[(q % kPhases + kPhases) % kPhases]; return o.run[slot] >= 4 && o.pol[slot] == pol; };
                int lo = p, hi = p;
                while (p - lo < kPhases - 1 && good(lo - 1)) lo--;
                while (hi - p < kPhases - 1 - (p - lo) && good(hi + 1)) hi++;
                locked_ = true; lockP_ = (((lo + hi) / 2) % kPhases + kPhases) % kPhases; lockPol_ = pol; end_ = ph.cnt; miss_ = 0;
            }
            return;
        }
        if (p != lockP_) return;
        if (ph.cnt == end_ + darc::kBodyBits) body(ph);
        if (ph.cnt == end_ + darc::kBlockBits) {
            int pol; const int d = bicDist(ph.w, &pol);
            if (d <= 3 && pol == lockPol_) { miss_ = 0; nBic_++; } else miss_++;
            end_ += darc::kBlockBits;
            if (miss_ >= 6) { locked_ = false; nLost_++; for (auto& q : p_) q.run.fill(0); }
        }
    }
    void body(const Phase& ph) {
        (void)ph;
        // the locked bit-clock phase first, then its two neighbours (a different sampling instant can have fewer bit errors); only phases that already hold the whole block
        const int order[3] = {lockP_, (lockP_ + 1) % kPhases, (lockP_ + kPhases - 1) % kPhases};
        for (int k = 0; k < 3; k++) {
            const Phase& q = p_[order[k]];
            if (q.cnt < end_ + darc::kBodyBits) continue;
            if (decodeWord(q, k > 0)) return;
        }
        nBad_++;
        if (out) out->bad();
    }
    bool decodeWord(const Phase& ph, bool neighbour) {
        uint8_t w[darc::kBodyBits], seq[darc::kBodyBits], d[darc::kBodyBits];
        for (int i = 0; i < darc::kBodyBits; i++) w[i] = (uint8_t)(ph.ring[(end_ + i) % kRing] ^ (lockPol_ ? 1 : 0));
        (void)neighbour;
        for (int vi = 0; vi < 2; vi++) {
            const int v = (variant_ + vi) & 1;
            darc::scrambleSeq(v, seq);
            for (int i = 0; i < darc::kBodyBits; i++) d[i] = w[i] ^ seq[i];
            bool fixed = false;
            const darc::R82 s = darc::mod82(d, darc::kBodyBits, 0);
            if (!s.zero()) {
                const auto& tab = darc::errorTable();
                const auto it = tab.find(s);
                if (it == tab.end()) continue;
                d[it->second.first] ^= 1;
                if (it->second.second != 0xFFFF) d[it->second.second] ^= 1;
                fixed = true;
            }
            uint16_t crc = 0;
            for (int i = 0; i < darc::kCrcBits; i++) crc = (uint16_t)((crc << 1) | d[darc::kInfoBits + i]);
            if (crc != darc::crc14(d, darc::kInfoBits)) continue;
            variant_ = v;
            if (fixed) nFix_++; else nGood_++;
            if (out) out->good(0, 0);
            frame(d);
            return true;
        }
        return false;
    }
    void frame(const uint8_t* bits) {
        uint8_t by[22];
        for (int i = 0; i < 22; i++) { uint8_t v = 0; for (int k = 0; k < 8; k++) v = (uint8_t)((v << 1) | bits[i * 8 + k]); by[i] = v; }
        if (havePrev_ && std::memcmp(prevBytes_, by, 22) == 0) return;
        std::memcpy(prevBytes_, by, 22); havePrev_ = true;
        const int si = by[0] >> 4;
        std::string hex; for (int i = 0; i < 22; i++) hex += fmt("%02X", by[i]);
        std::string kind, id, text;
        if (si == 8) {
            static const char* names[] = {"COT", "AFT/SAFT", "TDPNT", "SNT", "TDT", "SCOT", "reserved"};
            const int lf = (by[0] >> 2) & 1, dup = by[0] & 3, cid = by[1] >> 4, type = by[1] & 15, nid = by[2] >> 4, bln = by[2] & 15;
            kind = "Service block";
            id = fmt("%s", type <= 6 ? names[type] : "reserved");
            text = fmt("type %d (%s), CID %d, NID %d, BLN %d, LF %d, DUP %d: %s", type, type <= 6 ? names[type] : "reserved", cid, nid, bln, lf, dup, hex.c_str());
        } else if (si == 9) { kind = "Short message channel"; id = "short"; text = hex; }
        else if (si == 0xA) { kind = "Long message channel"; id = "long"; text = hex; }
        else if (si == 0xB) { kind = "Block message channel"; id = "block"; text = hex; }
        else { kind = "Other channel"; id = fmt("%X", si); text = hex; }
        if (out) out->row(kind.c_str(), id, text, lvl_ > 0 ? 20 * std::log10(lvl_) : -99.f);
        rows_++;
        recent_.insert(recent_.begin(), kind + ": " + text);
        if (recent_.size() > 6) recent_.pop_back();
    }

    Decimator dec_; std::vector<float> h_; std::vector<cf32> buf_;
    double r1_ = 1, rs_ = 1, spb_ = 1, winc_ = 0, ph_ = 0, mean_ = 0, cum_ = 0, incPrev_ = 0, energyAt_ = -1;
    int d2_ = 1, pos_ = 0, cntD_ = 0, lockP_ = 0, lockPol_ = 0, miss_ = 0, nBic_ = 0, nGood_ = 0, nFix_ = 0, nBad_ = 0, nLost_ = 0, variant_ = 0, rows_ = 0;
    uint64_t nSamp_ = 0, end_ = 0; bool locked_ = false, havePrev_ = false; float lvl_ = 0;
    cf32 prev_{1, 0}, zprev_{1, 0}; uint8_t prevBytes_[22] = {0}; Phase p_[kPhases]; std::vector<std::string> recent_;
};
}

std::unique_ptr<Decoder> makeDarc() { return std::make_unique<DarcRx>(); }

} // namespace dect2::x40
