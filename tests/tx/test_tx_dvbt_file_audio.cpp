// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// #722, the whole DVB-T chain: a transport stream file of 3 Mbit/s with a 997 Hz tone goes through TxRequest::file -> makeTxGenerator ("dvbt") -> IQ ->
// DvbtReceiver -> the transport stream the receiver delivers, which is written out and decoded. The sound must be the tone for the whole run (before and
// after the file loops), the audio PES must keep a steady, rising PTS, differ over time (not one fragment repeated) and the PMT must list the audio stream.
// Without the pacing of the file by its own PCR the generator took the file at the channel's speed (about 18 Mbit/s here) and the sound repeated as garbage.
#include "dect2/dvbt/dvbt_rx.h"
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
#include <set>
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

// the payload bytes of one PID in order, and the continuity-counter gaps and packet count on it
static void pidStream(const std::string& path, int pid, std::vector<uint8_t>& bytes, int& ccGaps, int& packets) {
    bytes.clear(); ccGaps = 0; packets = 0;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    uint8_t pk[188];
    int last = -1;
    while (fread(pk, 1, 188, f) == 188) {
        if (pk[0] != 0x47 || (((pk[1] & 0x1F) << 8) | pk[2]) != pid) continue;
        const int afc = (pk[3] >> 4) & 3, cc = pk[3] & 15;
        if (!(afc & 1)) continue;
        if (last >= 0 && cc != ((last + 1) & 15)) ccGaps++;
        last = cc; packets++;
        for (int i = (afc & 2) ? 5 + pk[4] : 4; i < 188; i++) bytes.push_back(pk[i]);
    }
    fclose(f);
}

int main() {
    const TmpPath wav = tmpPath("onair_tx_dvbt_audio_722.wav"), inPath = tmpPath("onair_tx_dvbt_audio_722_in.ts"), outPath = tmpPath("onair_tx_dvbt_audio_722_out.ts");
    CHECK(writeTone(wav, 48000, 20.0), "could not write the tone file");
    {   // the user's file: one programme, the tone, 3 Mbit/s, 2 s
        SynthMedia m; m.audio = wav;
        SynthMediaScope scope(m);
        DemoTsIdentity id;
        DemoTsService s; s.name = "FILE"; id.programmes.push_back(s);
        auto src = demoTsSource(3e6, id);
        FILE* f = fopen(inPath, "wb");
        CHECK(f != nullptr, "could not write the file");
        if (!f) return testSummary("tx_dvbt_file_audio");
        uint8_t pk[188];
        for (int i = 0; i < (int)(3e6 / 8 / 188 * 2); i++) { src(pk); fwrite(pk, 1, 188, f); }
        fclose(f);
    }
    const TxModeSpec* m = txModeById("dvbt");
    CHECK(m != nullptr, "the DVB-T transmit mode");
    if (!m) return testSummary("tx_dvbt_file_audio");
    TxRequest r; r.modeId = "dvbt"; r.file = inPath;
    r.synth.dvbtMode = 0; r.synth.dvbtGuard = 0; r.synth.dvbtMod = 2; r.synth.dvbtRate = 1;   // 2K, 1/32, 64-QAM, 2/3: far above the file's rate
    std::string err;
    const double fs = 64e6 / 7;
    auto g = makeTxGenerator(*m, r, fs, err);
    CHECK(g, "generator: %s", err.c_str());
    if (!g) return testSummary("tx_dvbt_file_audio");
    printf("file note: %s\n", r.fileNote.c_str());
    DvbtReceiver rx;
    rx.configure(g->sampleRate(), 8.0);
    FILE* out = fopen(outPath, "wb");
    CHECK(out != nullptr, "could not write the output");
    if (!out) return testSummary("tx_dvbt_file_audio");
    uint64_t good = 0, bad = 0;
    rx.setPacketCallback([&](const uint8_t* p, size_t n, double) {
        for (size_t i = 0; i < n; i++) {
            const uint8_t* k = p + i * 188;
            if (k[1] & 0x80) { bad++; continue; }
            good++;
            fwrite(k, 1, 188, out);
        }
    });
    const double seconds = 5.0;
    std::vector<cf32> buf(1 << 16);
    for (double t = 0; t < seconds; t += (double)buf.size() / g->sampleRate()) { g->generate(buf.data(), buf.size()); rx.feed(buf.data(), buf.size()); }
    fclose(out);
    printf("receiver: %llu good packets, %llu bad\n", (unsigned long long)good, (unsigned long long)bad);
    CHECK(good > 1000 && bad < good / 20, "the receiver decodes the transmitted stream: %llu good, %llu bad", (unsigned long long)good, (unsigned long long)bad);

    // the audio PES: PTS rising steadily, payloads that differ, and the PMT naming the audio stream
    FILE* f = fopen(outPath, "rb");
    uint8_t pk[188];
    int audioPid = -1, pmtPid = -1;
    bool pmtAudio = false;
    long long ptsLast = -1;
    int ptsBad = 0, pesCount = 0;
    std::set<uint32_t> payloadHashes;
    while (fread(pk, 1, 188, f) == 188) {
        const int pid = ((pk[1] & 0x1F) << 8) | pk[2], afc = (pk[3] >> 4) & 3;
        int pos = (afc & 2) ? 5 + pk[4] : 4;
        if (!(afc & 1) || pos >= 188) continue;
        if (pid == 0 && (pk[1] & 0x40) && pos + 13 < 188) { const uint8_t* q = pk + pos + 1 + pk[pos]; if (q[0] == 0) pmtPid = ((q[10] & 0x1F) << 8) | q[11]; }
        if (pmtPid >= 0 && pid == pmtPid && (pk[1] & 0x40)) {
            const uint8_t* q = pk + pos + 1 + pk[pos];
            if (q + 12 < pk + 188 && q[0] == 2) {
                const int len = ((q[1] & 15) << 8) | q[2], pil = ((q[10] & 15) << 8) | q[11];
                for (int i = 12 + pil; i + 5 <= 3 + len - 4 && q + i + 5 <= pk + 188; i += 5 + (((q[i + 3] & 15) << 8) | q[i + 4]))
                    if (q[i] == 0x03 || q[i] == 0x04 || q[i] == 0x0F || q[i] == 0x11) { pmtAudio = true; audioPid = ((q[i + 1] & 0x1F) << 8) | q[i + 2]; }
            }
        }
        if (audioPid >= 0 && pid == audioPid && (pk[1] & 0x40) && pos + 14 <= 188 && !pk[pos] && !pk[pos + 1] && pk[pos + 2] == 1 && (pk[pos + 7] & 0x80)) {
            const uint8_t* q = pk + pos + 9;
            const long long v = (((long long)(q[0] >> 1) & 7) << 30) | ((long long)q[1] << 22) | (((long long)q[2] >> 1) << 15) | ((long long)q[3] << 7) | (q[4] >> 1);
            if (ptsLast >= 0 && (v <= ptsLast || v - ptsLast > 90000 / 2)) ptsBad++;
            ptsLast = v;
            pesCount++;
            uint32_t h = 2166136261u;
            for (int i = pos + 14; i < 188; i++) h = (h ^ pk[i]) * 16777619u;
            if (pesCount <= 60) payloadHashes.insert(h);   // the file is 2 s (about 75 audio PES): compare one pass, the file then loops
        }
    }
    fclose(f);
    printf("audio PID %d, %d PES starts, %zu distinct payloads, PTS jumps %d\n", audioPid, pesCount, payloadHashes.size(), ptsBad);
    {   // the stream's own clock must run at real time: the PCR span against the 5 s of signal (unpaced, the 3 Mbit/s file ran about 8 times too fast)
        FILE* g2 = fopen(outPath, "rb");
        int pcrPid = -1;
        int64_t first = -1, prev = -1, unwrap = 0, last = 0;
        const int64_t wrap = (1LL << 33) * 300;
        while (g2 && fread(pk, 1, 188, g2) == 188) {
            if (!(pk[3] & 0x20) || pk[4] < 7 || !(pk[5] & 0x10)) continue;
            const int pid = ((pk[1] & 0x1F) << 8) | pk[2];
            if (pcrPid < 0) pcrPid = pid;
            if (pid != pcrPid) continue;
            int64_t t = (((int64_t)pk[6] << 25) | ((int64_t)pk[7] << 17) | ((int64_t)pk[8] << 9) | ((int64_t)pk[9] << 1) | (pk[10] >> 7)) * 300 + (((pk[10] & 1) << 8) | pk[11]);
            if (prev >= 0 && t + unwrap < prev - wrap / 2) unwrap += wrap;
            t += unwrap; prev = t; if (first < 0) first = t; last = t;
        }
        if (g2) fclose(g2);
        const double span = first >= 0 ? (double)(last - first) / 27e6 : 0;
        printf("PCR span %.2f s in %.1f s of signal\n", span, seconds);
        CHECK(span > 0.85 * (seconds - 1.2) && span < 1.02 * seconds, "the PCR clock runs at real time: %.2f s in %.1f s of signal", span, seconds);
    }
    CHECK(pmtAudio, "the PMT lists the audio stream");
    CHECK(pesCount > 50, "audio PES packets arrive: %d", pesCount);
    CHECK(ptsBad == 0, "audio PTS rises steadily: %d jumps", ptsBad);
    CHECK((int)payloadHashes.size() > std::min(pesCount, 60) * 9 / 10, "the audio payloads differ over time, not one fragment repeated: %zu of %d", payloadHashes.size(), std::min(pesCount, 60));

    {   // the audio bytes that come out are the audio bytes that went in: no packet lost, repeated or reordered
        std::vector<uint8_t> A, B;
        int gA = 0, nA = 0, gB = 0, nB = 0;
        pidStream(inPath, audioPid, A, gA, nA);
        pidStream(outPath, audioPid, B, gB, nB);
        printf("audio packets: file %d (cc gaps %d), received %d (cc gaps %d)\n", nA, gA, nB, gB);
        size_t at = 0;
        bool found = false;
        if (B.size() > 1400 && A.size() > 400)
            for (; at + 200 < A.size() && !found; at++) found = memcmp(&A[at], &B[1000], 200) == 0;
        size_t same = 0;
        if (found) { at--; while (same < B.size() - 1000 && at + same < A.size() && A[at + same] == B[1000 + same]) same++; }
        printf("received audio bytes from 1000 match the file from %zu for %zu bytes (the file's pass has %zu)\n", at, same, A.size() - at);
        CHECK(gB == 0, "no continuity gaps on the audio PID: %d", gB);
        CHECK(found && same + 400 >= A.size() - at, "the audio bytes of the first pass equal the file's: %zu of %zu", same, A.size() - at);
    }

    std::vector<int> rates;
    const auto aud = decodeAudio(outPath, rates);
    CHECK(aud.size() == 1, "one audio stream: %zu", aud.size());
    if (!aud.empty()) {
        CHECK(aud[0].size() > 48000u * 3, "audio decoded for most of the run: %zu samples", aud[0].size());
        if (aud[0].size() > 48000u * 3) {
            // the tone is judged in windows of 0.1 s, each with its own phase: the file's 2 s hold no whole number of MP2 frames, so the tone
            // restarts at a new phase at every loop seam (an unbroken sine over the whole run cannot fit that, whatever the stream does)
            const size_t n = aud[0].size(), win = (size_t)rates[0] / 10;
            size_t bad = 0, total = 0;
            for (size_t a = 4800; a + win <= n - 4800; a += win) { total++; if (residual(aud[0], rates[0], a, a + win) > 0.05) bad++; }
            printf("windows of 0.1 s that are not the %.0f Hz tone: %zu of %zu (a loop seam spoils at most one in %d)\n", kHz, bad, total, 20);
            CHECK(total > 20 && bad * 8 <= total, "the sound is the tone: %zu of %zu windows are something else", bad, total);
        }
    }
    std::remove(wav); std::remove(inPath); std::remove(outPath);
    return testSummary("tx_dvbt_file_audio");
}
