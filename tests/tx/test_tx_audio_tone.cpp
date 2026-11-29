// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// #722: a DVB-T transmitter carrying the user's own sound sent garbage that repeated instead of the sound, while the video was fine. The
// demo transport stream gave every programme the same reader of the sound file, so each programme heard only every n-th piece of it.
// A 997 Hz tone goes in as the sound of a two-programme multiplex; the transport stream is demultiplexed and decoded with FFmpeg, and every
// programme's audio must be that one tone, without jumps (a least-squares sine fit leaves almost nothing over).
#include "dect2/tv/demo_ts.h"
#include "dect2/source/synth_media.h"
#include "../common/tmp_path.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "../common/test_util.h"
using namespace dect2;

static const double kHz = 997.0;

static bool writeTone(const std::string& p, int rate, double seconds) {
    FILE* f = fopen(p.c_str(), "wb");
    if (!f) return false;
    const uint32_t n = (uint32_t)std::llround(seconds * rate), ds = n * 2, rs = 36 + ds, fl = 16, sr = (uint32_t)rate, br = (uint32_t)rate * 2;
    const uint16_t ch = 1, bps = 16, fmt = 1, ba = 2;
    fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fl, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bps, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&ds, 4, 1, f);
    for (uint32_t i = 0; i < n; i++) { const int16_t v = (int16_t)std::lround(0.5 * 32767 * std::sin(2 * M_PI * kHz * i / rate)); fwrite(&v, 2, 1, f); }
    fclose(f);
    return true;
}

// the left channel of every audio stream of the file, keyed by stream order
static std::vector<std::vector<float>> decodeAudio(const std::string& path, std::vector<int>& rates) {
    std::vector<std::vector<float>> out;
    AVFormatContext* ic = nullptr;
    if (avformat_open_input(&ic, path.c_str(), nullptr, nullptr) < 0) return out;
    avformat_find_stream_info(ic, nullptr);
    std::vector<AVCodecContext*> cx(ic->nb_streams, nullptr);
    std::vector<int> slot(ic->nb_streams, -1);
    for (unsigned i = 0; i < ic->nb_streams; i++) {
        if (ic->streams[i]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        const AVCodec* c = avcodec_find_decoder(ic->streams[i]->codecpar->codec_id);
        if (!c) continue;
        cx[i] = avcodec_alloc_context3(c);
        avcodec_parameters_to_context(cx[i], ic->streams[i]->codecpar);
        if (avcodec_open2(cx[i], c, nullptr) < 0) { avcodec_free_context(&cx[i]); continue; }
        slot[i] = (int)out.size(); out.emplace_back(); rates.push_back(cx[i]->sample_rate);
    }
    AVPacket* pk = av_packet_alloc(); AVFrame* fr = av_frame_alloc();
    while (av_read_frame(ic, pk) >= 0) {
        const int si = pk->stream_index;
        if (slot[si] >= 0 && avcodec_send_packet(cx[si], pk) >= 0)
            while (avcodec_receive_frame(cx[si], fr) >= 0) {
                auto& v = out[(size_t)slot[si]];
                for (int i = 0; i < fr->nb_samples; i++) {
                    if (fr->format == AV_SAMPLE_FMT_S16) v.push_back(((int16_t*)fr->data[0])[i * fr->ch_layout.nb_channels] / 32768.f);
                    else if (fr->format == AV_SAMPLE_FMT_S16P) v.push_back(((int16_t*)fr->data[0])[i] / 32768.f);
                    else if (fr->format == AV_SAMPLE_FMT_FLTP) v.push_back(((float*)fr->data[0])[i]);
                    else if (fr->format == AV_SAMPLE_FMT_FLT) v.push_back(((float*)fr->data[0])[i * fr->ch_layout.nb_channels]);
                }
            }
        av_packet_unref(pk);
    }
    av_packet_free(&pk); av_frame_free(&fr);
    for (auto* c : cx) if (c) avcodec_free_context(&c);
    avformat_close_input(&ic);
    return out;
}

// the share of the signal's energy that a sine of kHz (any phase and amplitude) does not explain
static double residual(const std::vector<float>& x, int rate, size_t from, size_t to) {
    double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0, xx = 0;
    for (size_t i = from; i < to; i++) {
        const double w = 2 * M_PI * kHz * (double)i / rate, c = std::cos(w), s = std::sin(w);
        cc += c * c; ss += s * s; cs += c * s; xc += x[i] * c; xs += x[i] * s; xx += (double)x[i] * x[i];
    }
    const double det = cc * ss - cs * cs;
    const double a = (xc * ss - xs * cs) / det, b = (xs * cc - xc * cs) / det;
    const double explained = a * xc + b * xs;
    return xx > 0 ? std::max(0.0, (xx - explained) / xx) : 1.0;
}

int main() {
    const TmpPath wav = tmpPath("onair_tx_audio_tone_722.wav"), tsPath = tmpPath("onair_tx_audio_tone_722.ts");
    CHECK(writeTone(wav, 48000, 20.0), "could not write the tone file");
    SynthMedia m; m.audio = wav;
    SynthMediaScope scope(m);
    DemoTsIdentity id;
    for (const char* n : {"ONE", "TWO"}) { DemoTsService s; s.name = n; id.programmes.push_back(s); }
    auto src = demoTsSource(8e6, id);
    FILE* f = fopen(tsPath, "wb");
    CHECK(f != nullptr, "could not write the transport stream");
    if (!f) return testSummary("tx_audio_tone");
    uint8_t pk[188];
    for (int i = 0; i < 8000000 / 8 / 188 * 10; i++) { src(pk); fwrite(pk, 1, 188, f); }   // 10 s of the channel
    fclose(f);
    std::vector<int> rates;
    const auto aud = decodeAudio(tsPath, rates);
    CHECK(aud.size() == 2, "two programmes, two audio streams: %zu", aud.size());
    for (size_t k = 0; k < aud.size(); k++) {
        CHECK(aud[k].size() > 48000u * 5, "programme %zu: audio decoded for 5 s or more: %zu samples", k, aud[k].size());
        if (aud[k].size() < 48000u * 5) continue;
        const double r = residual(aud[k], rates[k], 4800, 48000u * 5);
        printf("programme %zu: %zu samples, share not at %.0f Hz: %.4f\n", k, aud[k].size(), kHz, r);
        CHECK(r < 0.02, "programme %zu: the sound is not the tone (%.3f of its energy is something else)", k, r);
    }
    std::remove(wav); std::remove(tsPath);
    return testSummary("tx_audio_tone");
}
