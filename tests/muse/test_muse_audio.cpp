// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// MUSE sound: tone and chirp through the encoder, a noisy channel and the decoder, both modes; then symbol errors the BCH must repair.
#include "dect2/muse/muse_audio.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2::muse;

// SNR of decoded channel `ch` against the reference at the best lag (decoded sample m is reference sample m + lag). Coarse search: normalised correlation over a short
// span at every lag; fine: the exact SNR over the full span at the few best lags and their neighbours.
static double snrAt(const std::vector<int16_t>& ref, const std::vector<int16_t>& dec, int nch, int ch, int span, long lag) {
    const long nd = (long)dec.size() / nch;
    double se = 0, ss = 0; long n = 0;
    for (long m = nd / 4; m < nd / 4 + span && m < nd; m++) {
        const long r = m + lag; if (r < 0 || r >= (long)ref.size()) break;
        const double e = dec[m * nch + ch] - ref[r]; se += e * e; ss += (double)ref[r] * ref[r]; n++;
    }
    return (n < span / 2 || se <= 0) ? -99 : 10 * std::log10(ss / se);
}

static double snrDb(const std::vector<int16_t>& ref, const std::vector<int16_t>& dec, int nch, int ch, int span) {
    const long nd = (long)dec.size() / nch;
    const int cs = 400;
    std::vector<std::pair<double, long>> cand;
    for (long lag = 0; lag < 20000; lag++) {
        double dot = 0, ss = 0; long n = 0;
        for (long m = nd / 4; m < nd / 4 + cs && m < nd; m++) {
            const long r = m + lag; if (r >= (long)ref.size()) break;
            dot += (double)dec[m * nch + ch] * ref[r]; ss += (double)ref[r] * ref[r]; n++;
        }
        if (n < cs / 2 || ss <= 0) continue;
        cand.push_back({dot / std::sqrt(ss), lag});
    }
    std::sort(cand.begin(), cand.end(), [](auto& x, auto& y) { return x.first > y.first; });
    double best = -99;
    for (size_t i = 0; i < cand.size() && i < 6; i++)
        for (long d = -1; d <= 1; d++) best = std::max(best, snrAt(ref, dec, nch, ch, span, cand[i].second + d));
    return best;
}

int main() {
    int fails = 0;
    std::mt19937 rng(7);
    for (int m = 0; m < 2; m++) {
        const AudioMode mode = m ? AudioMode::B : AudioMode::A;
        const int nch = audioChannels(mode), rate = audioRate(mode), frames = 14;
        const long len = (long)frames * 45000 / 1350 * audioSamplesPerBlock(mode);
        std::vector<std::vector<int16_t>> pcm(nch, std::vector<int16_t>(len));
        for (int c = 0; c < nch; c++) for (long i = 0; i < len; i++) {
            const double t = (double)i / rate;
            const double v = c % 2 == 0 ? std::sin(2 * M_PI * 1000.0 * t) : std::sin(2 * M_PI * (300.0 * t + 0.5 * 3000.0 * t * t));   // 1 kHz tone / chirp 300 Hz up
            pcm[c][i] = (int16_t)std::lround(8000 * v);
        }
        const std::vector<float> sound = museAudioEncode(mode, pcm, frames);
        for (int pass = 0; pass < 3; pass++) {   // 0 noise only, 1 noise + symbol errors, 2 a lost frame
            MuseAudioDecoder dec;
            std::normal_distribution<float> nz(0.f, pass == 0 ? 8.f : 6.f);
            std::vector<float> fr((size_t)kH * kW, 128.f);
            for (int f = 0; f < frames; f++) {
                std::vector<float> snd(sound.begin() + (size_t)f * kSoundRows * kW, sound.begin() + (size_t)(f + 1) * kSoundRows * kW);
                for (float& v : snd) v += nz(rng);
                if (pass == 1) for (int k = 0; k < 40; k++) snd[rng() % snd.size()] += (rng() & 1) ? 90.f : -90.f;   // wrong symbols
                if (pass == 2 && f == frames / 2) for (float& v : snd) v = 128.f;
                museAudioInsert(fr.data(), snd.data());
                dec.feedFrame(fr.data());
            }
            const std::vector<int16_t> out = dec.take();
            const MuseAudioStats st = dec.stats();
            std::printf("mode %c pass %d: %zu samples, mode %d, corrected rows %llu bad %llu erased %llu\n", m ? 'B' : 'A', pass, out.size() / nch, (int)st.mode,
                        (unsigned long long)st.rowsCorrected, (unsigned long long)st.rowsBad, (unsigned long long)st.erased);
            if (st.mode != mode || out.empty()) { fails++; std::printf("  mode not found\n"); continue; }
            for (int c = 0; c < 2; c++) {
                const double s = snrDb(pcm[c], out, nch, c, 3000);
                std::printf("  channel %d (%s): SNR %.1f dB\n", c, c ? "chirp" : "tone", s);
                const double need = pass == 1 && m == 0 ? 12.0 : 30.0;   // mode A: 40 wrong symbols a frame also hit the range bits of some blocks (about 250 erased samples held), so less is asked
                if (pass != 2 && s < need) { fails++; std::printf("  below %.0f dB\n", need); }
            }
            if (pass == 1 && st.rowsCorrected == 0) { fails++; std::printf("  BCH corrected nothing\n"); }
            if (pass == 2 && st.erased == 0 && st.rowsBad == 0) { fails++; std::printf("  lost frame not noticed\n"); }
        }
    }
    std::printf("muse audio: %d failures\n", fails);
    return fails ? 1 : 0;
}
