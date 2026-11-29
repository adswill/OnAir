// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// #722: a transport stream file sent by the transmitter went out packet after packet at the channel's speed. A file at 3 Mbit/s on an 8 Mbit/s
// channel played 2.7 times too fast: the picture recovered, the sound came out as repeating garbage. Now the file's packets are spaced by its own
// PCR clock with null packets between, and when the file ends it goes on with PCR, PTS and continuity counters carried on.
// A one-programme file with a 997 Hz tone at 3 Mbit/s goes through txOpenMpegTs onto an 8 Mbit/s channel for 10 s (the file is 4 s long, so it loops
// twice): the sound decodes as the tone before and after the loop point, the stream lasts 10 s on its own clock, and PCR, audio PTS and continuity
// counters do not jump.
#include "dect2/tv/demo_ts.h"
#include "dect2/source/synth_media.h"
#include "dect2/tx/tx.h"
#include "../common/tmp_path.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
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
    const TmpPath wav = tmpPath("onair_tx_file_pace_722.wav"), inPath = tmpPath("onair_tx_file_pace_722_in.ts"), outPath = tmpPath("onair_tx_file_pace_722_out.ts");
    CHECK(writeTone(wav, 48000, 20.0), "could not write the tone file");
    {   // the user's file: one programme, the tone, 3 Mbit/s, 4 s
        SynthMedia m; m.audio = wav;
        SynthMediaScope scope(m);
        DemoTsIdentity id;
        DemoTsService s; s.name = "FILE"; id.programmes.push_back(s);
        auto src = demoTsSource(3e6, id);
        FILE* f = fopen(inPath, "wb");
        CHECK(f != nullptr, "could not write the file");
        if (!f) return testSummary("tx_file_pace");
        uint8_t pk[188];
        for (int i = 0; i < (int)(3e6 / 8 / 188 * 4); i++) { src(pk); fwrite(pk, 1, 188, f); }
        fclose(f);
    }
    std::function<void(uint8_t*)> raw;
    std::string note;
    TsFilePace pace;
    CHECK(txOpenMpegTs(inPath, raw, note, &pace) && raw && pace.atRate, "the file opens: %s", note.c_str());
    if (!pace.atRate) return testSummary("tx_file_pace");
    printf("file rate %.3f Mbit/s\n", pace.fileBps / 1e6);
    CHECK(std::fabs(pace.fileBps - 3e6) < 0.1e6, "the file's own rate is read from its PCR: %.3f Mbit/s", pace.fileBps / 1e6);
    const double ch = 8e6;
    auto src = pace.atRate(ch);
    CHECK((bool)src, "the paced source");
    FILE* f = fopen(outPath, "wb");
    CHECK(f != nullptr, "could not write the output");
    if (!f) return testSummary("tx_file_pace");
    uint8_t pk[188];
    for (int i = 0; i < (int)(ch / 8 / 188 * 10); i++) { src(pk); fwrite(pk, 1, 188, f); }   // 10 s of the channel
    fclose(f);

    // the stream on its own clock: PCR, audio PTS, continuity
    f = fopen(outPath, "rb");
    std::map<int, int> cc;
    int pcrPid = -1, ccBad = 0, pcrBad = 0, ptsBad = 0;
    long long pcrFirst = -1, pcrLast = -1, ptsLast = -1;
    int audioPid = -1;
    while (fread(pk, 1, 188, f) == 188) {
        const int pid = ((pk[1] & 0x1F) << 8) | pk[2], afc = (pk[3] >> 4) & 3;
        if (pid != 0x1FFF) {
            if (cc.count(pid) && (afc & 1) && ((pk[3] & 15) != ((cc[pid] + 1) & 15)) && (pk[3] & 15) != cc[pid]) ccBad++;
            if (afc & 1) cc[pid] = pk[3] & 15;
        }
        int pos = 4;
        if (afc & 2) {
            if (pk[4] >= 7 && (pk[5] & 0x10) && (pcrPid < 0 || pcrPid == pid)) {
                pcrPid = pid;
                const long long base = ((long long)pk[6] << 25) | ((long long)pk[7] << 17) | ((long long)pk[8] << 9) | ((long long)pk[9] << 1) | (pk[10] >> 7);
                const long long t = base * 300 + (((pk[10] & 1) << 8) | pk[11]);
                if (pcrFirst < 0) pcrFirst = t;
                else if (t <= pcrLast || t - pcrLast > 27000000 / 5) pcrBad++;
                pcrLast = t;
            }
            pos = 5 + pk[4];
        }
        if ((pk[1] & 0x40) && (afc & 1) && pos + 14 <= 188 && !pk[pos] && !pk[pos + 1] && pk[pos + 2] == 1 && (pk[pos + 3] & 0xE0) == 0xC0 && (pk[pos + 7] & 0x80)) {
            if (audioPid < 0) audioPid = pid;
            if (pid == audioPid) {
                const uint8_t* q = pk + pos + 9;
                const long long v = (((long long)(q[0] >> 1) & 7) << 30) | ((long long)q[1] << 22) | (((long long)q[2] >> 1) << 15) | ((long long)q[3] << 7) | (q[4] >> 1);
                if (ptsLast >= 0 && (v <= ptsLast || v - ptsLast > 90000 / 2)) ptsBad++;
                ptsLast = v;
            }
        }
    }
    fclose(f);
    const double span = (double)(pcrLast - pcrFirst) / 27e6;
    printf("PCR span %.3f s, continuity errors %d, PCR jumps %d, audio PTS jumps %d\n", span, ccBad, pcrBad, ptsBad);
    CHECK(span > 9.6 && span < 10.2, "10 s of channel last 10 s on the stream's own clock: %.3f s", span);
    CHECK(pcrBad == 0, "PCR does not jump at the loop point: %d", pcrBad);
    CHECK(ccBad == 0, "continuity counters carry on at the loop point: %d", ccBad);
    CHECK(audioPid >= 0 && ptsBad == 0, "audio PTS does not jump at the loop point: %d", ptsBad);

    std::vector<int> rates;
    const auto aud = decodeAudio(outPath, rates);
    CHECK(aud.size() == 1, "one audio stream: %zu", aud.size());
    if (!aud.empty()) {
        CHECK(aud[0].size() > 48000u * 9, "audio decoded for most of the 10 s: %zu samples", aud[0].size());
        if (aud[0].size() > 48000u * 9) {
            const double r1 = residual(aud[0], rates[0], 4800, 48000u * 7 / 2), r2 = residual(aud[0], rates[0], 48000u * 9 / 2, 48000u * 19 / 2);
            printf("share not at %.0f Hz: before the loop %.4f, after %.4f\n", kHz, r1, r2);
            CHECK(r1 < 0.02, "the sound is the tone before the loop (%.3f of its energy is something else)", r1);
            CHECK(r2 < 0.02, "the sound is the tone after the loop (%.3f of its energy is something else)", r2);
        }
    }
    std::remove(wav); std::remove(inPath); std::remove(outPath);
    return testSummary("tx_file_pace");
}
