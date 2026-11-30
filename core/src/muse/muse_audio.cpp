// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2023-2026 Staffan Ulfberg (sound row layout, symbol constellation, deinterleaver, BCH decoders, DPCM of the NHK book).
#include "dect2/muse/muse_audio.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace dect2::muse {

namespace {
constexpr int kStages = 25, kBlock = 1350, kBufSize = (kStages - 1) * kBlock + 1, kCols = 82, kRows = 16;
constexpr int kConvW = 360;   // 480 * 3 / 4
const bool kSymBits[8][3] = {{0,0,0},{0,0,1},{0,1,1},{1,0,0},{0,1,0},{1,0,1},{1,1,1},{1,1,0}};
const bool kSync[16] = {0,0,0,1,0,0,1,1,0,1,0,1,1,1,1,0};
constexpr uint32_t kCtlA = 0b0110010000000010100001, kCtlB = 0b1001100000000010100001;

double bessel0(double x) { double s = 1, t = 1; for (int k = 1; k < 40; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; }
std::vector<float> kaiserLp(int n, double fc, double beta) {   // windowed sinc, cutoff fc (rate 1), unit DC gain
    std::vector<float> h(n); double sum = 0;
    for (int i = 0; i < n; i++) {
        const double t = i - (n - 1) / 2.0, r = 2.0 * t / (n - 1);
        const double sinc = t == 0 ? 1.0 : std::sin(2 * M_PI * fc * t) / (2 * M_PI * fc * t);
        const double w = bessel0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / bessel0(beta);
        h[i] = (float)(sinc * w); sum += h[i];
    }
    for (float& v : h) v = (float)(v / sum);
    return h;
}
// Decoder: 480 -> 360 (up 3, low-pass 65 taps, down 4); the pad outside the row is the mid level 128.
void rowDown(const float* src, float* out, const std::vector<float>& h) {
    for (int c = 0; c < kConvW; c++) {
        const int hi = 4 * c; float s = 0;
        for (int l = hi <= 32 ? 0 : (hi - 32 + 2) / 3; l <= std::min(kW - 1, (hi + 32) / 3); l++) {
            const int k = hi - 3 * l + 32;
            if (k >= 0 && k <= 64) s += (src[l] - 128.f) * h[k];
        }
        out[c] = 128.f + 3.f * s;
    }
}
// Encoder: 360 -> 480 (up 4, 129-tap low-pass at the 12.15 MHz Nyquist, down 3).
void rowUp(const float* u, float* out, const std::vector<float>& e) {
    for (int l = 0; l < kW; l++) {
        const int hi = 3 * l; float s = 0;
        for (int c = std::max(0, (hi - 64) / 4 - 1); c <= std::min(kConvW - 1, (hi + 64) / 4 + 1); c++) {
            const int k = hi - 4 * c + 64;
            if (k >= 0 && k <= 128) s += (u[c] - 128.f) * e[k];
        }
        out[l] = 128.f + 4.f * s;
    }
}
const std::vector<float>& decFilter() { static const std::vector<float> h = kaiserLp(65, 0.135, 7.0); return h; }
const std::vector<float>& encFilter() { static const std::vector<float> h = kaiserLp(129, 0.125, 7.0); return h; }

int rowStart(int row) { return 9 + ((row % 44) >= 40 ? 78 : 0); }   // rows 40-43 of a field start later
int sourceRow(int row) { return 2 + 562 * (row / 44) + row % 44; }

// ---- GF(2^m) BCH (DEC-TED for the rows, SEC-DED for the range words), as museld: bits[0] is the highest degree.
struct Gf {
    int top = 1, poly; std::vector<int> pw, lg;
    explicit Gf(int p) : poly(p) {
        int t = p; while (t >>= 1) top <<= 1;
        pw.resize(top - 1); lg.resize(top); int a = 1;
        for (int i = 0; i < top - 1; i++) { pw[i] = a; lg[a] = i; a <<= 1; if (a & top) a ^= p; }
    }
    int alpha(int e) const { return pw[((e % (top - 1)) + top - 1) % (top - 1)]; }
    int mul(int a, int b) const { return a && b ? alpha(lg[a] + lg[b]) : 0; }
    int inv(int a) const { return a == 1 ? 1 : pw[top - 1 - lg[a]]; }
};
struct Bch {
    int n; bool two; Gf gf;
    Bch(int n_, int poly, bool t) : n(n_), two(t), gf(poly) {}
    int corrected = 0;   // 1 or 2 bits changed by the last successful decode
    bool decode(int* bits) {
        corrected = 0;
        int s0 = 0, s1 = 0, s3 = 0;
        for (int i = 0; i < n; i++) { const int b = bits[n - i - 1]; s0 ^= b; if (b) { s1 ^= gf.alpha(i); if (two) s3 ^= gf.alpha(3 * i); } }
        if (!two) s3 = gf.mul(s1, gf.mul(s1, s1));
        if (!s0 && !s1 && !s3) return true;
        if (s1 && s3) {
            const int c = gf.mul(s1, gf.mul(s1, s1));
            if (c == s3 && s0 == 1) {
                const int l = gf.lg[s1];
                if (l < n) { bits[n - l - 1] ^= 1; corrected = 1; return true; }
                return false;
            } else if (c != s3 && s0 == 0) {
                const int l2 = gf.mul(s1, s1) ^ gf.mul(s3, gf.inv(s1));
                std::vector<int> roots; int ap = 1, l1ap = s1;
                for (int i = 0; i < n; i++) {
                    if ((l1ap ^ gf.mul(ap, ap)) == l2) roots.push_back(i);
                    ap = gf.mul(ap, 2); l1ap = gf.mul(l1ap, 2);
                }
                if (roots.size() != 2) return false;
                bits[n - roots[0] - 1] ^= 1; bits[n - roots[1] - 1] ^= 1; corrected = 2;
                return true;
            }
        }
        return false;
    }
};
// Systematic encoders for the same codes: generator (x+1) * m1 [* m3], remainder placed in the low degrees.
std::vector<int> polyMul2(const std::vector<int>& a, const std::vector<int>& b) {   // GF(2), index = degree
    std::vector<int> r(a.size() + b.size() - 1, 0);
    for (size_t i = 0; i < a.size(); i++) if (a[i]) for (size_t j = 0; j < b.size(); j++) r[i + j] ^= b[j];
    return r;
}
std::vector<int> minimalPoly(const Gf& gf, int e) {   // product of (x + alpha^(e 2^k)) over the conjugates
    std::vector<int> p{1};   // coefficients in GF(2^m), index = degree
    int x = e % (gf.top - 1);
    std::vector<int> seen;
    for (int k = 0; k < 8; k++) {
        if (std::find(seen.begin(), seen.end(), x) != seen.end()) break;
        seen.push_back(x);
        std::vector<int> q(p.size() + 1, 0); const int r = gf.alpha(x);
        for (size_t i = 0; i < p.size(); i++) { q[i + 1] ^= p[i]; q[i] ^= gf.mul(p[i], r); }
        p = q; x = (x * 2) % (gf.top - 1);
    }
    for (int& c : p) c &= 1;   // conjugate products have coefficients in {0,1}
    return p;
}
struct Enc {
    std::vector<int> g; int n, infoBits;
    Enc(int poly, int n_, int info, bool two) : n(n_), infoBits(info) {
        Gf gf(poly);
        g = polyMul2({1, 1}, minimalPoly(gf, 1));
        if (two) g = polyMul2(g, minimalPoly(gf, 3));
    }
    // bits[0..infoBits-1] = information (msb first); fills bits[n - deg(g) .. n-1] with the remainder; the rest is zero.
    void encode(int* bits) const {
        const int dg = (int)g.size() - 1;
        std::vector<int> r(n, 0);   // r[j] = bit at column j, degree n-1-j
        for (int j = 0; j < infoBits; j++) r[j] = bits[j];
        for (int j = 0; j < infoBits; j++) {   // long division: the generator's top coefficient sits at column j, its degree-d coefficient at column j + dg - d
            if (!r[j]) continue;
            for (int d = 0; d <= dg; d++) if (g[d]) r[j + dg - d] ^= 1;
        }
        for (int j = infoBits; j < n; j++) bits[j] = r[j];
    }
};
} // namespace

// ============================== decoder
struct MuseAudioDecoder::Impl {
    std::vector<uint8_t> inter = std::vector<uint8_t>(kBufSize, 0);
    int start = 0, fill = 0, q = 0, failedSyncs = 100;
    std::vector<std::pair<float, float>> loc;
    std::deque<uint8_t> queue;
    std::deque<uint32_t> ctls; uint32_t active = 0;
    Bch bch{82, 137, true}, rbch{7, 11, false};
    int value[4] = {0, 0, 0, 0};
    AudioMode mode = AudioMode::Unknown;
    std::vector<int16_t> out;
    MuseAudioStats st;
    Impl() { reset(); }
    void reset() {
        std::fill(inter.begin(), inter.end(), 0); start = fill = q = 0; failedSyncs = 100; queue.clear(); ctls.clear(); active = 0;
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) if (i != 1 || j != 1) loc.emplace_back(28.f + 100 * i, 28.f + 100 * j);
        loc.erase(loc.begin(), loc.end() - 8);
        mode = AudioMode::Unknown; st = MuseAudioStats(); out.clear(); for (int& v : value) v = 0;
    }
    static int sgn(const int* s, int l) { int sum = 0; for (int i = 0; i < l; i++) sum += s[i] * (i == 0 ? -(1 << (l - 1)) : 1 << (l - i - 1)); return sum; }
    static int uns(const int* s, int l) { int sum = 0; for (int i = 0; i < l; i++) sum += s[i] << i; return sum; }
    int16_t sample(int ch, const int* range, bool rok, const int* data, bool dok, bool& erased) {
        const bool ok = rok && dok, a = mode == AudioMode::A;
        const int mult = (a ? 128 : 32) >> uns(range, 3);
        const int delta = ok ? sgn(data, a ? 8 : 11) * mult : 0;
        const int lo = a ? -16384 : -32768, hi = a ? 16383 : 32767;
        value[ch] = std::clamp(value[ch] - value[ch] / 16 + delta, lo, hi);
        erased = !ok;
        return (int16_t)(a ? value[ch] * 2 : value[ch]);
    }
    void block() {
        uint32_t ctl = 0;
        for (int i = 0; i < 22; i++) { ctl |= queue.front() ? 1u << (21 - i) : 0; queue.pop_front(); }
        ctls.push_front(ctl); if (ctls.size() > 16) ctls.pop_back();
        uint32_t best = ctl; int bn = 0;
        for (uint32_t c : ctls) { int n = (int)std::count(ctls.begin(), ctls.end(), c); if (n > bn) { bn = n; best = c; } }
        active = best;
        const AudioMode m = (best == kCtlA || best == 0b0110011001000010101001 || best == 0b0110010000000010100011) ? AudioMode::A
                          : (best == kCtlB || best == 0b1001100000000010100011) ? AudioMode::B : AudioMode::Unknown;
        if (m != AudioMode::Unknown && m != mode) { mode = m; out.clear(); }
        int mx[kRows][kCols];
        for (int i = 0; i < kCols; i++) for (int j = 0; j < kRows; j++) mx[j][i] = queue[i * kRows + j];
        queue.erase(queue.begin(), queue.begin() + (kBlock - 16 - 22));
        const bool inSync = failedSyncs == 0;
        bool rowOk[kRows];
        for (int i = 0; i < kRows; i++) {
            const bool ok = bch.decode(mx[i]);
            if (!ok) st.rowsBad++; else if (bch.corrected) st.rowsCorrected++;
            rowOk[i] = ok && inSync;
        }
        st.blocks++; if (!inSync) st.blocksNoSync++;
        if (mode == AudioMode::Unknown) return;
        const int nr = mode == AudioMode::A ? 4 : 2;
        int range[4][7]; bool rok[4];
        for (int c = 0; c < nr; c++) {
            const int col = c < 2 ? 0 : 33, off = (c & 1) ? 8 : 0;
            for (int i = 0; i < 7; i++) range[c][i] = mx[i + off][col];
            rok[c] = rbch.decode(range[c]); if (!rok[c]) st.rangeBad++;
        }
        auto put = [&](int ch, const int* r, bool rk, int col, int i) {
            bool er; const int16_t s = sample(ch, r, rk, &mx[i][col], rowOk[i], er);
            out.push_back(s); st.samples++; if (er) st.erased++;
        };
        if (mode == AudioMode::A) {
            for (int half = 0; half < 2; half++) {
                const int c[4] = {half ? 9 : 1, half ? 25 : 17, half ? 42 : 34, half ? 58 : 50};
                for (int i = 0; i < kRows; i++) for (int ch = 0; ch < 4; ch++) put(ch, range[ch], rok[ch], c[ch], i);
            }
        } else {
            for (int t = 0; t < 3; t++) for (int i = 0; i < kRows; i++) { put(0, range[0], rok[0], 1 + 11 * t, i); put(1, range[1], rok[1], 34 + 11 * t, i); }
        }
    }
    void feedFrame(const float* lv) {
        std::vector<float> conv(kConvW);
        for (int row = 0; row < kSoundRows; row++) {
            rowDown(lv + (size_t)sourceRow(row) * kW, conv.data(), decFilter());
            for (int col = rowStart(row); col < 9 + 348; col += 2) {
                const float xin = conv[col], yin = conv[col + 1];
                int best = -1, second = -1; float bd = 1e10f, sd = 1e10f;
                for (int i = 0; i < 8; i++) {
                    const float d = std::fabs(xin - loc[i].first) + std::fabs(yin - loc[i].second);
                    if (d < bd) { sd = bd; second = best; bd = d; best = i; } else if (d < sd) { sd = d; second = i; }
                }
                (void)second;
                if (std::fabs(bd - sd) > 40) {
                    const float dx = xin - (28.f + 100 * (best < 3 ? 0 : best < 5 ? 1 : 2)), dy = yin - (28.f + 100 * (best < 3 ? best : best < 5 ? (best == 3 ? 0 : 2) : best - 5));
                    if (dx * dx + dy * dy < 49 * 49 * 2) { loc[best].first = (loc[best].first * 255 + xin) / 256; loc[best].second = (loc[best].second * 255 + yin) / 256; }
                }
                for (int k = 0; k < 3; k++) {
                    if (start-- == 0) start = kBufSize - 1;
                    inter[start] = kSymBits[best][k];
                    const uint8_t o = inter[(q * kBlock + start) % kBufSize];
                    q = (q + 1) % kStages;
                    if (fill < kStages * kBlock) fill++; else queue.push_back(o);
                }
            }
        }
        bool searching = false;
        static const uint8_t* none = nullptr; (void)none;
        while (queue.size() >= (size_t)kBlock) {
            if (failedSyncs > 2) {
                auto ix = std::search(queue.begin(), queue.end(), kSync, kSync + 16);
                if (ix != queue.end()) { failedSyncs = 0; queue.erase(queue.begin(), ix); continue; }
                queue.erase(queue.begin(), queue.begin() + kBlock - 16); searching = true;
            } else {
                if (!std::equal(kSync, kSync + 16, queue.begin())) failedSyncs++; else failedSyncs = 0;
                queue.erase(queue.begin(), queue.begin() + 16);
            }
            if (failedSyncs <= 2 && queue.size() >= (size_t)(kBlock - 16)) block();
        }
        st.synced = failedSyncs <= 2 && !searching; st.mode = mode;
    }
};

MuseAudioDecoder::MuseAudioDecoder() : d_(new Impl) {}
MuseAudioDecoder::~MuseAudioDecoder() { delete d_; }
void MuseAudioDecoder::feedFrame(const float* levels) { d_->feedFrame(levels); }
std::vector<int16_t> MuseAudioDecoder::take() { std::vector<int16_t> o; o.swap(d_->out); return o; }
MuseAudioStats MuseAudioDecoder::stats() const { return d_->st; }
void MuseAudioDecoder::reset() { d_->reset(); }

// ============================== encoder
std::vector<float> museAudioEncode(AudioMode mode, const std::vector<std::vector<int16_t>>& pcm, int frames) {
    const bool A = mode == AudioMode::A;
    const int spb = audioSamplesPerBlock(mode), nch = audioChannels(mode);
    const long total = (long)frames * 45000, nbits = total + (kStages - 1) * kBlock + kBlock;
    const int nblocks = (int)(nbits / kBlock) + 2;
    static const Enc rowEnc(137, kCols, 67, true), rngEnc(11, 7, 3, false);
    std::vector<uint8_t> o((size_t)nblocks * kBlock, 0);
    int value[4] = {0, 0, 0, 0};
    const uint32_t ctl = A ? kCtlA : kCtlB;
    for (int b = 0; b < nblocks; b++) {
        uint8_t* bl = &o[(size_t)b * kBlock];
        for (int i = 0; i < 16; i++) bl[i] = kSync[i];
        for (int i = 0; i < 22; i++) bl[16 + i] = (ctl >> (21 - i)) & 1;
        int mx[kRows][kCols] = {};
        auto word = [&](int ch, int ix0, auto&& bitsOut) {   // DPCM of one block for a channel: returns the range and writes bits via bitsOut(sampleIdx, deltaBits)
            const int lo = A ? -16384 : -32768, hi = A ? 16383 : 32767, wl = A ? 8 : 11, base = A ? 128 : 32;
            auto target = [&](int k) { const auto& v = pcm[ch]; const long ix = (long)b * spb + k; const int s = ix < (long)v.size() ? v[ix] : 0; return A ? (int)std::lround(s / 2.0) : s; };
            int chosen = A ? 0 : 0; std::vector<int> best;
            for (int r = A ? 7 : 5; r >= 0; r--) {
                const int mult = base >> r; int v = value[ch]; bool clip = false; std::vector<int> d(spb);
                for (int k = 0; k < spb; k++) {
                    const int pred = v - v / 16, err = target(k) - pred;
                    int dd = (int)std::lround((double)err / mult);
                    const int dmax = (1 << (wl - 1)) - 1, dmin = -(1 << (wl - 1));
                    if (dd > dmax || dd < dmin) { clip = true; dd = std::clamp(dd, dmin, dmax); }
                    d[k] = dd; v = std::clamp(pred + dd * mult, lo, hi);
                }
                chosen = r; best = d;
                if (!clip) break;
            }
            (void)ix0;
            int v = value[ch]; const int mult = base >> chosen;
            for (int k = 0; k < spb; k++) { v = std::clamp(v - v / 16 + best[k] * mult, lo, hi); }
            value[ch] = v;
            bitsOut(chosen, best);
            return chosen;
        };
        for (int ch = 0; ch < nch; ch++) {
            const int wl = A ? 8 : 11;
            word(ch, 0, [&](int range, const std::vector<int>& d) {
                const int rcol = ch < 2 ? 0 : 33, roff = (ch & 1) ? 8 : 0;
                int rb[7] = {range & 1, (range >> 1) & 1, (range >> 2) & 1, 0, 0, 0, 0};
                rngEnc.encode(rb);
                for (int i = 0; i < 7; i++) mx[i + roff][rcol] = rb[i];
                for (int k = 0; k < spb; k++) {
                    int row, col;
                    if (A) { const int half = k / 16; row = k % 16; col = (ch == 0 ? 1 : ch == 1 ? 17 : ch == 2 ? 34 : 50) + (half ? (ch < 2 ? 8 : 8) : 0); }
                    else { const int t = k / 16; row = k % 16; col = (ch == 0 ? 1 : 34) + 11 * t; }
                    for (int j = 0; j < wl; j++) mx[row][col + j] = (d[k] >> (wl - 1 - j)) & 1;
                }
            });
        }
        for (int j = 0; j < kRows; j++) rowEnc.encode(mx[j]);
        for (int i = 0; i < kCols; i++) for (int j = 0; j < kRows; j++) bl[38 + i * kRows + j] = (uint8_t)mx[j][i];
    }
    // interleave: in[s] = o[s + 1350 * (s mod 25)]; 3 bits per symbol, symbols row by row.
    std::vector<float> sound((size_t)frames * kSoundRows * kW, 128.f);
    long s = 0;
    for (int f = 0; f < frames; f++) {
        for (int row = 0; row < kSoundRows; row++) {
            std::vector<float> u(kConvW, 128.f);
            for (int col = rowStart(row); col < 9 + 348; col += 2) {
                int sym = 0;
                int bits[3];
                for (int k = 0; k < 3; k++, s++) bits[k] = o[(size_t)(s + (long)kBlock * (s % kStages))];
                for (int i = 0; i < 8; i++) if (kSymBits[i][0] == bits[0] && kSymBits[i][1] == bits[1] && kSymBits[i][2] == bits[2]) sym = i;
                const int ix = sym < 3 ? 0 : sym < 5 ? 1 : 2, jx = sym < 3 ? sym : sym < 5 ? (sym == 3 ? 0 : 2) : sym - 5;
                u[col] = 28.f + 100 * ix; u[col + 1] = 28.f + 100 * jx;
            }
            rowUp(u.data(), &sound[((size_t)f * kSoundRows + row) * kW], encFilter());
        }
    }
    return sound;
}

void museAudioInsert(float* frame, const float* sound) {
    for (int row = 0; row < kSoundRows; row++) std::copy(sound + (size_t)row * kW, sound + (size_t)(row + 1) * kW, frame + (size_t)sourceRow(row) * kW);
}

} // namespace dect2::muse
