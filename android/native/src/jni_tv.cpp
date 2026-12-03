// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TV picture and sound on the phone (docs/ANDROID-4.0.md): the transport stream of the TV modes, cut down to the packets of the service
// the user picked, for the app's own demultiplexer (tv/TsDemux.kt) and the phone's decoders (MediaCodec). Nothing is decoded here and
// no codec is in this library: the elementary streams go to the decoders Android itself provides.
//
// THREADING: unlike the other bridge calls these may run on the app's TV thread. They touch only the packet ring below (its own lock)
// and the engine's packet tap and service snapshot, which the engine guards itself (tsMu_).
#include <jni.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "dect2/engine/engine.h"
#include "dect2/tv/avsplus_dec.h"
#include "dect2/tv/tv_dra.h"
#include "dect2/tv/dvb_text.h"
#include "jni_radio.h"

using namespace dect2;

namespace {

constexpr size_t kPkt = 188;
constexpr size_t kRingPackets = 40000;   // ~7.5 MB: about 6 s of a 10 Mbit/s service, so a slow decoder start loses nothing

struct TvRing {
    std::mutex mu;
    std::condition_variable cv;
    std::vector<uint8_t> buf = std::vector<uint8_t>(kRingPackets * kPkt);
    size_t head = 0, count = 0;           // packets: oldest at head
    std::vector<uint8_t> want = std::vector<uint8_t>(8192, 0);
    bool all = false;                     // every PID (no service picked yet: nothing is kept)
    bool open = false;
    uint64_t seen = 0, kept = 0, dropped = 0;
    double streamSecs = 0;

    void push(const uint8_t* pk, size_t n, double secs) {
        std::lock_guard<std::mutex> lk(mu);
        seen += n;
        streamSecs += secs;
        size_t added = 0;
        for (size_t i = 0; i < n; i++) {
            const uint8_t* p = pk + i * kPkt;
            if (p[0] != 0x47) continue;
            const int pid = ((p[1] & 0x1F) << 8) | p[2];
            if (!all && !want[(size_t)pid]) continue;
            if (count == kRingPackets) { head = (head + 1) % kRingPackets; count--; dropped++; }   // the reader is too slow: lose the oldest
            memcpy(&buf[((head + count) % kRingPackets) * kPkt], p, kPkt);
            count++; kept++; added++;
        }
        if (added) cv.notify_one();
    }
    void clear() { head = 0; count = 0; }
};

TvRing gRing;

std::string esc(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 2);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
std::string q(const std::string& s) { return "\"" + esc(s) + "\""; }
std::string num(double v) { char b[32]; snprintf(b, sizeof b, "%.6g", v); return b; }

jstring mkAscii(JNIEnv* e, const std::string& s) {
    // the service names may hold any bytes: build UTF-16 from UTF-8 by hand (a malformed byte becomes U+FFFD) instead of NewStringUTF
    std::u16string u;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0xFFFD; int n = 1;
        auto cont = [&](size_t k) { return k < s.size() && ((unsigned char)s[k] & 0xC0) == 0x80; };
        if (c < 0x80) cp = c;
        else if (c >= 0xC2 && c < 0xE0 && cont(i + 1)) { cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3F); n = 2; }
        else if (c >= 0xE0 && c < 0xF0 && cont(i + 1) && cont(i + 2)) { cp = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); n = 3; }
        else if (c >= 0xF0 && c < 0xF5 && cont(i + 1) && cont(i + 2) && cont(i + 3)) {
            cp = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F); n = 4;
        }
        i += (size_t)n;
        if (cp >= 0x10000) { cp -= 0x10000; u.push_back((char16_t)(0xD800 + (cp >> 10))); u.push_back((char16_t)(0xDC00 + (cp & 0x3FF))); }
        else u.push_back((char16_t)cp);
    }
    return e->NewString(reinterpret_cast<const jchar*>(u.data()), (jsize)u.size());
}

void installTap(bool on) {
    Engine* eng = onair::bridgeEngine();
    if (!eng) return;
    if (on) eng->setPacketTap([](const uint8_t* pk, size_t n, const TsSnapshot*, double secs) { gRing.push(pk, n, secs); });
    else eng->setPacketTap(nullptr);
}

} // namespace


// Character sets for the programme guide and service names. Bionic's iconv has no Big5, GBK or GB 18030, so Chinese DTMB text (Hong Kong Big5, mainland GB 2312)
// came out as raw bytes (issue #517). java.nio.charset on the phone has them: String(bytes, name).getBytes("UTF-8"), from any thread (attached on first use).
namespace {
JavaVM* gTvVm = nullptr;
jclass gStringCls = nullptr;
jmethodID gStrNew = nullptr, gStrBytes = nullptr;

bool javaConvert(const char* charset, const uint8_t* p, int n, std::string& out) {
    if (!gTvVm || !gStringCls || n <= 0) return false;
    JNIEnv* e = nullptr;
    bool attached = false;
    if (gTvVm->GetEnv(reinterpret_cast<void**>(&e), JNI_VERSION_1_6) != JNI_OK) {
        if (gTvVm->AttachCurrentThread(&e, nullptr) != JNI_OK) return false;
        attached = true;
    }
    std::string name = charset;
    if (name == "GB2312") name = "GB18030";
    else if (name == "BIG5") name = "Big5-HKSCS";   // superset of Big5 with the Hong Kong characters
    else if (name == "UCS-2BE") name = "UTF-16BE";
    bool ok = false;
    jbyteArray in = e->NewByteArray(n);
    jstring cs = e->NewStringUTF(name.c_str());
    jstring utf8 = e->NewStringUTF("UTF-8");
    if (in && cs && utf8) {
        e->SetByteArrayRegion(in, 0, n, reinterpret_cast<const jbyte*>(p));
        jobject str = e->NewObject(gStringCls, gStrNew, in, cs);
        if (!e->ExceptionCheck() && str) {
            jbyteArray res = (jbyteArray)e->CallObjectMethod(str, gStrBytes, utf8);
            if (!e->ExceptionCheck() && res) {
                const jsize m = e->GetArrayLength(res);
                out.resize((size_t)m);
                if (m) e->GetByteArrayRegion(res, 0, m, reinterpret_cast<jbyte*>(&out[0]));
                ok = true;
            }
            if (res) e->DeleteLocalRef(res);
        }
        if (str) e->DeleteLocalRef(str);
    }
    if (e->ExceptionCheck()) e->ExceptionClear();   // unknown charset name: iconv gets its turn
    if (in) e->DeleteLocalRef(in);
    if (cs) e->DeleteLocalRef(cs);
    if (utf8) e->DeleteLocalRef(utf8);
    if (attached) gTvVm->DetachCurrentThread();
    return ok;
}
} // namespace

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    gTvVm = vm;
    JNIEnv* e = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&e), JNI_VERSION_1_6) == JNI_OK && e) {
        jclass c = e->FindClass("java/lang/String");
        if (c) {
            gStringCls = (jclass)e->NewGlobalRef(c);
            gStrNew = e->GetMethodID(c, "<init>", "([BLjava/lang/String;)V");
            gStrBytes = e->GetMethodID(c, "getBytes", "(Ljava/lang/String;)[B");
            e->DeleteLocalRef(c);
        }
        if (e->ExceptionCheck()) { e->ExceptionClear(); gStringCls = nullptr; }
        if (gStringCls && gStrNew && gStrBytes) dect2::dvbsi::setExternalConvert(javaConvert);
    }
    return JNI_VERSION_1_6;
}

#define TFN(ret, name) extern "C" JNIEXPORT ret JNICALL Java_io_github_adswill_onair_tv_TvNative_##name

// The services of the transport stream (PAT, PMT, SDT of the core's demultiplexer) as JSON:
// {"packets":N,"services":[{"id","name","provider","type","pmt","pcr","ca","scrambled","caState","lcn","now","next","streams":[...]}]}
TFN(jstring, nativeTvServices)(JNIEnv* e, jobject) {
    Engine* eng = onair::bridgeEngine();
    if (!eng) return mkAscii(e, "{\"packets\":0,\"services\":[]}");
    const TsSnapshot s = eng->tsSnapshot();
    std::string o = "{\"packets\":" + std::to_string(s.totalPackets) + ",\"network\":" + q(s.networkName) + ",\"tsid\":" + std::to_string(s.tsid) +
                    ",\"onid\":" + std::to_string(s.onid) + ",\"services\":[";
    bool first = true;
    for (const TsService& sv : s.services) {
        if (!first) o += ','; first = false;
        o += "{\"id\":" + std::to_string(sv.id) + ",\"name\":" + q(sv.name) + ",\"provider\":" + q(sv.provider) + ",\"type\":" + std::to_string(sv.type) +
             ",\"pmt\":" + std::to_string(sv.pmtPid) + ",\"pcr\":" + std::to_string(sv.pcrPid) + ",\"ca\":" + (sv.caFlag ? "true" : "false") +
             ",\"scrambled\":" + (sv.scrambled ? "true" : "false") + ",\"caState\":" + std::to_string((int)sv.caState) + ",\"lcn\":" + std::to_string(sv.lcn) +
             ",\"havePmt\":" + (sv.havePmt ? "true" : "false") + ",\"now\":" + q(sv.now) + ",\"next\":" + q(sv.next) + ",\"streams\":[";
        for (size_t i = 0; i < sv.streams.size(); i++) {
            const TsStream& st = sv.streams[i];
            o += std::string(i ? "," : "") + "{\"pid\":" + std::to_string(st.pid) + ",\"type\":" + std::to_string(st.streamType) + ",\"codec\":" + q(st.codec) +
                 ",\"kind\":" + q(st.kind) + ",\"lang\":" + q(st.lang) + ",\"kbps\":" + num(st.kbps) + ",\"scrambled\":" + (st.scrambled ? "true" : "false") + ",\"subs\":[";
            for (size_t k = 0; k < st.subs.size(); k++) {
                const TsSubEntry& se = st.subs[k];
                bool hi = false;
                const std::string kind = subtitleTypeName(se, &hi);
                o += std::string(k ? "," : "") + "{\"lang\":" + q(se.lang) + ",\"name\":" + q(isoLanguageName(se.lang)) + ",\"kind\":" + q(kind) +
                     ",\"hi\":" + (hi ? "true" : "false") + ",\"ttx\":" + (se.teletext ? "true" : "false") + ",\"page\":" + std::to_string(se.page) + "}";
            }
            o += "]}";
        }
        o += "]}";
    }
    return mkAscii(e, o + "]}");
}

// Keep the packets of these PIDs (comma separated, e.g. "256,257,4096") from now on; "" = keep nothing and take the tap off.
// The ring is emptied: what was kept for an earlier service is not handed out.
TFN(jboolean, nativeTvSelect)(JNIEnv* e, jobject, jstring pids) {
    std::string s;
    if (pids) { const char* c = e->GetStringUTFChars(pids, nullptr); if (c) { s = c; e->ReleaseStringUTFChars(pids, c); } }
    bool any = false;
    {
        std::lock_guard<std::mutex> lk(gRing.mu);
        std::fill(gRing.want.begin(), gRing.want.end(), 0);
        gRing.all = false;
        size_t i = 0;
        while (i < s.size()) {
            size_t j = s.find(',', i);
            if (j == std::string::npos) j = s.size();
            const int pid = atoi(s.substr(i, j - i).c_str());
            if (pid >= 0 && pid < 8192 && j > i) { gRing.want[(size_t)pid] = 1; any = true; }
            i = j + 1;
        }
        gRing.clear();
        gRing.open = any;
        gRing.cv.notify_all();
    }
    installTap(any);
    return any ? JNI_TRUE : JNI_FALSE;
}

// Copies whole packets (188 bytes each) into buf; waits up to timeoutMs for the first one. Returns the bytes copied (0 = none yet,
// -1 = no service selected).
TFN(jint, nativeTvRead)(JNIEnv* e, jobject, jbyteArray out, jint timeoutMs) {
    const jsize cap = e->GetArrayLength(out);
    const size_t want = (size_t)std::max<jsize>(0, cap) / kPkt;
    if (want == 0) return 0;
    std::vector<uint8_t> tmp;
    {
        std::unique_lock<std::mutex> lk(gRing.mu);
        if (!gRing.open) return -1;
        if (gRing.count == 0 && timeoutMs > 0)
            gRing.cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [] { return gRing.count > 0 || !gRing.open; });
        if (!gRing.open) return -1;
        const size_t n = std::min(want, gRing.count);
        tmp.resize(n * kPkt);
        for (size_t k = 0; k < n; k++) memcpy(&tmp[k * kPkt], &gRing.buf[((gRing.head + k) % kRingPackets) * kPkt], kPkt);
        gRing.head = (gRing.head + n) % kRingPackets;
        gRing.count -= n;
    }
    if (!tmp.empty()) e->SetByteArrayRegion(out, 0, (jsize)tmp.size(), reinterpret_cast<const jbyte*>(tmp.data()));
    return (jint)tmp.size();
}

// "seen\tkept\tdropped\tqueued\tstreamSeconds": packets of the whole stream, packets kept for the service, packets lost because the app
// read too slowly, packets waiting now, seconds of stream the receiver delivered since the start
TFN(jstring, nativeTvStats)(JNIEnv* e, jobject) {
    std::lock_guard<std::mutex> lk(gRing.mu);
    return mkAscii(e, std::to_string(gRing.seen) + "\t" + std::to_string(gRing.kept) + "\t" + std::to_string(gRing.dropped) + "\t" +
                          std::to_string(gRing.count) + "\t" + num(gRing.streamSecs));
}

// The newest picture of the analogue TV modes (docs/ANDROID-PLAYER-4.1.md): which = 0 Analog TV (AtvReceiver), 1 MAC (MacReceiver), 2 FPV video
// (FpvReceiver). The receivers already make these pictures for the desktop; nothing is decoded here. meta (at least 6): in meta[0] the number of
// the picture shown last; out: meta = {seq, width, height, colour 0/1, untuned (snow) 0/1, field rate}. The RGBA goes into out with alpha 255.
// Returns the bytes copied, 0 when there is no newer picture, or -(bytes needed) when out is too small (meta is filled then).
TFN(jint, nativeAnalogFrame)(JNIEnv* e, jobject, jint which, jdoubleArray meta, jbyteArray out) {
    Engine* eng = onair::bridgeEngine();
    if (!eng || !meta || !out || e->GetArrayLength(meta) < 6) return 0;
    jdouble m[6] = {0, 0, 0, 0, 0, 0};
    e->GetDoubleArrayRegion(meta, 0, 1, m);
    uint64_t seq = m[0] > 0 ? (uint64_t)m[0] : 0;
    std::shared_ptr<const AtvFrame> f;
    if (which == 0) f = eng->atv().frame(seq);
    else if (which == 1) f = eng->mac().frame(seq);
    else if (which == 2) f = eng->fpv().frame(seq);
    if (!f || f->width <= 0 || f->height <= 0 || f->rgba.size() < (size_t)f->width * (size_t)f->height * 4) return 0;
    m[0] = (double)f->seq; m[1] = f->width; m[2] = f->height; m[3] = f->colour ? 1 : 0; m[4] = f->untuned ? 1 : 0; m[5] = f->fieldRate;
    e->SetDoubleArrayRegion(meta, 0, 6, m);
    const size_t bytes = (size_t)f->width * (size_t)f->height * 4;
    if ((size_t)e->GetArrayLength(out) < bytes) return -(jint)bytes;
    jbyte* dst = e->GetByteArrayElements(out, nullptr);
    if (!dst) return 0;
    const uint8_t* src = f->rgba.data();
    for (size_t i = 0; i < bytes; i += 4) { dst[i] = (jbyte)src[i]; dst[i + 1] = (jbyte)src[i + 1]; dst[i + 2] = (jbyte)src[i + 2]; dst[i + 3] = (jbyte)0xFF; }
    e->ReleaseByteArrayElements(out, dst, 0);
    return (jint)bytes;
}


// ---- the user-installed add-on (docs/CODECS.md): AVS+ video and AC-3 / E-AC-3 sound from a stock FFmpeg library the user put in the add-on folder.
// Nothing is bundled. The player thread is the only caller of the open / send / read calls, so the decoders need no lock.
namespace {
std::unique_ptr<AvsPlusDecoder> gAvs(new AvsPlusDecoder);   // a closed decoder is a new one (the class cannot be assigned)
std::unique_ptr<AddonAudioDecoder> gAud(new AddonAudioDecoder);
// DRA sound (#740): the user's DRA add-on through TvDraDecoder, behind the same open / feed / read calls as the Dolby add-ons
std::unique_ptr<TvDraDecoder> gDra;
std::vector<DraPcm> gDraOut;
size_t gDraNext = 0;

inline uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

// YUV 4:2:0 (limited or full range) to RGBA, BT.601 for pictures up to 576 lines and BT.709 above
bool yuvToRgba(const AvsPicture& p, uint8_t* dst) {
    const bool full = (p.format == 12);   // AV_PIX_FMT_YUVJ420P
    if (p.format != 0 && p.format != 12) return false;   // AV_PIX_FMT_YUV420P
    // a decoder's picture with a flipped or too-narrow stride would read outside its planes (#753): refuse it instead of crashing
    if (p.linesize[0] < p.w || p.linesize[1] < (p.w + 1) / 2 || p.linesize[2] < (p.w + 1) / 2) return false;
    const bool hd = p.h > 576;
    const int crv = hd ? 459 : 409, cgu = hd ? 55 : 100, cgv = hd ? 136 : 208, cbu = hd ? 541 : 516;   // x256
    for (int y = 0; y < p.h; y++) {
        const uint8_t* yp = p.data[0] + (size_t)y * p.linesize[0];
        const uint8_t* up = p.data[1] + (size_t)(y >> 1) * p.linesize[1];
        const uint8_t* vp = p.data[2] + (size_t)(y >> 1) * p.linesize[2];
        uint8_t* o = dst + (size_t)y * p.w * 4;
        for (int x = 0; x < p.w; x++) {
            const int Y = full ? yp[x] * 256 : (yp[x] - 16) * 298;
            const int U = up[x >> 1] - 128, V = vp[x >> 1] - 128;
            o[0] = clamp8((Y + crv * V + 128) >> 8);
            o[1] = clamp8((Y - cgu * U - cgv * V + 128) >> 8);
            o[2] = clamp8((Y + cbu * U + 128) >> 8);
            o[3] = 255; o += 4;
        }
    }
    return true;
}
std::string jstr(JNIEnv* e, jstring s) {
    std::string r;
    if (s) { const char* c = e->GetStringUTFChars(s, nullptr); if (c) { r = c; e->ReleaseStringUTFChars(s, c); } }
    return r;
}
} // namespace

// Is the add-on's decoder there: "avsplus" (AVS+ video), "ac3" or "eac3" (Dolby sound).
TFN(jboolean, nativeAddonStatus)(JNIEnv* e, jobject, jstring name) {
    const std::string n = jstr(e, name);
    avsPlusPoll();
    if (n == "dra") return cdr::draAvailable() ? JNI_TRUE : JNI_FALSE;
    return (n == "avsplus" ? avsPlusAvailable() : addonDecoderAvailable(n)) ? JNI_TRUE : JNI_FALSE;
}
TFN(jboolean, nativeAvsOpen)(JNIEnv*, jobject) { return gAvs->open() ? JNI_TRUE : JNI_FALSE; }
TFN(void, nativeAvsClose)(JNIEnv*, jobject) { gAvs.reset(new AvsPlusDecoder); }
TFN(void, nativeAvsFlush)(JNIEnv*, jobject) { if (gAvs->isOpen()) gAvs->flush(); }
// One access unit in (bytes 0..size of data, presentation time in microseconds, key frame flag).
TFN(jboolean, nativeAvsSend)(JNIEnv* e, jobject, jbyteArray data, jint size, jlong ptsUs, jboolean key) {
    if (!data || size <= 0 || !gAvs->isOpen()) return JNI_FALSE;
    const jsize n = std::min(size, e->GetArrayLength(data));
    std::vector<uint8_t> tmp((size_t)n);
    e->GetByteArrayRegion(data, 0, n, reinterpret_cast<jbyte*>(tmp.data()));
    return gAvs->send(tmp.data(), tmp.size(), ptsUs, key == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}
// The next picture as RGBA into out; meta (3) = {width, height, pts}. The bytes copied, 0 when none is ready, -(bytes needed) when out is too small.
TFN(jint, nativeAvsFrame)(JNIEnv* e, jobject, jlongArray meta, jbyteArray out) {
    if (!meta || !out || e->GetArrayLength(meta) < 3 || !gAvs->isOpen()) return 0;
    AvsPicture p;
    if (!gAvs->receive(p) || p.w <= 0 || p.h <= 0 || !p.data[0] || !p.data[1] || !p.data[2]) return 0;
    const size_t bytes = (size_t)p.w * (size_t)p.h * 4;
    jlong m[3] = {p.w, p.h, p.pts};
    e->SetLongArrayRegion(meta, 0, 3, m);
    if ((size_t)e->GetArrayLength(out) < bytes) return -(jint)bytes;   // the picture is lost; the caller sizes the buffer from meta
    std::vector<uint8_t> rgba(bytes);
    if (!yuvToRgba(p, rgba.data())) return 0;
    e->SetByteArrayRegion(out, 0, (jsize)bytes, reinterpret_cast<const jbyte*>(rgba.data()));
    return (jint)bytes;
}

TFN(jboolean, nativeAudOpen)(JNIEnv* e, jobject, jstring name) {
    const std::string n = jstr(e, name);
    gDra.reset(); gDraOut.clear(); gDraNext = 0;
    if (n == "dra") {
        std::unique_ptr<TvDraDecoder> d(new TvDraDecoder);
        if (!d->usable()) return JNI_FALSE;
        gDra = std::move(d);
        return JNI_TRUE;
    }
    return gAud->open(n) ? JNI_TRUE : JNI_FALSE;
}
TFN(void, nativeAudClose)(JNIEnv*, jobject) { gAud.reset(new AddonAudioDecoder); gDra.reset(); gDraOut.clear(); gDraNext = 0; }
TFN(jboolean, nativeAudFeed)(JNIEnv* e, jobject, jbyteArray data, jint size, jlong ptsUs) {
    if (gDra) {
        if (!data || size <= 0) return JNI_FALSE;
        const jsize dn = std::min(size, e->GetArrayLength(data));
        std::vector<uint8_t> dt((size_t)dn);
        e->GetByteArrayRegion(data, 0, dn, reinterpret_cast<jbyte*>(dt.data()));
        if (gDraNext >= gDraOut.size()) { gDraOut.clear(); gDraNext = 0; }
        return gDra->feed(dt.data(), dt.size(), (double)ptsUs / 1e6, gDraOut) > 0 ? JNI_TRUE : JNI_FALSE;
    }
    if (!data || size <= 0 || !gAud->isOpen()) return JNI_FALSE;
    const jsize n = std::min(size, e->GetArrayLength(data));
    std::vector<uint8_t> tmp((size_t)n);
    e->GetByteArrayRegion(data, 0, n, reinterpret_cast<jbyte*>(tmp.data()));
    return gAud->send(tmp.data(), tmp.size(), ptsUs) ? JNI_TRUE : JNI_FALSE;
}
// The next block of sound (interleaved stereo S16) into out; meta (2) = {sample rate, pts}. Samples copied (both channels counted), 0 when none yet, -(needed) when out is too small.
TFN(jint, nativeAudRead)(JNIEnv* e, jobject, jshortArray out, jlongArray meta) {
    if (gDra) {
        if (!out || !meta || e->GetArrayLength(meta) < 2 || gDraNext >= gDraOut.size()) return 0;
        const DraPcm& c = gDraOut[gDraNext];
        const size_t cnt = c.stereo.size();
        if ((size_t)e->GetArrayLength(out) < cnt) return -(jint)cnt;
        std::vector<jshort> sh(cnt);
        for (size_t k = 0; k < cnt; k++) { const float v = std::max(-1.0f, std::min(1.0f, c.stereo[k])); sh[k] = (jshort)(v * 32767.0f); }
        jlong m[2] = {c.rate, c.pts < 0 ? (jlong)INT64_MIN : (jlong)(c.pts * 1e6)};
        e->SetLongArrayRegion(meta, 0, 2, m);
        e->SetShortArrayRegion(out, 0, (jsize)cnt, sh.data());
        gDraNext++;
        return (jint)cnt;
    }
    if (!out || !meta || e->GetArrayLength(meta) < 2 || !gAud->isOpen()) return 0;
    AddonPcm pcm;
    if (!gAud->receive(pcm) || pcm.samples.empty()) return 0;
    jlong m[2] = {pcm.sampleRate, pcm.pts};
    e->SetLongArrayRegion(meta, 0, 2, m);
    if ((size_t)e->GetArrayLength(out) < pcm.samples.size()) return -(jint)pcm.samples.size();
    e->SetShortArrayRegion(out, 0, (jsize)pcm.samples.size(), reinterpret_cast<const jshort*>(pcm.samples.data()));
    return (jint)pcm.samples.size();
}
