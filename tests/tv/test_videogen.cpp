// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Digital video generator (Tools > Digital video generator), the parts without a window:
//  1. the bitrate estimate: the suggestion follows resolution, frame rate, codec and frame types; the TS budget adds up; the mux rate covers it
//  2. the encoder settings: the encoders found really open, MPEG-2 is the fallback, the capabilities that grey out the controls
//  3. the saved settings and overlay layout come back the same; snapping; the fit plans (letterbox, crop)
//  4. the overlay is drawn and laid on the picture
//  5. a .ts file from a still picture (MPEG-2 + MP2, two audio tracks, set service ID and PIDs): PAT, PMT, SDT name, length and mux rate
//  6. the same with H.264 when this FFmpeg has an H.264 encoder; every encoder found (hardware ones too) with the settings a user picks
//  7. UDP and RTP streaming to a local port: whole TS datagrams, RTP header with payload type 33
//  8. RTMP server input (#490): the listen address and the OBS settings; a sender (FFmpeg's RTMP client, as OBS) streams twice, the
//     generator shows its picture and sound, black and silence in between, and listens again after the first one stops
//  9. the transmitter's multiplex of several generators (#492): synthetic streams (new PIDs, PAT / PMT / SDT with good CRCs, continuity,
//     each input keeps its share so its PCRs still match the packet times), then two real generators read back by FFmpeg as two programmes
// Run from the source root (the overlay font is third_party/fonts/Inter-Medium.ttf).
#include "dect2/audio/audioin.h"
#include "dect2/tv/videogen.h"
#include "dect2/tv/videogen_rtmp.h"
#include "dect2/tv/ts_proto.h"
#include "dect2/tv/ts_remux.h"
#include "dect2/tx/tx.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <thread>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace dect2::vgen;
namespace fs = std::filesystem;

static int failures = 0;
static void fail(const char* fmt, ...) {   // one printf with a constant format, as Codacy wants
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::printf("FAIL: %s\n", b);
    failures++;
}
#define CHECK(c, ...) do { if (!(c)) fail(__VA_ARGS__); } while (0)

static std::vector<uint8_t> readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// a 400x300 colour picture as PPM (FFmpeg reads it as a one-frame image)
static void writePicture(const fs::path& p) {
    std::ofstream f(p, std::ios::binary);
    f << "P6\n400 300\n255\n";
    for (int y = 0; y < 300; y++)
        for (int x = 0; x < 400; x++) {
            const unsigned char px[3] = {(unsigned char)(x * 255 / 399), (unsigned char)(y * 255 / 299), (unsigned char)((x / 50 + y / 50) % 2 ? 220 : 30)};
            f.write((const char*)px, 3);
        }
}

// a picture of pure noise: the largest an MPEG-2 picture of this size gets, even at the encoder's lowest quality
static void writeNoise(const fs::path& p, int w, int h) {
    std::ofstream f(p, std::ios::binary);
    f << "P6\n" << w << " " << h << "\n255\n";
    uint32_t x = 12345;
    for (int i = 0; i < w * h * 3; i++) {
        x = x * 1664525u + 1013904223u;
        const char c = (char)(x >> 24);
        f.write(&c, 1);
    }
}

static bool hasEncoder(const char* name) {
    for (const EncoderInfo& e : videoEncoders()) if (e.name == name) return true;
    return false;
}

static void testEstimate() {
    Settings s;   // the spec's defaults: H.264, 720x576, 15 fps, I/P/B, AAC 96 kbit/s mono
    const int base = suggestVideoKbps(s);
    CHECK(base >= 900 && base <= 1100, "default suggestion %d kbit/s, expected about 1000", base);
    Settings lo = s; lo.width = 352; lo.height = 288;
    CHECK(suggestVideoKbps(lo) < base / 3, "CIF needs far less than 720x576 (%d vs %d)", suggestVideoKbps(lo), base);
    Settings f25 = s; f25.fps = 25;
    CHECK(suggestVideoKbps(f25) > base, "25 fps needs more than 15 fps");
    Settings hevc = s; hevc.videoEncoder = "libx265";
    Settings mp2v = s; mp2v.videoEncoder = "mpeg2video";
    CHECK(suggestVideoKbps(hevc) < base && base < suggestVideoKbps(mp2v), "HEVC < H.264 < MPEG-2 (%d, %d, %d)", suggestVideoKbps(hevc), base, suggestVideoKbps(mp2v));
    Settings intra = s; intra.frames = FrameTypes::IOnly;
    CHECK(suggestVideoKbps(intra) > 2 * base, "I-only needs much more");
    Settings manual = s; manual.autoBitrate = false; manual.videoKbps = 2500;
    CHECK(effectiveVideoKbps(manual) == 2500, "a set bitrate is kept");
    // MPEG-2 has a lowest bitrate per picture size (vbv_delay); the others only the 10 kbit/s floor
    Settings low = s; low.videoEncoder = "mpeg2video"; low.autoBitrate = false; low.videoKbps = 10; low.width = 640; low.height = 360; low.fps = 2;
    CHECK(macroblocks(640, 360) == 920, "640x360 is 40x23 macroblocks (%d)", macroblocks(640, 360));
    CHECK(minVideoKbps(low) == 150, "MPEG-2 640x360 minimum %d kbit/s, expected 150", minVideoKbps(low));
    CHECK(effectiveVideoKbps(low) == 150, "a set bitrate below the minimum is raised (%d)", effectiveVideoKbps(low));
    bool lowWarned = false;
    for (const std::string& w : checkSettings(low, estimate(low))) if (w.find("MPEG-2 minimum") != std::string::npos) lowWarned = true;
    CHECK(lowWarned, "a bitrate below the MPEG-2 minimum is warned about");
    Settings lowAuto = low; lowAuto.autoBitrate = true;
    CHECK(suggestVideoKbps(lowAuto) >= minVideoKbps(low), "the suggestion is never below the minimum");
    Settings lowH264 = low; lowH264.videoEncoder = "libx264";
    CHECK(minVideoKbps(lowH264) == 10 && effectiveVideoKbps(lowH264) == 10, "H.264 keeps 10 kbit/s");
    CHECK(!mpeg2CbrHeaders(640, 360, 150000) && mpeg2CbrHeaders(640, 360, 828000), "CBR headers from 900 bit/s per macroblock");

    const Budget b = estimate(s);
    CHECK(std::fabs(b.total - (b.video + b.audio + b.pesTs + b.psiSi)) < 1e-6, "total is the sum of its parts");
    CHECK(b.audio == 96, "one AAC track at 96 kbit/s, got %.0f", b.audio);
    CHECK(b.pesTs > b.video * 0.02 && b.pesTs < b.video * 0.15, "TS/PES overhead is a few per cent (%.1f)", b.pesTs);
    CHECK(b.suggestedMux >= b.peak && b.mux == b.suggestedMux, "the mux rate covers the peak");
    Settings vbr = s; vbr.rc = RateControl::ConstrainedVbr;
    CHECK(estimate(vbr).suggestedMux > b.suggestedMux, "constrained VBR needs peak headroom");
    Settings vo = s; vo.content = TsContent::VideoOnly;
    CHECK(estimate(vo).audio == 0 && audioTrackCount(vo) == 0, "video only has no audio");
    Settings multi = s; multi.content = TsContent::VideoMultiAudio; multi.audioTracks = 3;
    CHECK(estimate(multi).audio == 3 * 96, "three tracks");
    Settings fixedMux = s; fixedMux.autoMux = false; fixedMux.muxKbps = 500;
    const Budget fb = estimate(fixedMux);
    CHECK(fb.mux == 500, "a set mux rate is used");
    bool warned = false;
    for (const std::string& w : checkSettings(fixedMux, fb)) if (w.find("mux rate") != std::string::npos) warned = true;
    CHECK(warned, "a mux rate below the streams is warned about");
    CHECK(paramValue(Param::Resolution, s) == "720x576", "resolution text");
    CHECK(paramValue(Param::FrameRate, s) == "15 fps", "frame rate text");
    CHECK(paramValue(Param::Gop, s) == "2.0 s (30 frames)", "GOP text: %s", paramValue(Param::Gop, s).c_str());
}

static void testEncoders() {
    const auto& v = videoEncoders();
    CHECK(hasEncoder("mpeg2video"), "MPEG-2 video is always there");
    for (const EncoderInfo& e : v) CHECK(codecOf(e.name) == e.codec, "codec of %s", e.name.c_str());
    std::vector<EncoderInfo> only2;
    EncoderInfo m; m.name = "mpeg2video"; only2.push_back(m);
    CHECK(pickVideoEncoder("libx264", only2) == "mpeg2video", "falls back to MPEG-2");
    EncoderInfo nv; nv.name = "h264_nvenc"; nv.codec = Codec::H264; only2.push_back(nv);
    CHECK(pickVideoEncoder("libx264", only2) == "h264_nvenc", "another H.264 encoder before MPEG-2");
    const EncoderCaps x = capsOf("libx264"), m2 = capsOf("mpeg2video"), hw = capsOf("h264_nvenc");
    CHECK(x.preset && x.zeroLatency && x.profile && x.crf && x.bFrames, "x264 has every option");
    CHECK(!m2.preset && !m2.crf && !m2.profile && m2.bFrames, "MPEG-2: B-frames only");
    CHECK(!hw.preset && !hw.crf && hw.profile, "hardware H.264: profile, no x264 preset or CRF");
    CHECK(!capsOf("hevc_nvenc").bFrames && !capsOf("hevc_amf").bFrames, "hardware HEVC: no B-frames (older cards refuse them)");
    CHECK(!capsOf("h264_mf").bFrames && capsOf("h264_mf").profile && !capsOf("hevc_mf").bFrames, "Media Foundation: profile, no B-frames (pts < dts)");
    // the profile as each encoder takes it: FFmpeg's generic "profile" option knows no names, an encoder without its own takes the number
    CHECK(profileName("libx264", 2) == "high" && profileName("h264_nvenc", 0) == "baseline" && profileName("h264_qsv", 1) == "main", "profile names");
    CHECK(profileName("h264_amf", 0) == "constrained_baseline" && profileName("h264_amf", 2) == "high", "AMF calls Baseline constrained_baseline");
    CHECK(profileName("h264_mf", 1).empty() && profileName("libopenh264", 1).empty(), "Media Foundation and OpenH264: the number, not a name");
    for (const EncoderProblem& pr : videoEncoderProblems()) {
        CHECK(!pr.reason.empty(), "a reason for %s", pr.name.c_str());
        CHECK(!hasEncoder(pr.name.c_str()), "%s is listed and also does not work", pr.name.c_str());
    }
    for (const EncoderInfo& a : audioEncoders()) CHECK(audioCodecOf(a.name) == a.audio, "audio codec of %s", a.name.c_str());
    std::printf("video encoders:");
    for (const EncoderInfo& e : v) std::printf(" %s", e.name.c_str());
    std::printf("\naudio encoders:");
    for (const EncoderInfo& e : audioEncoders()) std::printf(" %s", e.name.c_str());
    std::printf("\n");
}

static void testSaveAndGeometry() {
    Settings s;
    s.videoEncoder = "mpeg2video"; s.fps = 12.5; s.width = 640; s.height = 360; s.serviceName = "Test"; s.autoPids = false; s.videoPid = 0x321;
    Settings r;
    loadSettings(saveSettings(s), r);
    CHECK(r.videoEncoder == s.videoEncoder && r.fps == s.fps && r.width == 640 && r.serviceName == "Test" && !r.autoPids && r.videoPid == 0x321, "settings round trip");

    Layout l;
    Block t; t.kind = BlockKind::Text; t.text = "two\nlines \\ here"; t.x = 0.25f; t.fontPx = 30;
    Block p; p.kind = BlockKind::Param; p.param = Param::MuxRate; p.text = "Mux";
    Block rl; rl.kind = BlockKind::Rolling; rl.text = "News"; rl.direction = 1; rl.charsPerSec = 2.5f;
    l.blocks = {t, p, rl};
    const Layout b = loadLayout(saveLayout(l));
    CHECK(b.blocks.size() == 3, "three blocks back");
    if (b.blocks.size() == 3) {
        CHECK(b.blocks[0].text == t.text && b.blocks[0].x == 0.25f && b.blocks[0].fontPx == 30, "text block round trip");
        CHECK(b.blocks[1].kind == BlockKind::Param && b.blocks[1].param == Param::MuxRate, "parameter block round trip");
        CHECK(b.blocks[2].direction == 1 && b.blocks[2].charsPerSec == 2.5f, "rolling block round trip");
    }

    // snapping: within the distance it lands on the other block's edge or the picture's, outside it stays
    const std::vector<Rect> others = {{100, 100, 50, 20}};
    Rect r1 = snapRect({153, 104, 40, 20}, others, 720, 576, 6);
    CHECK(r1.x == 150 && r1.y == 100, "snaps to the right side and the top (%.0f, %.0f)", r1.x, r1.y);
    Rect r2 = snapRect({300, 300, 40, 20}, others, 720, 576, 6);
    CHECK(r2.x == 300 && r2.y == 300, "no snap when far");
    Rect r3 = snapRect({3, 553, 40, 20}, {}, 720, 576, 6);
    CHECK(r3.x == 0 && r3.y == 556, "snaps to the picture's corner (%.0f, %.0f)", r3.x, r3.y);

    const FitPlan lb = fitPlan(640, 480, 1280, 720, Fit::Letterbox);
    CHECK(lb.dw == 960 && lb.dh == 720 && lb.dx == 160 && lb.dy == 0 && lb.sw == 640, "4:3 in 16:9 letterbox");
    const FitPlan cr = fitPlan(640, 480, 1280, 720, Fit::Crop);
    CHECK(cr.sw == 640 && cr.sh == 360 && cr.sy == 60 && cr.dw == 1280, "4:3 in 16:9 crop");
    const FitPlan st = fitPlan(640, 480, 1280, 720, Fit::Stretch);
    CHECK(st.sw == 640 && st.sh == 480 && st.dw == 1280 && st.dh == 720, "stretch uses all");

    CHECK(streamUrl(Output::Rtp, "192.168.1.20", 5000) == "rtp://192.168.1.20:5000", "RTP address");
    CHECK(streamUrl(Output::Udp, "192.168.1.20", 5000) == "udp://192.168.1.20:5000", "UDP address");
    CHECK(vlcOpenUrl(Output::Rtp, "192.168.1.20", 5000) == "rtp://@:5000", "VLC unicast");
    CHECK(vlcOpenUrl(Output::Udp, "239.1.1.1", 5000) == "udp://@239.1.1.1:5000", "VLC multicast");
}

static std::shared_ptr<const std::vector<uint8_t>> font() {
    auto f = std::make_shared<std::vector<uint8_t>>(readAll("third_party/fonts/Inter-Medium.ttf"));
    return f->empty() ? nullptr : f;
}

static void testOverlay() {
    OverlayRenderer r;
    const auto f = font();
    if (!f) { std::printf("overlay: font not found (run from the source root), text checks skipped\n"); return; }
    CHECK(r.setFont(f), "the font loads");
    Settings s;
    Layout l;
    Block t; t.kind = BlockKind::Text; t.text = "OnAir"; t.x = 0.1f; t.y = 0.1f; t.fontPx = 40; t.background = false;
    Block rl; rl.kind = BlockKind::Rolling; rl.text = "rolling text"; rl.x = 0; rl.y = 0.85f; rl.w = 1; rl.background = false;
    l.blocks = {t, rl};
    const Rect tr = r.blockRect(t, s, 720, 576);
    CHECK(tr.w > 80 && tr.h > 40, "text block size %.0fx%.0f", tr.w, tr.h);
    std::vector<uint8_t> a, b;
    r.render(l, s, 0.5, 720, 576, a);
    r.render(l, s, 3.0, 720, 576, b);
    size_t lit = 0, diff = 0;
    for (size_t i = 3; i < a.size(); i += 4) { lit += a[i] > 0; diff += a[i] != b[i]; }
    CHECK(lit > 200, "text is drawn (%zu pixels)", lit);
    CHECK(diff > 50, "the rolling text moves (%zu pixels changed)", diff);
    // the rolling text starts at the left edge going right: at t = 0.5 its right end is just inside the band
    std::vector<uint8_t> y(720 * 576, 16), u(360 * 288, 128), v(360 * 288, 128);
    OverlayRenderer::blendYuv420(a.data(), 720, 576, y.data(), 720, u.data(), 360, v.data(), 360);
    size_t bright = 0;
    for (uint8_t px : y) bright += px > 200;
    CHECK(bright > 100, "white text shows in the picture (%zu)", bright);
    // a PNG logo with transparency: drawn inside its box, the corners stay clear
    Block lg; lg.kind = BlockKind::Logo; lg.text = "assets/branding/OnAir-glyph-transparent-2048.png"; lg.x = 0.5f; lg.y = 0.5f; lg.w = 0.25f; lg.h = 0.25f;
    Layout ll; ll.blocks = {lg};
    std::vector<uint8_t> c;
    r.render(ll, s, 0, 720, 576, c);
    size_t in = 0, out = 0, partial = 0;
    for (int py = 0; py < 576; py++)
        for (int px = 0; px < 720; px++) {
            const uint8_t al = c[((size_t)py * 720 + px) * 4 + 3];
            const bool inside = px >= 360 && px < 540 && py >= 288 && py < 432;
            (inside ? in : out) += al > 0;
            partial += al > 0 && al < 255;
        }
    CHECK(in > 2000, "the PNG logo is drawn (%zu pixels)", in);
    CHECK(out == 0, "the logo stays in its box (%zu pixels outside)", out);
    CHECK(partial > 0 && c[((size_t)288 * 720 + 360) * 4 + 3] == 0, "transparency is kept");
    lg.text = "no/such/logo.png"; ll.blocks = {lg};
    r.render(ll, s, 0, 720, 576, c);
    size_t any = 0;
    for (size_t i = 3; i < c.size(); i += 4) any += c[i] > 0;
    CHECK(any == 0, "a missing logo file draws nothing");
    // files that are not a picture: an SVG (no SVG decoder is required), a cut-off PNG, random bytes. Nothing drawn, no crash.
    const fs::path bad = fs::temp_directory_path() / "onair_videogen_badlogo";
    fs::create_directories(bad);
    { std::ofstream f(bad / "logo.svg"); f << "<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10'><rect width='10' height='10'/></svg>"; }
    { const std::vector<uint8_t> png = readAll("assets/branding/OnAir-glyph-transparent-2048.png");
      std::ofstream f(bad / "cut.png", std::ios::binary); f.write((const char*)png.data(), (std::streamsize)std::min<size_t>(png.size(), 300)); }
    { std::ofstream f(bad / "noise.png", std::ios::binary); for (int i = 0; i < 4096; i++) f.put((char)(i * 131 + 7)); }
    for (const char* name : {"cut.png", "noise.png"}) {
        lg.text = (bad / name).string(); ll.blocks = {lg};
        r.render(ll, s, 0, 720, 576, c);
        any = 0;
        for (size_t i = 3; i < c.size(); i += 4) any += c[i] > 0;
        CHECK(any == 0, "a damaged logo file (%s) draws nothing", name);
    }
    lg.text = (bad / "logo.svg").string(); ll.blocks = {lg};
    r.render(ll, s, 0, 720, 576, c);   // drawn only when this FFmpeg has an SVG decoder (librsvg); must not crash either way
    std::error_code ec;
    fs::remove_all(bad, ec);
}

// PIDs and names from a transport stream file
struct TsInfo { std::set<int> pids; int program = -1, pmtPid = -1; std::vector<std::pair<int, int>> streams; size_t packets = 0; bool sync = true; };

static TsInfo parseTs(const std::vector<uint8_t>& d) {
    TsInfo t;
    if (d.size() % 188) t.sync = false;
    for (size_t o = 0; o + 188 <= d.size(); o += 188) {
        const uint8_t* p = &d[o];
        if (p[0] != 0x47) { t.sync = false; break; }
        t.packets++;
        const int pid = ((p[1] & 0x1F) << 8) | p[2];
        t.pids.insert(pid);
        const bool start = p[1] & 0x40;
        int off = 4;
        if (p[3] & 0x20) off += 1 + p[4];
        if (!(p[3] & 0x10) || !start || off >= 188) continue;
        off += 1 + p[off];   // pointer field
        if (pid == 0 && t.program < 0 && p[off] == 0x00) {
            t.program = (p[off + 8] << 8) | p[off + 9];
            t.pmtPid = ((p[off + 10] & 0x1F) << 8) | p[off + 11];
        } else if (pid == t.pmtPid && t.streams.empty() && p[off] == 0x02) {
            const int len = ((p[off + 1] & 0x0F) << 8) | p[off + 2];
            const int pil = ((p[off + 10] & 0x0F) << 8) | p[off + 11];
            int i = off + 12 + pil;
            const int end = off + 3 + len - 4;
            while (i + 5 <= end && i + 5 < 188) {
                t.streams.push_back({p[i], ((p[i + 1] & 0x1F) << 8) | p[i + 2]});
                i += 5 + (((p[i + 3] & 0x0F) << 8) | p[i + 4]);
            }
        }
    }
    return t;
}

static std::string serviceNameOf(const fs::path& p) {
    AVFormatContext* fc = nullptr;
    std::string n;
    if (avformat_open_input(&fc, p.string().c_str(), nullptr, nullptr) < 0) return n;
    avformat_find_stream_info(fc, nullptr);
    if (fc->nb_programs > 0) {
        const AVDictionaryEntry* e = av_dict_get(fc->programs[0]->metadata, "service_name", nullptr, 0);
        if (e) n = e->value;
    }
    avformat_close_input(&fc);
    return n;
}

static GenConfig pictureConfig(const fs::path& pic) {
    GenConfig c;
    c.source = Source::Picture;
    c.path = pic.string();
    c.audio = AudioSource::Tone;
    c.fit = Fit::Letterbox;
    c.enc.width = 352; c.enc.height = 288; c.enc.fps = 10;
    c.enc.audioEncoder = "mp2";
    c.font = font();
    Block t; t.kind = BlockKind::Param; t.param = Param::VideoBitrate; t.text = "Video";
    Block rl; rl.kind = BlockKind::Rolling; rl.text = "Test transmission"; rl.x = 0; rl.y = 0.85f; rl.w = 1; rl.fontPx = 20;
    c.overlay.blocks = {t, rl};
    return c;
}

static void testTsFile(const fs::path& dir, const fs::path& pic) {
    GenConfig c = pictureConfig(pic);
    c.output = Output::File;
    c.tsPath = (dir / "mpeg2.ts").string();
    c.seconds = 3;
    c.enc.videoEncoder = "mpeg2video";
    c.enc.content = TsContent::VideoMultiAudio; c.enc.audioTracks = 2;
    c.enc.serviceId = 0x1234; c.enc.serviceName = "Generator test";
    c.enc.autoPids = false; c.enc.pmtPid = 0x150; c.enc.videoPid = 0x200; c.enc.audioPid = 0x300;
    VideoGenerator g;
    std::string err;
    CHECK(g.start(c, err), "start: %s", err.c_str());
    CHECK(g.wait(60), "the file is finished in time");
    const GenStats st = g.stats();
    CHECK(st.error.empty() && st.finished, "no error: %s", st.error.c_str());
    CHECK(st.frames == 30, "30 frames (%llu)", (unsigned long long)st.frames);
    CHECK(st.videoEncoder == "mpeg2video" && st.audioEncoder == "mp2", "encoders used: %s %s", st.videoEncoder.c_str(), st.audioEncoder.c_str());
    const std::vector<uint8_t> d = readAll(c.tsPath);
    const TsInfo ti = parseTs(d);
    CHECK(ti.sync && ti.packets > 100, "whole TS packets (%zu)", ti.packets);
    CHECK(ti.program == 0x1234 && ti.pmtPid == 0x150, "PAT: program 0x%x on PMT PID 0x%x", ti.program, ti.pmtPid);
    bool video = false;
    int audio = 0;
    for (auto& s : ti.streams) {
        if (s.first == 0x02 && s.second == 0x200) video = true;
        if ((s.first == 0x03 || s.first == 0x04) && (s.second == 0x300 || s.second == 0x301)) audio++;
    }
    CHECK(video, "PMT: MPEG-2 video on PID 0x200");
    CHECK(audio == 2, "PMT: two MPEG audio tracks on 0x300 / 0x301 (%d)", audio);
    CHECK(ti.pids.count(0x11) == 1, "SDT present");
    CHECK(serviceNameOf(c.tsPath) == "Generator test", "service name in the SDT");
    // the mux rate holds: size / length within 10 % of the set rate
    const double kbps = (double)d.size() * 8 / 3.0 / 1000.0;
    const Budget b = estimate(c.enc);
    CHECK(std::fabs(kbps - b.mux) < b.mux * 0.1, "file rate %.0f kbit/s, mux rate %d", kbps, b.mux);
    CHECK(ti.pids.count(0x1FFF) == 1, "null packets fill the mux rate");
    std::printf("mpeg2.ts: %zu packets, %.0f kbit/s (mux %d)\n", ti.packets, kbps, b.mux);
}

static void testH264(const fs::path& dir, const fs::path& pic) {
    std::string enc;
    for (const EncoderInfo& e : videoEncoders()) if (e.codec == Codec::H264) { enc = e.name; break; }
    if (enc.empty()) { std::printf("H.264: no encoder in this FFmpeg, skipped\n"); return; }
    GenConfig c = pictureConfig(pic);
    c.output = Output::File;
    c.tsPath = (dir / "h264.ts").string();
    c.seconds = 2;
    c.enc.videoEncoder = enc;
    c.enc.audioEncoder = "aac";
    VideoGenerator g;
    std::string err;
    CHECK(g.start(c, err), "start H.264: %s", err.c_str());
    CHECK(g.wait(60), "the H.264 file is finished in time");
    const GenStats st = g.stats();
    CHECK(st.error.empty() && st.finished, "H.264 (%s): %s", enc.c_str(), st.error.c_str());
    const TsInfo ti = parseTs(readAll(c.tsPath));
    bool h264 = false, aac = false;
    for (auto& s : ti.streams) { h264 |= s.first == 0x1B; aac |= s.first == 0x0F; }
    CHECK(ti.sync && h264 && aac, "PMT: H.264 (0x1B) and AAC (0x0F) with %s", enc.c_str());
}

// Every encoder the list offers starts with what a user picks (720p, I/P/B, CBR, Main or Baseline): a hardware encoder that opened in
// the trial but refuses the real settings shows up here, on the computer that has it
static void testEveryEncoder(const fs::path& dir, const fs::path& pic) {
    for (const EncoderProblem& pr : videoEncoderProblems()) std::printf("not working here: %s: %s\n", pr.name.c_str(), pr.reason.c_str());
    for (const EncoderInfo& e : videoEncoders()) {
        for (int profile : {1, 0}) {
            if (profile == 0 && !capsOf(e.name).profile) continue;
            GenConfig c = pictureConfig(pic);
            c.output = Output::File;
            c.tsPath = (dir / ("every_" + e.name + ".ts")).string();
            c.seconds = 1;
            c.enc.width = 1280; c.enc.height = 720; c.enc.fps = 25;
            c.enc.frames = FrameTypes::IPB;
            c.enc.rc = RateControl::Cbr;
            c.enc.profile = profile;
            c.enc.videoEncoder = e.name;
            VideoGenerator g;
            std::string err;
            CHECK(g.start(c, err), "start %s: %s", e.name.c_str(), err.c_str());
            CHECK(g.wait(60), "%s is finished in time", e.name.c_str());
            const GenStats st = g.stats();
            CHECK(st.error.empty() && st.finished && st.frames == 25, "%s (profile %d): %s", e.name.c_str(), profile, st.error.c_str());
            CHECK(st.videoEncoder == e.name, "%s is used, not %s", e.name.c_str(), st.videoEncoder.c_str());
            std::printf("%s (%s, profile %d): %llu bytes%s%s\n", e.name.c_str(), e.hardware ? "hardware" : "software", profile,
                        (unsigned long long)st.bytes, st.notice.empty() ? "" : ", ", st.notice.c_str());
        }
    }
}

// packets per PID and the last time stamp of each stream (seconds), read back with libavformat
struct Streams { int videoFrames = 0, audioPackets = 0; double videoEnd = 0, audioEnd = 0; };

static Streams readStreams(const fs::path& p) {
    Streams r;
    AVFormatContext* fc = nullptr;
    if (avformat_open_input(&fc, p.string().c_str(), nullptr, nullptr) < 0) return r;
    avformat_find_stream_info(fc, nullptr);
    AVPacket* pk = av_packet_alloc();
    double v0 = -1, a0 = -1;
    while (av_read_frame(fc, pk) >= 0) {
        const AVStream* st = fc->streams[pk->stream_index];
        const double t = pk->pts == AV_NOPTS_VALUE ? -1 : (double)pk->pts * av_q2d(st->time_base);
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            r.videoFrames++;
            if (t >= 0) { if (v0 < 0) v0 = t; r.videoEnd = std::max(r.videoEnd, t - v0); }
        } else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            r.audioPackets++;
            if (t >= 0) { if (a0 < 0) a0 = t; r.audioEnd = std::max(r.audioEnd, t - a0); }
        }
        av_packet_unref(pk);
    }
    av_packet_free(&pk);
    avformat_close_input(&fc);
    return r;
}

// the mean luma of the first decoded picture of a file (16 is black), -1 when there is none
static double firstFrameLuma(const fs::path& p) {
    double mean = -1;
    AVFormatContext* fc = nullptr;
    if (avformat_open_input(&fc, p.string().c_str(), nullptr, nullptr) < 0) return mean;
    const AVCodec* c = nullptr;
    const int si = avformat_find_stream_info(fc, nullptr) >= 0 ? av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, &c, 0) : -1;
    AVCodecContext* dec = si >= 0 && c ? avcodec_alloc_context3(c) : nullptr;
    AVPacket* pk = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    if (dec && avcodec_parameters_to_context(dec, fc->streams[si]->codecpar) >= 0 && avcodec_open2(dec, c, nullptr) >= 0) {
        bool got = false;
        while (!got && av_read_frame(fc, pk) >= 0) {
            if (pk->stream_index == si && avcodec_send_packet(dec, pk) >= 0) got = avcodec_receive_frame(dec, fr) >= 0;
            av_packet_unref(pk);
        }
        if (!got && avcodec_send_packet(dec, nullptr) >= 0) got = avcodec_receive_frame(dec, fr) >= 0;
        if (got) {
            double sum = 0;
            for (int y = 0; y < fr->height; y++)
                for (int x = 0; x < fr->width; x++) sum += fr->data[0][(size_t)y * fr->linesize[0] + x];
            mean = sum / ((double)fr->width * fr->height);
        }
    }
    av_frame_free(&fr);
    av_packet_free(&pk);
    avcodec_free_context(&dec);
    avformat_close_input(&fc);
    return mean;
}

static bool encodeFile(GenConfig c, std::string& err) {
    VideoGenerator g;
    if (!g.start(c, err)) return false;
    if (!g.wait(120)) { err = "not finished in time"; return false; }
    err = g.stats().error;
    return err.empty() && g.stats().finished;
}

// The test generator: its copy of the transmitter's test picture at the output size, with overlay text on it
static void testGenerator(const fs::path& dir, const fs::path& pic) {
    // the picture itself: bars from white to black, a ramp from black to white, the same at any size
    for (int k = 0; k < 2; k++) {
        const int W = k ? 1280 : 640, H = k ? 720 : 360;
        std::vector<uint8_t> y((size_t)W * H), u((size_t)W * H / 4), v((size_t)W * H / 4);
        drawTestCard(y.data(), W, u.data(), W / 2, v.data(), W / 2, W, H, 0, 25, 1);
        CHECK(y[0] == 235 && y[(size_t)H / 2 * W + W - 1] == 16, "%dx%d colour bars: white to black (%d %d)", W, H, y[0], y[(size_t)H / 2 * W + W - 1]);
        drawTestCard(y.data(), W, u.data(), W / 2, v.data(), W / 2, W, H, 0, 25, 2);
        CHECK(y[0] == 16 && y[(size_t)W - 1] > 230 && u[0] == 128, "%dx%d grey ramp (%d %d)", W, H, y[0], y[(size_t)W - 1]);
        drawTestCard(y.data(), W, u.data(), W / 2, v.data(), W / 2, W, H, 12, 25, 0);
        int bar = 0;
        for (int x = 0; x < W; x++) bar += y[(size_t)(H - H / 20) * W + x] == 235;
        CHECK(bar > W * 0.4 && bar < W * 0.55, "%dx%d test card: the second bar is half way at frame 12 of 25 (%d)", W, H, bar);
    }

    GenConfig c = pictureConfig(pic);   // its encoder settings, without the picture and the overlay
    c.source = Source::Generator;
    c.path.clear();
    c.overlay.blocks.clear();
    c.pattern = 1;
    c.output = Output::File;
    c.seconds = 2;
    c.tsPath = (dir / "generator_plain.ts").string();
    std::string err;
    CHECK(encodeFile(c, err), "test generator without a path: %s", err.c_str());
    const TsInfo ti = parseTs(readAll(c.tsPath));
    CHECK(ti.sync && ti.packets > 50 && ti.streams.size() == 2, "test generator: a TS with video and audio (%zu packets, %zu streams)", ti.packets, ti.streams.size());
    const double plain = firstFrameLuma(c.tsPath);
    CHECK(std::fabs(plain - 125.5) < 6, "colour bars: mean luma near 125.5 (%.1f)", plain);
    Block cq; cq.kind = BlockKind::Text; cq.text = "CQ CQ CQ DE N0CALL"; cq.x = 0.05f; cq.y = 0.45f; cq.fontPx = 40;
    c.overlay.blocks = {cq};
    c.tsPath = (dir / "generator_cq.ts").string();
    CHECK(encodeFile(c, err), "test generator with overlay text: %s", err.c_str());
    const double withText = firstFrameLuma(c.tsPath);
    CHECK(withText >= 0 && std::fabs(withText - plain) > 1, "the overlay text changes the picture (%.1f against %.1f)", withText, plain);
    c.pattern = 3;
    VideoGenerator g;
    CHECK(!g.start(c, err), "a pattern out of range is refused");
    std::printf("test generator: luma %.1f, with overlay text %.1f\n", plain, withText);
}

// The settings of a crash on Windows: MPEG-2, CBR, 10 kbit/s, 640x360, 2 fps. FFmpeg aborted the program ("vbv_delay < 0xFFFF"):
// a picture took longer than vbv_delay holds. Now the rate is raised to the minimum and, for a noise picture, the headers say VBR.
static void testMpeg2LowRate(const fs::path& dir) {
    const fs::path noise = dir / "noise.ppm";
    writeNoise(noise, 640, 360);
    GenConfig c = pictureConfig(noise);
    c.output = Output::File;
    c.tsPath = (dir / "mpeg2_low.ts").string();
    c.seconds = 3;
    c.fit = Fit::Stretch;
    c.enc.videoEncoder = "mpeg2video";
    c.enc.rc = RateControl::Cbr;
    c.enc.autoBitrate = false; c.enc.videoKbps = 10;
    c.enc.width = 640; c.enc.height = 360; c.enc.fps = 2; c.enc.gopSeconds = 2.4;
    c.enc.frames = FrameTypes::IP;
    std::string err;
    CHECK(encodeFile(c, err), "MPEG-2 CBR at 10 kbit/s, 640x360, 2 fps: %s", err.c_str());
    const TsInfo ti = parseTs(readAll(c.tsPath));
    CHECK(ti.sync && ti.packets > 10, "a TS file at the lowest MPEG-2 rate (%zu packets)", ti.packets);
}

// A video file as the source: its length, looping when the output is longer, its sound kept in step, and a file without sound
// #545: a video file as the input must carry the file's own sound (440 Hz here), not the 1 kHz test tone the configuration started with
static void writeWav(const fs::path& p, double hz, double seconds);
static double audioRms(const fs::path& p, double t0, double t1, double* hz);
static void testVideoFileSound(const fs::path& dir, const fs::path& pic) {
    CHECK(audioForSource(Source::VideoFile, AudioSource::Tone) == AudioSource::FromFile, "a video file replaces the test tone with its own sound");
    CHECK(audioForSource(Source::Rtmp, AudioSource::Tone) == AudioSource::FromFile && audioForSource(Source::Rtmp, AudioSource::Silence) == AudioSource::FromFile, "OBS replaces the tone and silence");
    CHECK(audioForSource(Source::VideoFile, AudioSource::Microphone) == AudioSource::Microphone && audioForSource(Source::VideoFile, AudioSource::AudioFile) == AudioSource::AudioFile, "a chosen microphone or sound file stays");
    CHECK(audioForSource(Source::Picture, AudioSource::FromFile) == AudioSource::Tone && audioForSource(Source::Picture, AudioSource::Silence) == AudioSource::Silence, "a picture cannot use the file's sound");
    const fs::path wav = dir / "v440.wav";
    writeWav(wav, 440, 1.5);
    GenConfig mk = pictureConfig(pic);
    mk.output = Output::File;
    mk.audio = AudioSource::AudioFile;
    mk.audioPath = wav.string();
    mk.tsPath = (dir / "clip440.ts").string();
    mk.seconds = 1.5;
    mk.enc.videoEncoder = "mpeg2video";
    std::string err;
    CHECK(encodeFile(mk, err), "make the 440 Hz clip: %s", err.c_str());
    GenConfig c = pictureConfig(pic);
    c.source = Source::VideoFile;
    c.path = mk.tsPath;
    c.audio = audioForSource(c.source, AudioSource::Tone);   // what the window does when the input is chosen
    c.output = Output::File;
    c.tsPath = (dir / "from440.ts").string();
    c.seconds = 1.2;
    c.enc.videoEncoder = "mpeg2video";
    CHECK(encodeFile(c, err), "encode the video file: %s", err.c_str());
    double hz = 0;
    const double rms = audioRms(c.tsPath, 0.2, 1.0, &hz);
    CHECK(rms > 0.05 && std::fabs(hz - 440) < 25, "the generator's sound is the file's 440 Hz, not 1 kHz (rms %.3f, %.0f Hz)", rms, hz);
}

static void testVideoFile(const fs::path& dir, const fs::path& pic) {
    // a 1 s clip with a tone, made by the generator itself (MPEG-2 + MP2: in every FFmpeg build)
    GenConfig mk = pictureConfig(pic);
    mk.output = Output::File;
    mk.tsPath = (dir / "clip.ts").string();
    mk.seconds = 1;
    mk.enc.videoEncoder = "mpeg2video";
    std::string err;
    CHECK(encodeFile(mk, err), "make the clip: %s", err.c_str());
    const double len = mediaSeconds(mk.tsPath);
    CHECK(len > 0.7 && len < 1.5, "the clip's length is about 1 s (%.2f)", len);
    CHECK(mediaSeconds((dir / "missing.ts").string()) == 0, "no length for a missing file");

    // 3.5 s from the 1 s clip: it loops, the sound from the file runs as long as the picture
    GenConfig c = pictureConfig(pic);
    c.source = Source::VideoFile;
    c.path = mk.tsPath;
    c.audio = AudioSource::FromFile;
    c.output = Output::File;
    c.tsPath = (dir / "looped.ts").string();
    c.seconds = 3.5;
    c.enc.videoEncoder = "mpeg2video";
    CHECK(encodeFile(c, err), "encode the looped file: %s", err.c_str());
    const Streams ls = readStreams(c.tsPath);
    CHECK(ls.videoFrames == 35, "35 pictures at 10 fps over the loops (%d)", ls.videoFrames);
    CHECK(ls.videoEnd > 3.0 && ls.audioEnd > 3.0, "picture and sound both run to the end (video %.2f s, audio %.2f s)", ls.videoEnd, ls.audioEnd);
    CHECK(std::fabs(ls.videoEnd - ls.audioEnd) < 0.3, "sound in step with the picture (%.2f s apart)", std::fabs(ls.videoEnd - ls.audioEnd));
    CHECK(ls.audioPackets >= 3 * 1000 / 24, "sound all the way (%d MP2 frames)", ls.audioPackets);

    // shorter than the clip: stops at the set length
    c.tsPath = (dir / "short.ts").string();
    c.seconds = 0.5;
    CHECK(encodeFile(c, err), "encode the short file: %s", err.c_str());
    CHECK(readStreams(c.tsPath).videoFrames == 5, "0.5 s gives 5 pictures");
    // one picture only: it is the clip's first frame, not black
    c.tsPath = (dir / "one.ts").string();
    c.seconds = 0.1;
    CHECK(encodeFile(c, err), "encode one picture: %s", err.c_str());
    const double luma = firstFrameLuma(c.tsPath);
    CHECK(luma > 40, "the first picture is the clip's, not black (mean luma %.0f)", luma);

    // a clip without sound with "sound from the file": silence, not an error
    GenConfig mute = mk;
    mute.tsPath = (dir / "mute.ts").string();
    mute.enc.content = TsContent::VideoOnly;
    CHECK(encodeFile(mute, err), "make the silent clip: %s", err.c_str());
    c.path = mute.tsPath;
    c.tsPath = (dir / "from_mute.ts").string();
    c.seconds = 1.5;
    CHECK(encodeFile(c, err), "a file without sound encodes: %s", err.c_str());
    const Streams ms = readStreams(c.tsPath);
    CHECK(ms.videoFrames == 15 && ms.audioPackets > 0, "picture and a silent sound track (%d, %d)", ms.videoFrames, ms.audioPackets);
}


// ---- your own picture / video / sound: files and folders ----
static void writeGrey(const fs::path& p, int grey) {   // a solid grey 64x48 picture
    std::ofstream f(p, std::ios::binary);
    f << "P6\n64 48\n255\n";
    for (int i = 0; i < 64 * 48; i++) { const unsigned char px[3] = {(unsigned char)grey, (unsigned char)grey, (unsigned char)grey}; f.write((const char*)px, 3); }
}
static void writeWav(const fs::path& p, double hz, double seconds) {   // 48 kHz mono 16 bit sine
    const int n = (int)(48000 * seconds);
    std::ofstream f(p, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    f.write("RIFF", 4); u32(36 + n * 2); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
    f.write("data", 4); u32(n * 2);
    for (int i = 0; i < n; i++) { const int16_t v = (int16_t)(12000 * std::sin(2 * M_PI * hz * i / 48000.0)); u16((uint16_t)v); }
}
// mean luma of every decoded picture, in order
static std::vector<double> lumaSeries(const fs::path& p) {
    std::vector<double> r;
    AVFormatContext* fc = nullptr;
    if (avformat_open_input(&fc, p.string().c_str(), nullptr, nullptr) < 0) return r;
    const AVCodec* c = nullptr;
    const int si = avformat_find_stream_info(fc, nullptr) >= 0 ? av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, &c, 0) : -1;
    AVCodecContext* dec = si >= 0 && c ? avcodec_alloc_context3(c) : nullptr;
    AVPacket* pk = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    auto grab = [&] {
        while (avcodec_receive_frame(dec, fr) >= 0) {
            double sum = 0;
            for (int y = 0; y < fr->height; y++) for (int x = 0; x < fr->width; x++) sum += fr->data[0][(size_t)y * fr->linesize[0] + x];
            r.push_back(sum / ((double)fr->width * fr->height));
        }
    };
    if (dec && avcodec_parameters_to_context(dec, fc->streams[si]->codecpar) >= 0 && avcodec_open2(dec, c, nullptr) >= 0) {
        while (av_read_frame(fc, pk) >= 0) {
            if (pk->stream_index == si && avcodec_send_packet(dec, pk) >= 0) grab();
            av_packet_unref(pk);
        }
        avcodec_send_packet(dec, nullptr);
        grab();
    }
    av_frame_free(&fr); av_packet_free(&pk); avcodec_free_context(&dec); avformat_close_input(&fc);
    return r;
}
// RMS of the first audio track between two times (seconds)
static double audioRms(const fs::path& p, double t0, double t1, double* hz) {
    AVFormatContext* fc = nullptr;
    if (avformat_open_input(&fc, p.string().c_str(), nullptr, nullptr) < 0) return -1;
    const AVCodec* c = nullptr;
    const int si = avformat_find_stream_info(fc, nullptr) >= 0 ? av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, -1, &c, 0) : -1;
    AVCodecContext* dec = si >= 0 && c ? avcodec_alloc_context3(c) : nullptr;
    AVPacket* pk = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    double sum = 0, first = -1, prev = 0, tFirst = -1, tLast = 0; long cnt = 0, cross = 0, crossN = 0;
    auto grab = [&] {
        while (avcodec_receive_frame(dec, fr) >= 0) {
            const double t = fr->pts == AV_NOPTS_VALUE ? 0 : (double)fr->pts * av_q2d(fc->streams[si]->time_base);
            if (first < 0) first = t;
            if (t - first < t0 || t - first >= t1) continue;
            for (int i = 0; i < fr->nb_samples; i++) {
                double v = 0;
                switch (fr->format) {
                case AV_SAMPLE_FMT_S16: v = ((const int16_t*)fr->data[0])[(size_t)i * fr->ch_layout.nb_channels] / 32768.0; break;
                case AV_SAMPLE_FMT_S16P: v = ((const int16_t*)fr->data[0])[i] / 32768.0; break;
                case AV_SAMPLE_FMT_FLT: v = ((const float*)fr->data[0])[(size_t)i * fr->ch_layout.nb_channels]; break;
                case AV_SAMPLE_FMT_FLTP: v = ((const float*)fr->data[0])[i]; break;
                default: break;
                }
                sum += v * v; cnt++;
                if (cnt > 1 && ((prev < 0) != (v < 0))) { if (crossN++ == 0) tFirst = (double)cnt; tLast = (double)cnt; cross++; }
                prev = v;
            }
        }
    };
    if (dec && avcodec_parameters_to_context(dec, fc->streams[si]->codecpar) >= 0 && avcodec_open2(dec, c, nullptr) >= 0) {
        while (av_read_frame(fc, pk) >= 0) {
            if (pk->stream_index == si && avcodec_send_packet(dec, pk) >= 0) grab();
            av_packet_unref(pk);
        }
        avcodec_send_packet(dec, nullptr);
        grab();
    }
    av_frame_free(&fr); av_packet_free(&pk); avcodec_free_context(&dec); avformat_close_input(&fc);
    if (hz) *hz = (cross > 4 && tLast > tFirst) ? (double)(crossN - 1) / 2.0 * 48000.0 / (tLast - tFirst) : 0;   // from the zero crossings (48 kHz samples)
    return cnt ? std::sqrt(sum / (double)cnt) : 0;
}
static double meanOf(const std::vector<double>& v, size_t a, size_t b) {
    b = std::min(b, v.size());
    if (a >= b) return -1;
    double s = 0;
    for (size_t i = a; i < b; i++) s += v[i];
    return s / (double)(b - a);
}

static void testOwnContent(const fs::path& dir, const fs::path& pic) {
    // file kinds and folder listing
    CHECK(mediaKind("a.PNG") == MediaKind::Picture && mediaKind("x/b.mp4") == MediaKind::Video && mediaKind("c.Flac") == MediaKind::Audio && mediaKind("d.txt") == MediaKind::Unknown, "media kinds by extension");
    const fs::path slides = dir / "slides";
    fs::create_directories(slides);
    writeGrey(slides / "b_mid.ppm", 128);
    writeGrey(slides / "A_dark.ppm", 40);
    writeGrey(slides / "c_bright.ppm", 220);
    std::ofstream(slides / "notes.txt") << "not media";
    const auto lst = listMedia(slides.string(), MediaKind::Picture);
    CHECK(lst.size() == 3 && fs::path(lst[0]).filename() == "A_dark.ppm" && fs::path(lst[2]).filename() == "c_bright.ppm", "folder listed by name, not case sensitive, media only (%zu)", lst.size());
    CHECK(listMedia((slides / "A_dark.ppm").string(), MediaKind::Video).size() == 1, "a single file gives itself");
    CHECK(dropKind(slides.string()) == MediaKind::Picture && dropKind((slides / "notes.txt").string()) == MediaKind::Unknown && dropKind(dir.string()) != MediaKind::Video, "drop kinds: a folder by what it holds");
    CHECK(listMedia((dir / "nothing_here").string(), MediaKind::Picture).empty(), "a missing path gives nothing");

    // a folder of pictures is a slideshow, 1 s each, in order, starting over
    GenConfig c = pictureConfig(slides);
    c.overlay.blocks.clear();
    c.output = Output::File;
    c.tsPath = (dir / "slides.ts").string();
    c.seconds = 3.5;
    c.slideSeconds = 1;
    c.fit = Fit::Stretch;
    c.enc.videoEncoder = "mpeg2video";
    std::string err;
    CHECK(encodeFile(c, err), "slideshow: %s", err.c_str());
    auto ls = lumaSeries(c.tsPath);
    CHECK(ls.size() == 35, "slideshow: 35 pictures (%zu)", ls.size());
    const double s0 = meanOf(ls, 2, 8), s1 = meanOf(ls, 12, 18), s2 = meanOf(ls, 22, 28), s3 = meanOf(ls, 32, 35);
    CHECK(s0 < s1 - 20 && s1 < s2 - 20, "slideshow: dark, mid, bright in name order (%.0f %.0f %.0f)", s0, s1, s2);
    CHECK(std::fabs(s3 - s0) < 12, "slideshow: starts over with the first picture (%.0f against %.0f)", s3, s0);
    // loop off: ends with the last picture
    c.loop = false;
    c.seconds = 10;
    c.tsPath = (dir / "slides_once.ts").string();
    CHECK(encodeFile(c, err), "slideshow once: %s", err.c_str());
    ls = lumaSeries(c.tsPath);
    CHECK(ls.size() >= 28 && ls.size() <= 32, "slideshow once: ends after the last picture (%zu pictures)", ls.size());
    CHECK(ls.size() > 5 && meanOf(ls, ls.size() - 5, ls.size()) > 150, "slideshow once: ends on the bright picture");

    // your own sound file: heard, looped or played once
    const fs::path wav = dir / "mine.wav";
    writeWav(wav, 880, 0.5);
    GenConfig a = pictureConfig(pic);
    a.output = Output::File;
    a.audio = AudioSource::AudioFile;
    a.audioPath = wav.string();
    a.tsPath = (dir / "own_audio.ts").string();
    a.seconds = 2;
    a.enc.videoEncoder = "mpeg2video";
    CHECK(encodeFile(a, err), "own sound looped: %s", err.c_str());
    const double l0 = audioRms(a.tsPath, 0.1, 0.4, nullptr), l1 = audioRms(a.tsPath, 1.2, 1.9, nullptr);
    CHECK(l0 > 0.05 && l1 > 0.05, "own sound: heard at the start and after the loop (rms %.3f, %.3f)", l0, l1);
    a.loop = false;
    a.tsPath = (dir / "own_audio_once.ts").string();
    CHECK(encodeFile(a, err), "own sound once: %s", err.c_str());
    const double o0 = audioRms(a.tsPath, 0.1, 0.4, nullptr), o1 = audioRms(a.tsPath, 1.2, 1.9, nullptr);
    CHECK(o0 > 0.05 && o1 < 0.01, "own sound once: then silence (rms %.3f, %.3f)", o0, o1);
    // a folder of sounds is played in order
    const fs::path snd = dir / "sounds";
    fs::create_directories(snd);
    writeWav(snd / "1.wav", 440, 0.5);
    writeWav(snd / "2.wav", 1760, 0.5);
    a.audioPath = snd.string();
    a.loop = true;
    a.tsPath = (dir / "own_folder.ts").string();
    CHECK(encodeFile(a, err), "sound folder: %s", err.c_str());
    CHECK(audioRms(a.tsPath, 0.1, 0.4, nullptr) > 0.05 && audioRms(a.tsPath, 0.6, 0.9, nullptr) > 0.05 && audioRms(a.tsPath, 1.6, 1.9, nullptr) > 0.05, "sound folder: the files follow each other and start over");

    // a folder of videos plays one after the other and ends with the last
    const fs::path vids = dir / "vids";
    fs::create_directories(vids);
    GenConfig mk = pictureConfig(slides / "A_dark.ppm");
    mk.overlay.blocks.clear(); mk.output = Output::File; mk.seconds = 1; mk.enc.videoEncoder = "mpeg2video"; mk.fit = Fit::Stretch;
    mk.tsPath = (vids / "1_dark.ts").string();
    CHECK(encodeFile(mk, err), "make clip 1: %s", err.c_str());
    mk.path = (slides / "c_bright.ppm").string();
    mk.tsPath = (vids / "2_bright.ts").string();
    CHECK(encodeFile(mk, err), "make clip 2: %s", err.c_str());
    GenConfig v = pictureConfig(pic);
    v.overlay.blocks.clear();
    v.source = Source::VideoFile;
    v.path = vids.string();
    v.audio = AudioSource::FromFile;
    v.output = Output::File;
    v.tsPath = (dir / "vids_once.ts").string();
    v.seconds = 8;
    v.loop = false;
    v.fit = Fit::Stretch;
    v.enc.videoEncoder = "mpeg2video";
    CHECK(encodeFile(v, err), "video folder once: %s", err.c_str());
    ls = lumaSeries(v.tsPath);
    CHECK(ls.size() >= 18 && ls.size() <= 24, "video folder once: ends after the second clip (%zu pictures)", ls.size());
    CHECK(ls.size() > 12 && meanOf(ls, 1, 7) < 100 && meanOf(ls, ls.size() - 6, ls.size()) > 150, "video folder: dark clip, then bright clip (%.0f, %.0f)", meanOf(ls, 1, 7), meanOf(ls, ls.size() > 6 ? ls.size() - 6 : 0, ls.size()));
    v.loop = true;
    v.seconds = 4.5;
    v.tsPath = (dir / "vids_loop.ts").string();
    CHECK(encodeFile(v, err), "video folder looped: %s", err.c_str());
    ls = lumaSeries(v.tsPath);
    CHECK(ls.size() == 45 && meanOf(ls, 41, 45) < 100, "video folder looped: 45 pictures, starts over with clip 1 (%zu)", ls.size());
    // a single video, loop off
    v.path = (vids / "1_dark.ts").string();
    v.tsPath = (dir / "one_once.ts").string();
    v.loop = false;
    v.seconds = 5;
    CHECK(encodeFile(v, err), "single video once: %s", err.c_str());
    ls = lumaSeries(v.tsPath);
    CHECK(ls.size() >= 8 && ls.size() <= 12, "single video once: ends with the file (%zu pictures)", ls.size());

    // refusals
    VideoGenerator g;
    GenConfig bad = v;
    bad.path = (dir / "empty_dir").string();
    fs::create_directories(bad.path);
    CHECK(!g.start(bad, err) && !err.empty(), "an empty folder is refused");
    bad = a;
    bad.audioPath = "";
    CHECK(!g.start(bad, err) && !err.empty(), "own sound without a file is refused");
    std::printf("own content: slideshow, sound files, video folders ok\n");
}

// What goes wrong: refused at start, or reported in the stats when the run cannot go on; never a hang or a crash
static void testFailures(const fs::path& dir, const fs::path& pic) {
    VideoGenerator g;
    std::string err;
    GenConfig c = pictureConfig(pic);
    c.output = Output::File;
    c.tsPath.clear();
    CHECK(!g.start(c, err) && !err.empty(), "no .ts file: refused");
    c.tsPath = (dir / "x.ts").string();
    c.path.clear();
    CHECK(!g.start(c, err) && !err.empty(), "no picture: refused");
    c.path = pic.string();
    c.output = Output::Udp; c.port = 0;
    CHECK(!g.start(c, err), "port 0: refused");
    c.output = Output::File;
    c.enc.width = 8;
    CHECK(!g.start(c, err), "a picture of 8 pixels: refused");

    auto failsInRun = [&](GenConfig cc, const char* what) {
        VideoGenerator gg;
        std::string e;
        if (!gg.start(cc, e)) { CHECK(!e.empty(), "%s: refused without a reason", what); return; }
        CHECK(gg.wait(20), "%s: the run ends", what);
        CHECK(!gg.stats().error.empty(), "%s: an error is reported", what);
        CHECK(!gg.running(), "%s: not running afterwards", what);
    };
    GenConfig m = pictureConfig(pic);
    m.output = Output::File;
    m.tsPath = (dir / "y.ts").string();
    m.seconds = 1;
    m.path = (dir / "no_such_picture.png").string();
    failsInRun(m, "a missing picture");
    { std::ofstream f(dir / "garbage.mp4", std::ios::binary); for (int i = 0; i < 20000; i++) f.put((char)(i * 7919)); }
    m.source = Source::VideoFile;
    m.path = (dir / "garbage.mp4").string();
    failsInRun(m, "a file that is not a video");
    m.source = Source::Picture;
    m.path = pic.string();
    m.tsPath = (dir / "no_such_folder" / "y.ts").string();
    failsInRun(m, "a .ts file that cannot be written");
#ifdef __linux__
    GenConfig cam = pictureConfig(pic);
    cam.source = Source::Camera;
    cam.cameraId = "/dev/onair_no_such_camera";
    cam.output = Output::File;
    cam.tsPath = (dir / "cam.ts").string();
    failsInRun(cam, "a camera that is not there");
#endif

    // an encoder this FFmpeg does not have (what a failed probe leaves): the run falls back to MPEG-2 and still works
    CHECK(pickVideoEncoder("no_such_encoder", videoEncoders()) == "mpeg2video", "an unknown encoder falls back to MPEG-2");
    CHECK(pickVideoEncoder("libx264", {}) == "mpeg2video", "no encoder found at all: MPEG-2");
    GenConfig f = pictureConfig(pic);
    f.output = Output::File;
    f.tsPath = (dir / "fallback.ts").string();
    f.seconds = 1;
    f.enc.videoEncoder = "no_such_encoder";
    f.enc.audioEncoder = "no_such_audio";
    VideoGenerator fg;
    CHECK(fg.start(f, err) && fg.wait(60), "start with unknown encoders: %s", err.c_str());
    const GenStats fs1 = fg.stats();
    CHECK(fs1.error.empty() && fs1.videoEncoder == "mpeg2video" && !fs1.audioEncoder.empty(), "fell back to %s + %s (%s)", fs1.videoEncoder.c_str(), fs1.audioEncoder.c_str(), fs1.error.c_str());
    CHECK(parseTs(readAll(f.tsPath)).sync, "the fallback file is a valid TS");
}

// Closing the window during an encode (stop, or the generator destroyed) and changing the overlay while it runs
static void testStopAndOverlayChanges(const fs::path& dir, const fs::path& pic) {
    GenConfig c = pictureConfig(pic);
    c.output = Output::File;
    c.tsPath = (dir / "stopped.ts").string();
    c.seconds = 600;   // far longer than the test: it is stopped half way
    c.enc.videoEncoder = "mpeg2video";
    c.overlay.blocks.clear();
    std::string err;
    {
        VideoGenerator g;
        CHECK(g.start(c, err), "start the long file: %s", err.c_str());
        std::string again;
        CHECK(!g.start(c, again) && !again.empty(), "a second start while running is refused");

        // the overlay is changed many times from this thread while the encoder thread draws it
        std::vector<uint8_t> rgba, before;
        int w = 0, h = 0;
        uint64_t serial = 0;
        const auto until = [](double s) { return std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(s * 1000)); };
        for (auto end = until(5); before.empty() && std::chrono::steady_clock::now() < end;) {
            if (g.preview(rgba, w, h, serial)) before = rgba;
            else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(!before.empty() && w > 0 && h > 0, "a preview picture comes");
        Layout logo;
        Block lg; lg.kind = BlockKind::Logo; lg.text = "assets/branding/OnAir-glyph-transparent-2048.png"; lg.x = 0; lg.y = 0; lg.w = 1; lg.h = 1;
        logo.blocks = {lg};
        Layout text;
        Block t; t.kind = BlockKind::Text; t.text = "changed"; t.fontPx = 60;
        Block rl; rl.kind = BlockKind::Rolling; rl.text = "rolling"; rl.y = 0.8f; rl.w = 1;
        text.blocks = {t, rl};
        for (int i = 0; i < 300; i++) g.setOverlay(i % 3 == 0 ? Layout() : i % 3 == 1 ? text : logo);
        g.setOverlay(logo);
        bool changed = false;
        for (auto end = until(5); !changed && std::chrono::steady_clock::now() < end;) {
            if (g.preview(rgba, w, h, serial) && rgba.size() == before.size()) {
                size_t diff = 0;
                for (size_t i = 0; i < rgba.size(); i += 4) diff += std::abs(rgba[i] - before[i]) > 40;
                changed = diff > rgba.size() / 4 / 20;   // the logo covers a good part of the picture
            } else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        CHECK(changed, "the new overlay shows in the encoded picture");
        CHECK(g.running(), "still running after the overlay changes");

        const auto t0 = std::chrono::steady_clock::now();
        g.stop();
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(took < 5, "stop returns quickly (%.1f s)", took);
        const GenStats st = g.stats();
        CHECK(!g.running() && st.error.empty() && st.frames > 0 && st.frames < 6000, "stopped half way without error (%llu frames, %s)", (unsigned long long)st.frames, st.error.c_str());
        const TsInfo ti = parseTs(readAll(c.tsPath));
        CHECK(ti.sync && ti.packets > 0, "the stopped file is whole TS packets (%zu)", ti.packets);
        CHECK(readStreams(c.tsPath).videoFrames > 0, "the stopped file can be read back");
    }
    {
        // the window closed without Stop: the generator is destroyed while it runs
        c.tsPath = (dir / "destroyed.ts").string();
        const auto t0 = std::chrono::steady_clock::now();
        {
            VideoGenerator g;
            CHECK(g.start(c, err), "start: %s", err.c_str());
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(took < 6, "destroying a running generator stops it (%.1f s)", took);
        CHECK(parseTs(readAll(c.tsPath)).sync, "the file of a destroyed run is whole TS packets");
    }
    {
        // the same generator started again after a stop
        VideoGenerator g;
        GenConfig s = c;
        s.tsPath = (dir / "again1.ts").string(); s.seconds = 0.5;
        CHECK(g.start(s, err) && g.wait(60), "first run: %s", err.c_str());
        s.tsPath = (dir / "again2.ts").string();
        CHECK(g.start(s, err) && g.wait(60) && g.stats().error.empty() && g.stats().frames == 5, "second run on the same generator");
    }
}

#ifndef _WIN32
static void testStream(const fs::path& pic, bool rtp) {
    int rx = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(rx, (sockaddr*)&a, sizeof a) != 0) { CHECK(false, "bind"); close(rx); return; }
    socklen_t al = sizeof a;
    getsockname(rx, (sockaddr*)&a, &al);
    timeval tv{0, 200000};
    setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    GenConfig c = pictureConfig(pic);
    c.output = rtp ? Output::Rtp : Output::Udp;
    c.host = "127.0.0.1";
    c.port = ntohs(a.sin_port);
    c.enc.videoEncoder = "mpeg2video";
    VideoGenerator g;
    std::string err;
    CHECK(g.start(c, err), "start stream: %s", err.c_str());
    size_t got = 0, good = 0;
    uint8_t buf[2048];
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (std::chrono::steady_clock::now() < end) {
        const ssize_t n = recv(rx, buf, sizeof buf, 0);
        if (n <= 0) continue;
        got++;
        const size_t hdr = rtp ? 12 : 0, len = (size_t)n;
        if (len != hdr + 7 * 188) continue;
        if (buf[hdr] == 0x47 && buf[hdr + 188] == 0x47 && (!rtp || (buf[0] == 0x80 && (buf[1] & 0x7F) == 33))) good++;
    }
    CHECK(g.running(), "streaming keeps going until stopped");
    g.stop();
    close(rx);
    const GenStats st = g.stats();
    CHECK(st.error.empty(), "stream error: %s", st.error.c_str());
    CHECK(got > 20 && good == got, "%s: %zu datagrams, %zu whole", rtp ? "RTP" : "UDP", got, good);
    // about real time: 1.5 s at 10 fps
    CHECK(st.frames >= 10 && st.frames <= 20, "paced in real time (%llu frames in 1.5 s)", (unsigned long long)st.frames);
}
#endif


// ---- RTMP server input ----
static void testRtmpUrls() {
    std::string lu, err, server, key;
    int port = 0;
    CHECK(parseRtmpListenUrl(kRtmpDefaultUrl, lu, port, err) && lu == "rtmp://0.0.0.0:1935/live/stream" && port == 1935, "default RTMP url: %s %s", lu.c_str(), err.c_str());
    CHECK(parseRtmpListenUrl("rtmp://:1940/app", lu, port, err) && lu == "rtmp://0.0.0.0:1940/app" && port == 1940, "no host, no key: %s", lu.c_str());
    CHECK(parseRtmpListenUrl(" RTMP://192.168.1.5/live/ ", lu, port, err) && lu == "rtmp://192.168.1.5:1935/live" && port == 1935, "no port: %s", lu.c_str());
    CHECK(!parseRtmpListenUrl("rtmps://0.0.0.0/live", lu, port, err), "rtmps is not served");
    CHECK(!parseRtmpListenUrl("http://0.0.0.0/live", lu, port, err), "http is no RTMP address");
    CHECK(!parseRtmpListenUrl("rtmp://0.0.0.0:99999/live", lu, port, err), "port out of range");
    CHECK(!parseRtmpListenUrl("rtmp://0.0.0.0:12a/live", lu, port, err), "port not a number");
    CHECK(!parseRtmpListenUrl("rtmp://0.0.0.0:1935", lu, port, err), "no application");
    CHECK(!parseRtmpListenUrl("rtmp://0.0.0.0/live?x=1", lu, port, err), "query part");
    rtmpObsSettings(kRtmpDefaultUrl, "192.168.1.20", server, key);
    CHECK(server == "rtmp://192.168.1.20/live" && key == "stream", "OBS settings: %s / %s", server.c_str(), key.c_str());
    rtmpObsSettings("rtmp://10.0.0.2:1940/app/a/b", "x", server, key);
    CHECK(server == "rtmp://10.0.0.2:1940/app" && key == "a/b", "OBS settings with a port: %s / %s", server.c_str(), key.c_str());
}

// what OBS does: an RTMP client streaming H.264 + AAC as FLV, `seconds` long in real time, a grey picture (luma) and a 1 kHz tone
static bool rtmpSend(const std::string& url, double seconds, int luma, std::string& err) {
    const AVCodec* vc = avcodec_find_encoder_by_name("libx264");
    const AVCodec* ac = avcodec_find_encoder_by_name("aac");
    if (!vc || !ac) { err = "no libx264 / aac encoder"; return false; }
    AVFormatContext* oc = nullptr;
    if (avformat_alloc_output_context2(&oc, nullptr, "flv", url.c_str()) < 0 || !oc) { err = "no flv muxer"; return false; }
    AVCodecContext* v = avcodec_alloc_context3(vc);
    AVCodecContext* a = avcodec_alloc_context3(ac);
    v->width = 320; v->height = 240; v->pix_fmt = AV_PIX_FMT_YUV420P; v->time_base = AVRational{1, 25}; v->framerate = AVRational{25, 1};
    v->gop_size = 10; v->max_b_frames = 0; v->bit_rate = 400000;
    av_opt_set(v->priv_data, "preset", "ultrafast", 0);
    av_opt_set(v->priv_data, "tune", "zerolatency", 0);
    a->sample_rate = 48000; a->sample_fmt = AV_SAMPLE_FMT_FLTP; a->bit_rate = 128000; a->time_base = AVRational{1, 48000};
    av_channel_layout_default(&a->ch_layout, 2);
    v->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    a->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    bool ok = avcodec_open2(v, vc, nullptr) >= 0 && avcodec_open2(a, ac, nullptr) >= 0;
    AVStream* vs = ok ? avformat_new_stream(oc, nullptr) : nullptr;
    AVStream* as = ok ? avformat_new_stream(oc, nullptr) : nullptr;
    if (vs && as) {
        avcodec_parameters_from_context(vs->codecpar, v); vs->time_base = v->time_base;
        avcodec_parameters_from_context(as->codecpar, a); as->time_base = a->time_base;
    } else ok = false;
    // the server may still be starting: try to connect for two seconds
    int r = -1;
    for (int i = 0; ok && i < 40 && (r = avio_open(&oc->pb, url.c_str(), AVIO_FLAG_WRITE)) < 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (ok && r < 0) { err = "cannot connect to " + url; ok = false; }
    if (ok && avformat_write_header(oc, nullptr) < 0) { err = "flv header"; ok = false; }
    AVFrame* vf = av_frame_alloc();
    AVFrame* af = av_frame_alloc();
    AVPacket* pk = av_packet_alloc();
    if (ok) {
        vf->format = v->pix_fmt; vf->width = v->width; vf->height = v->height;
        af->format = a->sample_fmt; af->nb_samples = a->frame_size; af->sample_rate = 48000;
        av_channel_layout_copy(&af->ch_layout, &a->ch_layout);
        ok = av_frame_get_buffer(vf, 0) >= 0 && av_frame_get_buffer(af, 0) >= 0;
    }
    auto drain = [&](AVCodecContext* cx, AVStream* st) {
        while (avcodec_receive_packet(cx, pk) >= 0) {
            av_packet_rescale_ts(pk, cx->time_base, st->time_base);
            pk->stream_index = st->index;
            if (av_interleaved_write_frame(oc, pk) < 0) ok = false;
        }
    };
    const auto t0 = std::chrono::steady_clock::now();
    int64_t aPts = 0;
    for (int n = 0; ok && n < (int)(seconds * 25); n++) {
        std::this_thread::sleep_until(t0 + std::chrono::milliseconds(40 * n));
        if (av_frame_make_writable(vf) < 0) { ok = false; break; }
        for (int y = 0; y < 240; y++) std::fill_n(vf->data[0] + (size_t)y * vf->linesize[0], 320, (uint8_t)luma);
        for (int y = 0; y < 120; y++) { std::fill_n(vf->data[1] + (size_t)y * vf->linesize[1], 160, (uint8_t)128); std::fill_n(vf->data[2] + (size_t)y * vf->linesize[2], 160, (uint8_t)128); }
        vf->pts = n;
        if (avcodec_send_frame(v, vf) >= 0) drain(v, vs);
        while (ok && (double)aPts / 48000 < (n + 1) / 25.0) {
            if (av_frame_make_writable(af) < 0) { ok = false; break; }
            for (int i = 0; i < af->nb_samples; i++) {
                const float x = 0.3f * (float)std::sin(2 * M_PI * 1000 * (double)(aPts + i) / 48000);
                ((float*)af->data[0])[i] = x;
                ((float*)af->data[1])[i] = x;
            }
            af->pts = aPts;
            aPts += af->nb_samples;
            if (avcodec_send_frame(a, af) >= 0) drain(a, as);
        }
    }
    if (ok) av_write_trailer(oc);
    av_frame_free(&vf); av_frame_free(&af); av_packet_free(&pk);
    avcodec_free_context(&v); avcodec_free_context(&a);
    if (oc->pb) avio_closep(&oc->pb);
    avformat_free_context(oc);
    if (!ok && err.empty()) err = "sending failed";
    return ok;
}

static int freeTcpPort() {
#ifndef _WIN32
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t al = sizeof a;
    int port = 0;
    if (bind(fd, (sockaddr*)&a, sizeof a) == 0 && getsockname(fd, (sockaddr*)&a, &al) == 0) port = ntohs(a.sin_port);
    close(fd);
    if (port > 0) return port;
#endif
    return 19357;
}

static void testRtmpInput(const fs::path& dir) {
    std::string why;
    if (!rtmpSupported(why)) { std::printf("rtmp input: skipped (%s)\n", why.c_str()); return; }
    if (!avcodec_find_encoder_by_name("libx264") || !avcodec_find_decoder(AV_CODEC_ID_H264) || !av_guess_format("flv", nullptr, nullptr)) {
        std::printf("rtmp input: skipped (no libx264, H.264 decoder or flv muxer for the test sender)\n");
        return;
    }
    const int port = freeTcpPort();
    const std::string url = "rtmp://127.0.0.1:" + std::to_string(port) + "/live/stream";
    GenConfig c;
    c.source = Source::Rtmp;
    c.rtmpUrl = url;
    c.audio = AudioSource::FromFile;
    c.output = Output::File;
    c.tsPath = (dir / "rtmp.ts").string();
    c.seconds = 6;
    c.enc.width = 320; c.enc.height = 240; c.enc.fps = 10;
    c.enc.videoEncoder = "mpeg2video";
    c.enc.audioEncoder = "mp2";
    VideoGenerator g;
    std::string err;
    if (!g.start(c, err)) { CHECK(false, "rtmp start: %s", err.c_str()); return; }
    // the sender: 0.3 .. 2.3 s, nothing until 3.3 s, again until 5.3 s (the generator must listen again after the first one stops)
    std::atomic<bool> sawReceiving{false}, sawWaitingAgain{false};
    std::atomic<bool> firstDone{false};
    std::thread watch([&] {
        while (g.running()) {
            const std::string in = g.stats().input;
            if (in.rfind("Receiving", 0) == 0) sawReceiving = true;
            if (firstDone && in.rfind("Waiting", 0) == 0) sawWaitingAgain = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });
    std::string e1, e2;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const bool s1 = rtmpSend(url, 2.0, 200, e1);
    firstDone = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    const bool s2 = rtmpSend(url, 2.0, 200, e2);
    CHECK(g.wait(10), "rtmp: the 6 s file is done");
    watch.join();
    const GenStats st = g.stats();
    CHECK(s1 && s2, "rtmp sender: %s / %s", e1.c_str(), e2.c_str());
    CHECK(st.error.empty(), "rtmp run: %s", st.error.c_str());
    CHECK(sawReceiving, "rtmp: the status said Receiving");
    CHECK(sawWaitingAgain, "rtmp: listening again after the sender stopped");
    const auto luma = lumaSeries(c.tsPath);
    CHECK(luma.size() >= 55, "rtmp: %zu frames in 6 s at 10 fps", luma.size());
    // the order, not exact times (the machine may be busy): black, the first sender's grey, black, the second sender's grey
    std::vector<int> runs;   // 0 black, 1 grey, one entry per run of at least 3 frames
    for (size_t i = 0; i + 2 < luma.size(); i++) {
        const auto kind = [&](size_t k) { return luma[k] < 40 ? 0 : luma[k] > 150 ? 1 : -1; };
        const int k = kind(i);
        if (k >= 0 && kind(i + 1) == k && kind(i + 2) == k && (runs.empty() || runs.back() != k)) runs.push_back(k);
    }
    std::string seq;
    for (const int r : runs) seq += r ? 'G' : 'B';
    CHECK(seq.rfind("BGBG", 0) == 0, "rtmp: picture order %s, want black, grey, black, grey", seq.c_str());
    size_t firstGrey = 0;
    while (firstGrey < luma.size() && luma[firstGrey] < 150) firstGrey++;
    std::printf("rtmp input: picture order %s, first picture after %.1f s (sender from 0.3 s)\n", seq.c_str(), firstGrey / 10.0);
    const double toneRms = audioRms(c.tsPath, 1.2, 2.0, nullptr), quietRms = audioRms(c.tsPath, 2.9, 3.2, nullptr);
    CHECK(toneRms > 0.1, "rtmp: the sender's tone in the stream (rms %.3f)", toneRms);
    CHECK(quietRms >= 0 && quietRms < 0.02, "rtmp: silence while nobody sends (rms %.3f)", quietRms);
    // stop() while waiting for a sender returns at once
    GenConfig w = c;
    w.output = Output::Udp; w.host = "127.0.0.1"; w.port = 9;
    VideoGenerator g2;
    CHECK(g2.start(w, err), "rtmp start 2: %s", err.c_str());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto t0 = std::chrono::steady_clock::now();
    g2.stop();
    const double stopS = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(stopS < 1.0, "rtmp: stop while listening took %.2f s", stopS);
    // a bad address is refused at start
    w.rtmpUrl = "rtmp://0.0.0.0:1935";
    CHECK(!g2.start(w, err) && err.find("RTMP address") != std::string::npos, "rtmp: bad address refused (%s)", err.c_str());
}

// Start preview in the window: the moving picture in real time, but no file, no stream and no encoded bytes, until it is stopped
static void testPreviewOnly(const fs::path& dir) {
    GenConfig c;
    c.source = Source::Generator;
    c.pattern = 1;
    c.output = Output::File;
    c.tsPath = (dir / "preview_never_written.ts").string();
    c.seconds = 1;   // a file length does not end a preview
    c.enc.width = 320; c.enc.height = 240; c.enc.fps = 25;
    c.enc.videoEncoder = "mpeg2video";
    c.previewOnly = true;
    VideoGenerator g;
    std::string err;
    CHECK(g.start(c, err), "start a preview: %s", err.c_str());
    std::vector<uint8_t> rgba;
    int w = 0, h = 0, pictures = 0;
    uint64_t serial = 0;
    for (auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3); std::chrono::steady_clock::now() < end;) {
        if (g.preview(rgba, w, h, serial)) pictures++;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const GenStats st = g.stats();
    CHECK(g.running(), "a preview runs on past the file length");
    CHECK(pictures >= 3 && w == 320 && h == 240, "preview pictures keep coming (%d, %dx%d)", pictures, w, h);
    CHECK(st.frames >= 25 && st.frames < 150, "a preview runs in real time (%llu frames in 3 s)", (unsigned long long)st.frames);
    g.stop();
    CHECK(!fs::exists(c.tsPath), "a preview writes no file");
    CHECK(g.stats().error.empty(), "a preview ends without an error: %s", g.stats().error.c_str());
    // Start encoding right after the preview, on the same generator (the window does this)
    c.previewOnly = false;
    CHECK(g.start(c, err), "a file after the preview: %s", err.c_str());
    serial = 0;
    w = h = -1;
    CHECK(!g.preview(rgba, w, h, serial) || (w > 0 && h > 0), "no picture of the last run with a 0 x 0 size (%dx%d)", w, h);
    CHECK(g.wait(30), "the file after the preview ends");
    CHECK(g.stats().finished && fs::exists(c.tsPath), "the file after the preview is written: %s", g.stats().error.c_str());
    std::printf("preview only: %d pictures, %llu frames in 3 s, no file\n", pictures, (unsigned long long)st.frames);
}

// Free-text FFmpeg arguments, several generators at once, and the transmitter's way to the stream (issue #458)
static void testArgs() {
    std::string err;
    auto a = splitArgs("-preset slow  -x264-params \"keyint=50:bframes=2\" 'a b' c\\ d", err);
    CHECK(err.empty() && a.size() == 6 && a[3] == "keyint=50:bframes=2" && a[4] == "a b" && a[5] == "c d", "split: %zu items (%s)", a.size(), err.c_str());
    CHECK(splitArgs("-a \"open", err).empty() && !err.empty(), "an open quote is refused");
    auto sh = splitArgs("-x $(rm -rf ~) ; `id` | cat > f", err);   // nothing is a shell metacharacter: these are plain words
    CHECK(err.empty() && sh.size() == 10 && sh[1] == "$(rm" && sh[4] == ";", "no shell: words stay words (%zu)", sh.size());
    std::vector<ArgOpt> o;
    CHECK(parseEncoderArgs("-preset slow -b:v 800k --tune zerolatency", o, err) && o.size() == 3 && o[1].key == "b" && o[2].key == "tune", "good options: %s", err.c_str());
    CHECK(parseEncoderArgs("", o, err) && o.empty(), "empty is fine");
    for (const char* bad : {"slow", "-preset", "-i x.mp4", "-f flv", "-c:v libx265", "-y out.ts", "-vf scale=1:1", "-filter_complex x", "-map 0", "-hwaccel cuda", "-b:a 64k", "-foo=bar 1", "-x pipe:1",
                            "-x file:/etc/passwd", "-x/y 1", "-t 5", "-s 640x480", "-metadata a=b", "-preset \"unterminated"}) {
        CHECK(!parseEncoderArgs(bad, o, err) && !err.empty(), "\"%s\" is refused", bad);
    }
    int id = 0;
    CHECK(parseGeneratorSpec("generator:3", id) && id == 3 && generatorSpec(5) == "generator:5", "generator spec");
    for (const char* bad : {"generator:", "generator:0", "generator:9", "generator:x", "generator:1x", "Generator:1", "gen:1", "generator:100"}) CHECK(!parseGeneratorSpec(bad, id), "\"%s\" is not a generator", bad);
}

static void testInstancesAndTransmitter(const fs::path& dir, const fs::path& pic) {
    // two generators at once, each to its own queue; the transmitter's source reads them
    GenConfig a = pictureConfig(pic), b = pictureConfig(pic);
    a.output = b.output = Output::Transmitter;
    a.instanceId = 1; b.instanceId = 2;
    a.enc.videoEncoder = b.enc.videoEncoder = "mpeg2video";
    a.enc.serviceId = 0x111; b.enc.serviceId = 0x222;
    a.enc.serviceName = "Gen A"; b.enc.serviceName = "Gen B";
    a.ffmpegArgs = "-qmin 4 -nosuchoption 7";
    std::atomic<int> frames{0}; std::atomic<int> fw{0}, fh{0};
    setGeneratorFrameSink(2, [&](int w, int h, const uint8_t* rgb) { if (rgb && w > 0 && h > 0) { frames++; fw = w; fh = h; } });
    VideoGenerator ga, gb;
    std::string err;
    CHECK(ga.start(a, err), "start 1: %s", err.c_str());
    CHECK(gb.start(b, err), "start 2: %s", err.c_str());
    std::function<void(uint8_t*)> s1, s2;
    std::string note;
#ifndef VG_NO_TX
    CHECK(dect2::txOpenMpegTs(generatorSpec(1), s1, note) && s1, "the transmitter opens generator:1 (%s)", note.c_str());
    std::function<void(uint8_t*)> none; std::string note2;
    CHECK(!dect2::txOpenMpegTs("generator:42", none, note2) && !none, "an unknown generator is not a source");
#else
    CHECK(generatorTsSource(1, s1) && s1, "source 1");
#endif
    CHECK(generatorTsSource(2, s2), "source 2");
    std::vector<uint8_t> d1, d2;
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4)) {   // the transmitter takes packets as they come
        uint8_t pk[188];
        while (generatorQueued(1) > 0) { s1(pk); d1.insert(d1.end(), pk, pk + 188); }
        while (generatorQueued(2) > 0) { s2(pk); d2.insert(d2.end(), pk, pk + 188); }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ga.stop(); gb.stop();
    setGeneratorFrameSink(2, {});
    auto nameOfBytes = [&](const std::vector<uint8_t>& d) { const fs::path f = dir / "q.ts"; { std::ofstream o(f, std::ios::binary); o.write((const char*)d.data(), (std::streamsize)d.size()); } return serviceNameOf(f); };
    const TsInfo t1 = parseTs(d1), t2 = parseTs(d2);
    CHECK(t1.sync && t1.packets > 100 && t2.sync && t2.packets > 100, "both streams are whole packets (%zu, %zu)", t1.packets, t2.packets);
    CHECK(t1.program == 0x111 && t2.program == 0x222, "each queue holds its own stream: programs 0x%x / 0x%x", t1.program, t2.program);
    CHECK(nameOfBytes(d1) == "Gen A" && nameOfBytes(d2) == "Gen B", "service names stay apart");
    CHECK(frames > 10 && fw >= 352 && fh >= 280, "analog path: %d pictures of %dx%d", frames.load(), fw.load(), fh.load());
    const GenStats sa = ga.stats();
    CHECK(sa.error.empty() && sa.notice.find("nosuchoption") != std::string::npos && sa.notice.find("qmin") == std::string::npos, "unknown encoder option reported, known one not: '%s' (%s)", sa.notice.c_str(), sa.error.c_str());
    // an empty queue gives null packets, so the transmitter keeps its rate
    uint8_t pk[188];
    generatorClear(1);
    s1(pk);
    CHECK(pk[0] == 0x47 && (((pk[1] & 0x1F) << 8) | pk[2]) == 0x1FFF, "null packet when nothing is queued");
    // refused configs
    GenConfig bad = pictureConfig(pic);
    bad.output = Output::Transmitter; bad.instanceId = 99;
    VideoGenerator gx;
    CHECK(!gx.start(bad, err) && !err.empty(), "generator number out of range is refused");
    bad.instanceId = 1; bad.ffmpegArgs = "-i evil.mp4";
    CHECK(!gx.start(bad, err) && err.find("FFmpeg arguments") != std::string::npos, "bad arguments are refused at start: %s", err.c_str());
    CHECK(streamUrl(Output::Transmitter, "h", 1).empty() && vlcOpenUrl(Output::Transmitter, "h", 1).empty(), "no network address for the transmitter output");
}

// ---- 8b. the generator's sound for the analog transmitter (#545) ----
// The analog TV sound carrier opens "generator:N" as its sound file: it must hear what the generator encodes (here a 440 Hz WAV, encoded at
// 44.1 kHz so the resampler to the transmitter's 48 kHz is in the way), not the 1 kHz tone it fell back to before.
static double toneLevel(const std::vector<float>& st, size_t from, double hz, size_t count = 0) {   // amplitude of hz in the left channel, 48 kHz
    double re = 0, im = 0;
    const size_t n = count ? count : st.size() / 2 - from;
    for (size_t i = 0; i < n; i++) {
        const double ph = 2 * M_PI * hz * (double)i / 48000.0;
        re += st[2 * (from + i)] * std::cos(ph);
        im -= st[2 * (from + i)] * std::sin(ph);
    }
    return n ? 2 * std::sqrt(re * re + im * im) / (double)n : 0;
}
// The 440 Hz and 1 kHz amplitudes per 100 ms window (whole cycles of both, so they do not leak into each other), over the windows with no
// gap of silence; the median over them, so one skip in the stream costs one window and not the level.
static void windowedLevels(const std::vector<float>& st, double& a440, double& a1k, size_t& windows) {
    const size_t W = 4800;
    std::vector<double> l440, l1k;
    for (size_t from = 0; from + W <= st.size() / 2; from += W) {
        size_t run = 0, longest = 0;
        for (size_t i = 0; i < W; i++) { run = st[2 * (from + i)] == 0.f ? run + 1 : 0; longest = std::max(longest, run); }
        if (longest >= 96) continue;   // 2 ms of exact silence is a gap (a tone's own zero crossings are one sample long)
        l440.push_back(toneLevel(st, from, 440, W));
        l1k.push_back(toneLevel(st, from, 1000, W));
    }
    windows = l440.size();
    auto median = [](std::vector<double> v) {
        if (v.empty()) return 0.0;
        std::nth_element(v.begin(), v.begin() + (std::ptrdiff_t)(v.size() / 2), v.end());
        return v[v.size() / 2];
    };
    a440 = median(l440);
    a1k = median(l1k);
}

static void testGeneratorSound(const fs::path& dir, const fs::path& pic) {
    const fs::path wav = dir / "a440.wav";
    writeWav(wav, 440, 3);
    GenConfig c = pictureConfig(pic);
    c.output = Output::Transmitter;
    c.instanceId = 3;
    c.enc.videoEncoder = "mpeg2video";
    c.enc.sampleRate = 44100;
    c.audio = AudioSource::AudioFile;
    c.audioPath = wav.string();
    dect2::AudioIn in;
    std::string err;
    CHECK(in.start(dect2::AudioIn::File, 48000, generatorSpec(3), 1000, err) && in.kind() == dect2::AudioIn::File, "AudioIn opens generator:3: %s", err.c_str());
    CHECK(generatorHasAudioSink(3), "the sound sink is set");
    std::vector<float> got, blk(2 * 960);
    in.read(blk.data(), 960);
    CHECK(std::all_of(blk.begin(), blk.end(), [](float v) { return v == 0.f; }), "silence while the generator is not running");
    // The generator is live (paced by the clock). On a slow runner it makes sound slower than real time, and AudioIn runs dry between
    // its blocks, which reads as silence. So the test does not measure a wall-clock span: it reads until two seconds of blocks carry
    // sound (the timeout is long; a slow runner just takes longer), then measures the windows of that sound that have no gap.
    VideoGenerator g;
    CHECK(g.start(c, err), "start: %s", err.c_str());
    const auto t0 = std::chrono::steady_clock::now();
    auto next = t0;
    size_t sounding = 0;
    while (sounding < 2 * 48000 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60)) {
        next += std::chrono::milliseconds(20);   // the transmitter reads at its own clock, 20 ms a block
        std::this_thread::sleep_until(next);
        in.read(blk.data(), 960);
        got.insert(got.end(), blk.begin(), blk.end());
        if (std::any_of(blk.begin(), blk.end(), [](float v) { return v != 0.f; })) sounding += 960;
        while (generatorQueued(3) > 0) { uint8_t pk[188]; generatorPop(3, pk); }   // the TS goes nowhere here
    }
    g.stop();
    in.stop();
    CHECK(!generatorHasAudioSink(3), "stop() removes the sound sink");
    CHECK(sounding >= 2 * 48000, "the generator made two seconds of sound (%zu frames)", sounding);
    double a440 = 0, a1k = 0;
    size_t windows = 0;
    windowedLevels(got, a440, a1k, windows);
    std::printf("generator sound: 440 Hz at %.3f, 1 kHz at %.4f (%zu gap-free windows, %zu frames read)\n", a440, a1k, windows, got.size() / 2);
    CHECK(windows >= 5 && a440 > 0.1 && a1k < a440 * 0.05, "the transmitter hears the generator's 440 Hz (%.3f), not a 1 kHz tone (%.4f)", a440, a1k);
}

// ---- 9. several generators in one multiplex (#492) ----

// A single-programme CBR stream as FFmpeg's muxer makes it: PAT, PMT (video 0x100 with the PCR, audio 0x101), SDT, then PES-like
// packets and null packets. The PCR follows the packet count at `rate`.
struct FakeTs {
    double rate = 1e6;
    int sid = 1;
    std::string name;
    uint64_t n = 0;
    std::map<int, int> cc;
    void section(uint8_t* pk, int pid, std::vector<uint8_t> sec) {
        const uint32_t c = dect2::tsp::crc32(sec.data(), (int)sec.size());
        sec.push_back((uint8_t)(c >> 24)); sec.push_back((uint8_t)(c >> 16)); sec.push_back((uint8_t)(c >> 8)); sec.push_back((uint8_t)c);
        std::fill(pk, pk + 188, uint8_t(0xFF));
        pk[0] = 0x47; pk[1] = (uint8_t)(0x40 | (pid >> 8)); pk[2] = (uint8_t)pid; pk[3] = (uint8_t)(0x10 | (cc[pid]++ & 15)); pk[4] = 0;
        std::copy(sec.begin(), sec.end(), pk + 5);
    }
    void next(uint8_t* pk) {
        const uint64_t i = n++;
        const int slot = (int)(i % 40);
        if (slot == 0) { section(pk, 0, {0x00, 0xB0, 13, 0, 1, 0xC1, 0, 0, (uint8_t)(sid >> 8), (uint8_t)sid, 0xF0, 0x00}); return; }
        if (slot == 1) { section(pk, 0x1000, {0x02, 0xB0, 23, (uint8_t)(sid >> 8), (uint8_t)sid, 0xC1, 0, 0, 0xE1, 0x00, 0xF0, 0, 0x1B, 0xE1, 0x00, 0xF0, 0, 0x0F, 0xE1, 0x01, 0xF0, 0}); return; }
        if (slot == 2) {
            std::vector<uint8_t> s = {0x42, 0xF0, 0, 0, 1, 0xC1, 0, 0, 0xFF, 0x01, 0xFF, (uint8_t)(sid >> 8), (uint8_t)sid, 0xFC, 0x80, 0, 0x48, 0, 0x01, 3, 'P', 'r', 'v'};
            s.push_back((uint8_t)name.size()); s.insert(s.end(), name.begin(), name.end());
            s[15] = (uint8_t)(s.size() - 16); s[17] = (uint8_t)(s.size() - 18);
            s[2] = (uint8_t)(s.size() + 4 - 3);
            section(pk, 0x11, s);
            return;
        }
        std::fill(pk, pk + 188, uint8_t(0x5A));
        pk[0] = 0x47;
        if (slot >= 36) { pk[1] = 0x1F; pk[2] = 0xFF; pk[3] = 0x10; return; }
        const int pid = slot == 35 ? 0x101 : 0x100;
        pk[1] = (uint8_t)(pid >> 8); pk[2] = (uint8_t)pid;
        if (slot == 3) {   // a PCR: 27 MHz at this packet's time
            pk[3] = (uint8_t)(0x30 | (cc[pid]++ & 15));
            pk[4] = 7; pk[5] = 0x10;
            const uint64_t pcr = (uint64_t)((double)i * 1504.0 / rate * 27e6);
            const uint64_t base = pcr / 300, ext = pcr % 300;
            pk[6] = (uint8_t)(base >> 25); pk[7] = (uint8_t)(base >> 17); pk[8] = (uint8_t)(base >> 9); pk[9] = (uint8_t)(base >> 1);
            pk[10] = (uint8_t)(((base & 1) << 7) | 0x7E | (ext >> 8)); pk[11] = (uint8_t)ext;
        } else pk[3] = (uint8_t)(0x10 | (cc[pid]++ & 15));
    }
};

static bool sectionAt(const uint8_t* pk, std::vector<uint8_t>& sec) {   // a whole section in one packet, with a good CRC
    if (!(pk[1] & 0x40) || !(pk[3] & 0x10)) return false;
    const size_t s = 5 + (size_t)pk[4];
    if (s + 3 > 188) return false;
    const size_t n = 3 + (((size_t)pk[s + 1] & 15) << 8 | pk[s + 2]);
    if (s + n > 188) return false;
    sec.assign(pk + s, pk + s + n);
    return dect2::tsp::crc32(sec.data(), (int)n) == 0;
}

static void testRemuxSynthetic() {
    FakeTs a, b;
    a.rate = 2e6; a.sid = 7; a.name = "Alpha";
    b.rate = 1e6; b.sid = 7; b.name = "Beta";   // the same service ID and PIDs: the remux moves them apart
    bool bRuns = false;
    int flushed = 0;
    std::vector<dect2::TsRemuxInput> in(2);
    in[0].pop = [&](uint8_t* pk) { a.next(pk); return true; };
    in[0].rate = [&] { return a.rate; };
    in[1].pop = [&](uint8_t* pk) { b.next(pk); return true; };
    in[1].rate = [&] { return bRuns ? b.rate : 0.0; };
    in[1].flush = [&] { flushed++; };
    in[1].name = "Named by TX";
    dect2::TsRemuxConfig c;
    c.outBitrate = 5e6; c.firstServiceId = 100;
    dect2::TsRemux mux(in, c);
    const int total = 40000;   // about 12 s of the channel
    std::map<int, int> count, lastCc;
    std::map<int, std::vector<int>> patProgs;
    std::map<int, std::pair<uint64_t, double>> lastPcr;   // per PID: the PCR and the output time of the previous one
    double worstPcr = 0;
    int ccErr = 0, crcBad = 0, pats = 0, sdts = 0;
    std::vector<int> progsSeen;
    std::string sdtText;
    std::map<int, std::vector<int>> pmtEs;
    std::map<int, int> pmtPcr, pmtProg;
    for (int i = 0; i < total; i++) {
        if (i == total / 4) bRuns = true;   // input 2 starts later: it joins
        uint8_t pk[188];
        mux.next(pk);
        CHECK(pk[0] == 0x47, "remux: sync byte");
        const int pid = ((pk[1] & 0x1F) << 8) | pk[2];
        count[pid]++;
        if (pid != 0x1FFF && (pk[3] & 0x10)) {
            const int cc = pk[3] & 15;
            if (lastCc.count(pid) && cc != ((lastCc[pid] + 1) & 15)) ccErr++;
            lastCc[pid] = cc;
        }
        std::vector<uint8_t> sec;
        if (pid == 0 || pid == 0x11 || pid == 0x1000 || pid == 0x1001) {
            if (!sectionAt(pk, sec)) { if (pk[1] & 0x40) crcBad++; continue; }
            if (pid == 0) {
                pats++;
                progsSeen.clear();
                for (size_t p = 8; p + 4 <= sec.size() - 4; p += 4) progsSeen.push_back((sec[p] << 8 | sec[p + 1]) * 0x10000 + ((sec[p + 2] & 0x1F) << 8 | sec[p + 3]));
            } else if (pid == 0x11) { sdts++; sdtText.assign(sec.begin(), sec.end()); }
            else {
                pmtProg[pid] = sec[3] << 8 | sec[4];
                pmtPcr[pid] = (sec[8] & 0x1F) << 8 | sec[9];
                pmtEs[pid].clear();
                for (size_t p = 12; p + 5 <= sec.size() - 4; p += 5 + (((size_t)sec[p + 3] & 15) << 8 | sec[p + 4])) pmtEs[pid].push_back((sec[p + 1] & 0x1F) << 8 | sec[p + 2]);
            }
        }
        if ((pid == 0x100 || pid == 0x200) && (pk[3] & 0x20) && pk[4] >= 7 && (pk[5] & 0x10)) {
            const uint64_t base = ((uint64_t)pk[6] << 25) | ((uint64_t)pk[7] << 17) | ((uint64_t)pk[8] << 9) | ((uint64_t)pk[9] << 1) | (pk[10] >> 7);
            const uint64_t pcr = base * 300 + (((pk[10] & 1) << 8) | pk[11]);
            const double t = (double)i * 1504.0 / c.outBitrate;
            if (lastPcr.count(pid)) {
                const double dPcr = (double)(pcr - lastPcr[pid].first) / 27e6, dT = t - lastPcr[pid].second;
                worstPcr = std::max(worstPcr, std::fabs(dPcr - dT));
            }
            lastPcr[pid] = {pcr, t};
        }
    }
    CHECK(crcBad == 0, "remux: every PAT / SDT / PMT section has a good CRC (%d bad)", crcBad);
    CHECK(ccErr == 0, "remux: continuity counters run on (%d jumps)", ccErr);
    CHECK(pats > 50 && sdts > 10, "remux: PAT %d and SDT %d times", pats, sdts);
    CHECK(progsSeen.size() == 2 && progsSeen[0] == 100 * 0x10000 + 0x1000 && progsSeen[1] == 101 * 0x10000 + 0x1001, "remux: PAT lists programmes 100 -> 0x1000 and 101 -> 0x1001 (%zu)", progsSeen.size());
    CHECK(pmtProg[0x1000] == 100 && pmtProg[0x1001] == 101, "remux: PMT programme numbers %d %d", pmtProg[0x1000], pmtProg[0x1001]);
    CHECK(pmtEs[0x1000] == std::vector<int>({0x100, 0x101}) && pmtEs[0x1001] == std::vector<int>({0x200, 0x201}), "remux: streams moved to their own PIDs");
    CHECK(pmtPcr[0x1000] == 0x100 && pmtPcr[0x1001] == 0x200, "remux: PCR PIDs 0x%x 0x%x", pmtPcr[0x1000], pmtPcr[0x1001]);
    CHECK(sdtText.find("Alpha") != std::string::npos && sdtText.find("Named by TX") != std::string::npos && sdtText.find("Beta") == std::string::npos, "remux: SDT has the input's name, or the transmitter's");
    std::string stray;
    for (const auto& kv : count) if (!std::set<int>({0, 0x11, 0x1000, 0x1001, 0x100, 0x101, 0x200, 0x201, 0x1FFF}).count(kv.first)) stray += " " + std::to_string(kv.first);
    CHECK(stray.empty(), "remux: no PIDs but the new ones (stray:%s)", stray.c_str());
    CHECK(flushed == 1, "remux: a starting input's backlog is dropped once (%d)", flushed);
    // shares: input 1 (2 of 5 Mbit/s) the whole time, input 2 (1 of 5) for the last three quarters; 33 of 40 packets are PES (slots 3 to 35)
    const double expA = total * 0.4 * 1.005 * 33 / 40, expB = total * 0.75 * 0.2 * 1.005 * 33 / 40;
    const double gotA = count[0x100] + count[0x101], gotB = count[0x200] + count[0x201];
    CHECK(std::fabs(gotA / expA - 1) < 0.02 && std::fabs(gotB / expB - 1) < 0.02, "remux: shares %.0f / %.0f packets, expected %.0f / %.0f", gotA, gotB, expA, expB);
    CHECK(worstPcr < 0.002, "remux: PCRs still match the packet times (worst %.2f ms)", worstPcr * 1e3);
    std::printf("remux synthetic: %zu PIDs, worst PCR error %.3f ms\n", count.size(), worstPcr * 1e3);
}

static void testGeneratorMux(const fs::path& dir, const fs::path& pic) {
    GenConfig a = pictureConfig(pic), b = pictureConfig(pic);
    a.output = b.output = Output::Transmitter;
    a.instanceId = 5; b.instanceId = 6;
    a.enc.videoEncoder = b.enc.videoEncoder = "mpeg2video";
    a.enc.serviceName = "Gen five"; b.enc.serviceName = "Gen six";
    std::function<void(uint8_t*)> src = generatorMuxSource({5, 6}, {"", "Six on air"}, "Club", 300, 6e6);
    CHECK((bool)src, "multiplex source of generators 5 and 6");
    CHECK(!generatorMuxSource({5, 99}, {}, "", 1, 6e6), "a generator number out of range is refused");
    VideoGenerator ga, gb;
    std::string err;
    CHECK(ga.start(a, err), "mux start 5: %s", err.c_str());
    CHECK(gb.start(b, err), "mux start 6: %s", err.c_str());
    std::vector<uint8_t> out;
    const double pps = 6e6 / 1504.0;
    const auto t0 = std::chrono::steady_clock::now();
    size_t sent = 0;
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5)) {   // the transmitter takes packets at the channel's rate
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        uint8_t pk[188];
        for (; (double)sent < el * pps; sent++) { src(pk); out.insert(out.end(), pk, pk + 188); }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(generatorRate(5) > 0 && generatorRate(6) > 0, "running generators tell their mux rate");
    ga.stop(); gb.stop();
    CHECK(generatorRate(5) == 0 && generatorRate(6) == 0, "stopped generators have no rate");
    const fs::path f = dir / "mux.ts";
    { std::ofstream o(f, std::ios::binary); o.write((const char*)out.data(), (std::streamsize)out.size()); }
    AVFormatContext* fc = nullptr;
    CHECK(avformat_open_input(&fc, f.string().c_str(), nullptr, nullptr) >= 0, "FFmpeg opens the multiplex");
    if (!fc) return;
    avformat_find_stream_info(fc, nullptr);
    std::map<int, std::string> names;
    std::map<int, int> streams;
    for (unsigned i = 0; i < fc->nb_programs; i++) {
        const AVProgram* p = fc->programs[i];
        const AVDictionaryEntry* e = av_dict_get(p->metadata, "service_name", nullptr, 0);
        names[p->id] = e ? e->value : "";
        streams[p->id] = (int)p->nb_stream_indexes;
    }
    int video = 0, audio = 0, pictures = 0;
    for (unsigned i = 0; i < fc->nb_streams; i++) {
        const AVCodecParameters* cp = fc->streams[i]->codecpar;
        if (cp->codec_type == AVMEDIA_TYPE_VIDEO && cp->width == 352) video++;
        if (cp->codec_type == AVMEDIA_TYPE_AUDIO && cp->sample_rate > 0) audio++;
    }
    AVPacket* pkt = av_packet_alloc();
    while (av_read_frame(fc, pkt) >= 0) { if (fc->streams[pkt->stream_index]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) pictures++; av_packet_unref(pkt); }
    av_packet_free(&pkt);
    avformat_close_input(&fc);
    CHECK(names.size() == 2 && names[300] == "Gen five" && names[301] == "Six on air", "two programmes 300 '%s' and 301 '%s' (%zu)", names[300].c_str(), names[301].c_str(), names.size());
    CHECK(streams[300] == 2 && streams[301] == 2 && video == 2 && audio == 2, "each programme has its picture and sound (%d video, %d audio)", video, audio);
    CHECK(pictures > 50, "the pictures of both come through: %d", pictures);
    std::printf("generator multiplex: %zu packets, %d pictures\n", out.size() / 188, pictures);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("onair_videogen_" + std::to_string((long long)std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const fs::path pic = dir / "picture.ppm";
    writePicture(pic);
    testEstimate();
    testEncoders();
    testSaveAndGeometry();
    testOverlay();
    testTsFile(dir, pic);
    testH264(dir, pic);
    testEveryEncoder(dir, pic);
    testMpeg2LowRate(dir);
    testGenerator(dir, pic);
    testVideoFile(dir, pic);
    testVideoFileSound(dir, pic);
    testOwnContent(dir, pic);
    testFailures(dir, pic);
    testStopAndOverlayChanges(dir, pic);
    testPreviewOnly(dir);
    testArgs();
    testInstancesAndTransmitter(dir, pic);
    testGeneratorSound(dir, pic);
    testRtmpUrls();
    testRtmpInput(dir);
    testRemuxSynthetic();
    testGeneratorMux(dir, pic);
#ifndef _WIN32
    testStream(pic, false);
    testStream(pic, true);
#else
    std::printf("streaming: skipped on Windows\n");
#endif
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("videogen: all passed\n");
    return 0;
}
