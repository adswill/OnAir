// CMMB GY/T 220.2 multiplex frame → MPEG-TS (TEMPORARY player bridge). See cmmb_mfs.h.
#include "dect2/cmmb/cmmb_mfs.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace dect2::cmmb {
namespace {

uint32_t crc32Mpeg2(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)data[i] << 24;
        for (int b = 0; b < 8; b++) {
            if (crc & 0x80000000u) crc = (crc << 1) ^ 0x04C11DB7u;
            else crc <<= 1;
        }
    }
    return crc;
}

// GY/Z 234 multiplex-block header CRC: x^8+x^5+x^4+1, init 0, MSB first.
uint8_t crc8Mux(const uint8_t* d, size_t n) {
    uint8_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}

int takeBits(const uint8_t* p, int& bitPos, int nbits) {
    int v = 0;
    for (int i = 0; i < nbits; i++) {
        const int bi = bitPos++;
        v = (v << 1) | ((p[bi >> 3] >> (7 - (bi & 7))) & 1);
    }
    return v;
}

void putPts(std::vector<uint8_t>& p, int marker, int64_t pts) {
    p.push_back((uint8_t)((marker << 4) | (((pts >> 30) & 7) << 1) | 1));
    p.push_back((uint8_t)((pts >> 22) & 0xFF));
    p.push_back((uint8_t)((((pts >> 15) & 0x7F) << 1) | 1));
    p.push_back((uint8_t)((pts >> 7) & 0xFF));
    p.push_back((uint8_t)(((pts & 0x7F) << 1) | 1));
}

struct MfsHead {
    int total = 0, mfId = -1, payload = 0;
};
MfsHead parseMfs(const uint8_t* p, size_t n) {
    MfsHead h;
    if (n < 9 || p[0] || p[1] || p[2] || p[3] != 1) return h;
    const int hdrLen = p[4];
    if (hdrLen < 12 || hdrLen > 80 || n < (size_t)hdrLen + 4) return h;
    const uint32_t stored = (uint32_t)p[hdrLen] << 24 | (uint32_t)p[hdrLen + 1] << 16 |
                            (uint32_t)p[hdrLen + 2] << 8 | (uint32_t)p[hdrLen + 3];
    if (crc32Mpeg2(p, (size_t)hdrLen) != stored) return h;
    int bp = 40;
    takeBits(p, bp, 5);
    takeBits(p, bp, 5);
    const int mfId = takeBits(p, bp, 6);
    takeBits(p, bp, 2);
    const int next = takeBits(p, bp, 1);
    takeBits(p, bp, 3);
    takeBits(p, bp, 2);
    for (int i = 0; i < 6; i++) takeBits(p, bp, 4);
    takeBits(p, bp, 4);
    const int nsf = takeBits(p, bp, 4);
    if (nsf < 1 || nsf > 15) return h;
    int payload = 0;
    for (int s = 0; s < nsf; s++) payload += takeBits(p, bp, 24);
    if (next) takeBits(p, bp, 40);
    h.total = hdrLen + 4;
    h.mfId = mfId;
    h.payload = payload;
    return h;
}

struct SubHead {
    bool ok = false;
    int headerBytes = 0;   // including CRC
    uint32_t startTime = 0;
    int vidLen = 0, audLen = 0, dataLen = 0;
    int vidAlgo = -1, audAlgo = -1;
};
SubHead parseSub(const uint8_t* sf, size_t n) {
    SubHead h;
    if (n < 6) return h;
    const int hdrLen = sf[0];
    if (hdrLen < 2 || hdrLen + 4 > (int)n) return h;
    if (crc32Mpeg2(sf, (size_t)hdrLen) !=
        ((uint32_t)sf[hdrLen] << 24 | (uint32_t)sf[hdrLen + 1] << 16 | (uint32_t)sf[hdrLen + 2] << 8 |
         (uint32_t)sf[hdrLen + 3]))
        return h;
    const int flags = sf[1];
    const int startInd = (flags >> 7) & 1, vidInd = (flags >> 6) & 1, audInd = (flags >> 5) & 1;
    const int dataInd = (flags >> 4) & 1, extInd = (flags >> 3) & 1;
    int bp = 16;
    if (startInd) h.startTime = (uint32_t)takeBits(sf, bp, 32);
    int nVid = 0, nAud = 0;
    if (vidInd) {
        h.vidLen = takeBits(sf, bp, 21);
        nVid = takeBits(sf, bp, 3);
    }
    if (audInd) {
        h.audLen = takeBits(sf, bp, 21);
        nAud = takeBits(sf, bp, 3);
    }
    if (dataInd) {
        h.dataLen = takeBits(sf, bp, 21);
        takeBits(sf, bp, 3);
    }
    if (extInd) {
        for (int i = 0; i < nVid; i++) {
            const int algo = takeBits(sf, bp, 3);
            if (i == 0) h.vidAlgo = algo;
            const int br = takeBits(sf, bp, 1), disp = takeBits(sf, bp, 1), res = takeBits(sf, bp, 1),
                      fr = takeBits(sf, bp, 1);
            takeBits(sf, bp, 1);
            if (br) takeBits(sf, bp, 16);
            if (disp) {
                takeBits(sf, bp, 6);
                takeBits(sf, bp, 6);
                takeBits(sf, bp, 3);
                takeBits(sf, bp, 1);
            }
            if (res) {
                takeBits(sf, bp, 4);
                takeBits(sf, bp, 10);
                takeBits(sf, bp, 10);
            }
            if (fr) {
                takeBits(sf, bp, 4);
                takeBits(sf, bp, 4);
            }
        }
        for (int j = 0; j < nAud; j++) {
            const int algo = takeBits(sf, bp, 4);
            if (j == 0) h.audAlgo = algo;
            const int br = takeBits(sf, bp, 1), sr = takeBits(sf, bp, 1), desc = takeBits(sf, bp, 1);
            takeBits(sf, bp, 1);
            if (br) {
                takeBits(sf, bp, 14);
                takeBits(sf, bp, 2);
            }
            if (sr) {
                takeBits(sf, bp, 4);
                takeBits(sf, bp, 4);
            }
            if (desc) takeBits(sf, bp, 24);
        }
    }
    h.ok = true;
    h.headerBytes = hdrLen + 4;
    return h;
}

struct VidUnit {
    int len = 0, ftype = 0;
    int64_t pts = -1;   // 90 kHz, -1 unknown
};
bool parseVideoSection(const uint8_t* sec, size_t n, uint32_t startTime, std::vector<VidUnit>& units,
                       std::vector<std::vector<uint8_t>>& parts) {
    if (n < 6) return false;
    int bp = 0;
    const int hlen = takeBits(sec, bp, 12);
    takeBits(sec, bp, 4);
    if (hlen < 2 || hlen + 4 > (int)n) return false;
    if (crc32Mpeg2(sec, (size_t)hlen) !=
        ((uint32_t)sec[hlen] << 24 | (uint32_t)sec[hlen + 1] << 16 | (uint32_t)sec[hlen + 2] << 8 |
         (uint32_t)sec[hlen + 3]))
        return false;
    units.clear();
    while (bp + 24 <= hlen * 8) {
        VidUnit u;
        u.len = takeBits(sec, bp, 16);
        u.ftype = takeBits(sec, bp, 3);
        takeBits(sec, bp, 3);   // stream
        takeBits(sec, bp, 1);   // end
        const int rti = takeBits(sec, bp, 1);
        int rt = 0;
        if (rti) rt = takeBits(sec, bp, 16);
        // GY/T 220.2: times are 1/22500 s → 90 kHz PTS = *4
        u.pts = ((int64_t)startTime + rt) * 4;
        units.push_back(u);
    }
    const uint8_t* payload = sec + hlen + 4;
    size_t off = 0, payN = n - (size_t)hlen - 4;
    parts.clear();
    for (const VidUnit& u : units) {
        if (off + (size_t)u.len > payN) return false;
        parts.emplace_back(payload + off, payload + off + u.len);
        off += (size_t)u.len;
    }
    return true;
}

// Audio section header on this IQ is byte-aligned: unit count, then count × (16-bit length + 8-bit
// flags + 16-bit relative time at 1/22500 s), then CRC-32. Verified on real MF2/MF3: the middle byte
// is constant (0x1F) and the low 16 bits step by 960 (= one HE-AAC AU at 48 kHz). Treating all 24
// bits as relative time pushed audio PTS ~90 s ahead of video (slideshow / A/V −87 s).
struct AudUnit {
    int len = 0;
    int64_t pts = -1;
};
bool parseAudioSection(const uint8_t* sec, size_t n, uint32_t startTime, std::vector<AudUnit>& units,
                       std::vector<std::vector<uint8_t>>& parts) {
    units.clear();
    parts.clear();
    if (n < 6) return false;
    int hlen = -1;
    if (sec[0] >= 1 && sec[0] <= 60) {
        const int trial = 1 + (int)sec[0] * 5;
        if (trial + 4 <= (int)n &&
            crc32Mpeg2(sec, (size_t)trial) ==
                ((uint32_t)sec[trial] << 24 | (uint32_t)sec[trial + 1] << 16 | (uint32_t)sec[trial + 2] << 8 |
                 (uint32_t)sec[trial + 3]))
            hlen = trial;
    }
    if (hlen < 0) {
        for (int trial = 2; trial + 4 <= (int)n && trial < 400; trial++) {
            if (crc32Mpeg2(sec, (size_t)trial) ==
                ((uint32_t)sec[trial] << 24 | (uint32_t)sec[trial + 1] << 16 | (uint32_t)sec[trial + 2] << 8 |
                 (uint32_t)sec[trial + 3])) {
                hlen = trial;
                break;
            }
        }
    }
    if (hlen < 2) return false;
    const int nUnits = (hlen - 1) / 5;
    if (nUnits < 1 || 1 + nUnits * 5 != hlen) return false;
    size_t off = 0;
    const uint8_t* payload = sec + hlen + 4;
    const size_t payN = n - (size_t)hlen - 4;
    for (int i = 0; i < nUnits; i++) {
        const int p = 1 + i * 5;
        AudUnit u;
        u.len = ((int)sec[p] << 8) | sec[p + 1];
        // byte p+2: flags (0x1F on this stream); bytes p+3..p+4: relative time (1/22500 s)
        const uint32_t rt = ((uint32_t)sec[p + 3] << 8) | sec[p + 4];
        u.pts = ((int64_t)startTime + rt) * 4;   // → 90 kHz
        if (off + (size_t)u.len > payN) return false;
        units.push_back(u);
        parts.emplace_back(payload + off, payload + off + u.len);
        off += (size_t)u.len;
    }
    return !units.empty();
}

// ADTS header for one raw AAC/HE-AAC access unit (profile AAC-LC=1; srIdx 6 = 24 kHz HE-AAC core).
std::vector<uint8_t> adtsFrame(const uint8_t* au, size_t n, int srIdx, int channels) {
    std::vector<uint8_t> out;
    if (!au || n < 1 || n > 8191) return out;
    const int full = (int)n + 7;
    out.resize(7 + n);
    out[0] = 0xFF;
    out[1] = 0xF1;
    out[2] = (uint8_t)(((1 & 3) << 6) | ((srIdx & 0xF) << 2) | ((channels >> 2) & 1));
    out[3] = (uint8_t)(((channels & 3) << 6) | ((full >> 11) & 3));
    out[4] = (uint8_t)((full >> 3) & 0xFF);
    out[5] = (uint8_t)(((full & 7) << 5) | 0x1F);
    out[6] = 0xFC;
    std::memcpy(out.data() + 7, au, n);
    return out;
}

// Mode-2 audio RTP payload → one elementary-stream buffer for the TS.
// HE-AAC/AAC (algo 1/2): first byte is an AU length-minus-1 prefix on this stream; rest is the AAC AU.
// DRA (algo 0): GY/Z 234 Annex A 16-bit payload header, then DRA frames (0x7FFF…).
std::vector<uint8_t> audioEsFromMode2(const uint8_t* pay, size_t n, int audAlgo) {
    std::vector<uint8_t> out;
    if (!pay || n < 2) return out;
    if (audAlgo == 1 || audAlgo == 2) {
        size_t off = 0;
        // length-minus-1 prefix when it matches the rest of the payload
        if (pay[0] + 1 == (int)n) off = 1;
        if (off >= n) return out;
        // HE-AAC: GY/Z 234 — when the signalled rate is 48 kHz the core is 24 kHz (ADTS idx 6).
        return adtsFrame(pay + off, n - off, 6, 2);
    }
    if (audAlgo == 0) {
        // Annex A: 2-byte DRA RTP payload header, then DRA frame(s)
        if (n <= 2) return out;
        out.assign(pay + 2, pay + n);
        return out;
    }
    return out;
}

// Mode-2 multiplex blocks → RTP payloads (type 0 = video).
bool muxPayloads(const uint8_t* unit, size_t n, int wantType, std::vector<std::vector<uint8_t>>& out) {
    size_t off = 0;
    while (off + 4 <= n) {
        if (unit[off] != 0x55) {
            const void* p = memchr(unit + off, 0x55, n - off);
            if (!p) break;
            off = (size_t)((const uint8_t*)p - unit);
            continue;
        }
        const uint8_t b1 = unit[off + 1], b2 = unit[off + 2];
        const int typ = (b1 >> 4) & 3;
        const int plen = ((b1 & 0xF) << 8) | b2;
        size_t hdrLen = typ == 2 ? 5 : 4;
        if (off + hdrLen + (size_t)plen > n) break;
        if (crc8Mux(unit + off, hdrLen - 1) != unit[off + hdrLen - 1]) {
            off++;
            continue;
        }
        if (typ == wantType) out.emplace_back(unit + off + hdrLen, unit + off + hdrLen + plen);
        off += hdrLen + (size_t)plen;
    }
    return !out.empty();
}

// RFC 3984 payloads → one Annex-B access unit (AU may contain several NALs).
std::vector<uint8_t> depacketizeH264(const std::vector<std::vector<uint8_t>>& rtp) {
    std::vector<uint8_t> out;
    for (const auto& pay : rtp) {
        if (pay.empty()) continue;
        const int nalType = pay[0] & 0x1F;
        if (nalType <= 23) {
            out.insert(out.end(), {0, 0, 0, 1});
            out.insert(out.end(), pay.begin(), pay.end());
        } else if (nalType == 24) {   // STAP-A
            size_t i = 1;
            while (i + 2 <= pay.size()) {
                const size_t sz = ((size_t)pay[i] << 8) | pay[i + 1];
                i += 2;
                if (i + sz > pay.size()) break;
                out.insert(out.end(), {0, 0, 0, 1});
                out.insert(out.end(), pay.begin() + (long)i, pay.begin() + (long)(i + sz));
                i += sz;
            }
        } else if (nalType == 28 && pay.size() >= 2) {   // FU-A
            const uint8_t fu = pay[1];
            const int s = (fu >> 7) & 1, nt = fu & 0x1F;
            if (s) {
                out.insert(out.end(), {0, 0, 0, 1});
                out.push_back((uint8_t)((pay[0] & 0xE0) | nt));
            }
            out.insert(out.end(), pay.begin() + 2, pay.end());
        }
    }
    return out;
}

} // namespace

uint32_t mfsCrc32(const uint8_t* data, size_t n) { return crc32Mpeg2(data, n); }

bool mfsHeaderOk(const uint8_t* p, size_t n, int* mfId, int* headerBytes, int* payloadBytes) {
    const MfsHead h = parseMfs(p, n);
    if (!h.total) return false;
    if (mfId) *mfId = h.mfId;
    if (headerBytes) *headerBytes = h.total;
    if (payloadBytes) *payloadBytes = h.payload;
    return true;
}

void MfsToTs::reset() {
    st_ = {};
    std::fill(cc_, cc_ + 8192, 0);
    pmtVersion_ = 0;
    programs_ = 0;
    audioPrograms_ = 0;
    std::fill(audioStreamType_, audioStreamType_ + 64, 0);
}

void MfsToTs::emit(int pid, const uint8_t* d, size_t n, int64_t pcr) {
    if (!sink_) return;
    size_t off = 0;
    do {
        uint8_t o[188];
        const bool start = off == 0;
        const size_t af = pcr >= 0 && start ? 8 : 0;
        const size_t pay = std::min(n - off, (size_t)184 - af);
        const size_t afTotal = 184 - pay;
        o[0] = 0x47;
        o[1] = (uint8_t)((start ? 0x40 : 0) | (pid >> 8));
        o[2] = (uint8_t)pid;
        o[3] = (uint8_t)((afTotal ? 0x30 : 0x10) | (cc_[pid]++ & 15));
        uint8_t* p = o + 4;
        if (afTotal) {
            p[0] = (uint8_t)(afTotal - 1);
            if (afTotal > 1) {
                std::memset(p + 1, 0xFF, afTotal - 1);
                p[1] = af ? 0x10 : 0x00;
                if (af) {
                    const uint64_t base = (uint64_t)pcr >> 9, ext = (uint64_t)pcr & 0x1FF;
                    p[2] = (uint8_t)(base >> 25);
                    p[3] = (uint8_t)(base >> 17);
                    p[4] = (uint8_t)(base >> 9);
                    p[5] = (uint8_t)(base >> 1);
                    p[6] = (uint8_t)(((base & 1) << 7) | 0x7E | (ext >> 8));
                    p[7] = (uint8_t)ext;
                }
            }
            p += afTotal;
        }
        if (pay) std::memcpy(p, d + off, pay);
        off += pay;
        sink_(o);
        st_.tsPackets++;
    } while (off < n);
}

void MfsToTs::emitTables() {
    // PAT: one programme per MF_ID bit in programs_
    std::vector<uint8_t> patBody;
    for (int mf = 1; mf <= 39; mf++) {
        if (!(programs_ & (1ull << mf))) continue;
        const int pmtPid = 0x20 + mf;
        const int prog = mf;
        patBody.push_back((uint8_t)(prog >> 8));
        patBody.push_back((uint8_t)prog);
        patBody.push_back((uint8_t)(0xE0 | (pmtPid >> 8)));
        patBody.push_back((uint8_t)pmtPid);
    }
    if (patBody.empty()) return;
    auto psi = [&](int pid, int tableId, int ext, int version, const std::vector<uint8_t>& body) {
        std::vector<uint8_t> s{0x00, (uint8_t)tableId, 0, 0, (uint8_t)(ext >> 8), (uint8_t)ext,
                               (uint8_t)(0xC1 | ((version & 31) << 1)), 0, 0};
        s.insert(s.end(), body.begin(), body.end());
        // section_length covers everything after the length field through the CRC (pointer byte excluded).
        const size_t len = s.size();   // before CRC: equals (section without pointer) - 3 + 4
        s[2] = (uint8_t)(0xB0 | (len >> 8));
        s[3] = (uint8_t)len;
        const uint32_t crc = crc32Mpeg2(s.data() + 1, s.size() - 1);
        s.push_back((uint8_t)(crc >> 24));
        s.push_back((uint8_t)(crc >> 16));
        s.push_back((uint8_t)(crc >> 8));
        s.push_back((uint8_t)crc);
        emit(pid, s.data(), s.size());
    };
    psi(0, 0x00, 1, 0, patBody);
    for (int mf = 1; mf <= 39; mf++) {
        if (!(programs_ & (1ull << mf))) continue;
        const int pmtPid = 0x20 + mf;
        const int vPid = 0x100 + mf;
        const int aPid = 0x180 + mf;
        const int pcrPid = vPid;
        std::vector<uint8_t> b{(uint8_t)(0xE0 | (pcrPid >> 8)), (uint8_t)pcrPid, 0xF0, 0x00};
        b.push_back(0x1B);   // H.264
        b.push_back((uint8_t)(0xE0 | (vPid >> 8)));
        b.push_back((uint8_t)vPid);
        b.push_back(0xF0);
        b.push_back(0);
        if (audioPrograms_ & (1ull << mf)) {
            const int stype = audioStreamType_[mf] ? audioStreamType_[mf] : 0x0F;
            b.push_back((uint8_t)stype);
            b.push_back((uint8_t)(0xE0 | (aPid >> 8)));
            b.push_back((uint8_t)aPid);
            if (stype == 0x14) {   // DRA: registration descriptor "DRA1"
                b.push_back(0xF0);
                b.push_back(6);
                b.push_back(0x05);
                b.push_back(4);
                b.push_back('D');
                b.push_back('R');
                b.push_back('A');
                b.push_back('1');
            } else {
                b.push_back(0xF0);
                b.push_back(0);
            }
        }
        psi(pmtPid, 0x02, mf, pmtVersion_, b);
    }
}

void MfsToTs::emitPes(int pid, int streamId, const std::vector<uint8_t>& es, int64_t pts) {
    std::vector<uint8_t> p{0x00, 0x00, 0x01, (uint8_t)streamId, 0, 0, 0x84, 0, 0};
    if (pts >= 0) {
        p[7] = 0x80;
        p[8] = 5;
        putPts(p, 2, pts);
    }
    p.insert(p.end(), es.begin(), es.end());
    const size_t len = p.size() - 6;
    if (len <= 0xFFFF) {
        p[4] = (uint8_t)(len >> 8);
        p[5] = (uint8_t)len;
    } else {
        p[4] = p[5] = 0;   // unbounded
    }
    emit(pid, p.data(), p.size(), pts >= 0 ? (pts << 9) : -1);
}

bool MfsToTs::feedFrame(const uint8_t* mfs, size_t n) {
    const MfsHead head = parseMfs(mfs, n);
    if (!head.total) return false;
    if ((size_t)head.total + (size_t)head.payload > n) return false;
    if (mfFilter_ >= 0 && head.mfId != mfFilter_) return true;   // ignored but valid
    if (head.mfId == 0) return true;                             // control tables: not remuxed yet
    st_.frames++;
    if (head.mfId >= 0 && head.mfId < 64) st_.mfIdMask |= (1ull << head.mfId);

    // Subframe lengths from the header bit-stream again (parseMfs only summed them).
    int bp = 40;
    takeBits(mfs, bp, 5);
    takeBits(mfs, bp, 5);
    takeBits(mfs, bp, 6);
    takeBits(mfs, bp, 2);
    const int next = takeBits(mfs, bp, 1);
    takeBits(mfs, bp, 3);
    takeBits(mfs, bp, 2);
    for (int i = 0; i < 6; i++) takeBits(mfs, bp, 4);
    takeBits(mfs, bp, 4);
    const int nsf = takeBits(mfs, bp, 4);
    std::vector<int> lens(nsf);
    for (int s = 0; s < nsf; s++) lens[s] = takeBits(mfs, bp, 24);
    if (next) takeBits(mfs, bp, 40);

    const uint8_t* cur = mfs + head.total;
    bool tablesDue = false;
    for (int s = 0; s < nsf; s++) {
        const int L = lens[s];
        if (L <= 0) continue;
        const SubHead sh = parseSub(cur, (size_t)L);
        if (!sh.ok) {
            cur += L;
            continue;
        }
        st_.subframes++;
        const uint8_t* body = cur + sh.headerBytes;
        const bool haveVid = sh.vidLen > 0 && (sh.vidAlgo < 0 || sh.vidAlgo == 1);
        const bool haveAud = sh.audLen > 0 && sh.audAlgo >= 0 && sh.audAlgo <= 2;
        if (!haveVid && !haveAud) {
            cur += L;
            continue;
        }
        bool emitted = false;
        if (haveVid) {
            std::vector<VidUnit> units;
            std::vector<std::vector<uint8_t>> parts;
            if (parseVideoSection(body, (size_t)sh.vidLen, sh.startTime, units, parts)) {
                if (!(programs_ & (1ull << head.mfId))) {
                    programs_ |= (1ull << head.mfId);
                    pmtVersion_ = (pmtVersion_ + 1) & 31;
                    tablesDue = true;
                }
                if (tablesDue) {
                    emitTables();
                    tablesDue = false;
                }
                const int vPid = 0x100 + head.mfId;
                for (size_t ui = 0; ui < units.size(); ui++) {
                    std::vector<std::vector<uint8_t>> rtp;
                    if (!muxPayloads(parts[ui].data(), parts[ui].size(), 0, rtp)) continue;
                    std::vector<uint8_t> au = depacketizeH264(rtp);
                    if (au.empty()) continue;
                    emitPes(vPid, 0xE0, au, units[ui].pts);
                    st_.videoAus++;
                    emitted = true;
                }
            }
        }
        if (haveAud) {
            std::vector<AudUnit> units;
            std::vector<std::vector<uint8_t>> parts;
            if (parseAudioSection(body + sh.vidLen, (size_t)sh.audLen, sh.startTime, units, parts)) {
                const int aPid = 0x180 + head.mfId;
                const int stype = (sh.audAlgo == 0) ? 0x14 : 0x0F;
                bool any = false;
                for (size_t ui = 0; ui < units.size(); ui++) {
                    std::vector<std::vector<uint8_t>> rtp;
                    if (!muxPayloads(parts[ui].data(), parts[ui].size(), 1, rtp)) continue;
                    for (const auto& pay : rtp) {
                        std::vector<uint8_t> es = audioEsFromMode2(pay.data(), pay.size(), sh.audAlgo);
                        if (es.empty()) continue;
                        // DRA elementary stream must contain 0x7FFF sync; skip empty/non-sync scraps
                        if (stype == 0x14 && (es.size() < 6 || es[0] != 0x7F || es[1] != 0xFF)) continue;
                        if (!(programs_ & (1ull << head.mfId))) {
                            programs_ |= (1ull << head.mfId);
                            pmtVersion_ = (pmtVersion_ + 1) & 31;
                            tablesDue = true;
                        }
                        if (!(audioPrograms_ & (1ull << head.mfId)) || audioStreamType_[head.mfId] != stype) {
                            audioPrograms_ |= (1ull << head.mfId);
                            audioStreamType_[head.mfId] = stype;
                            pmtVersion_ = (pmtVersion_ + 1) & 31;
                            tablesDue = true;
                        }
                        if (tablesDue) {
                            emitTables();
                            tablesDue = false;
                        }
                        emitPes(aPid, 0xC0, es, units[ui].pts);
                        st_.audioAus++;
                        any = true;
                        emitted = true;
                    }
                }
                (void)any;
            }
        }
        // Re-emit PAT/PMT every so often so a late-joining player finds them.
        if (emitted && ((st_.videoAus + st_.audioAus) & 0x1F) == 1) emitTables();
        cur += L;
    }
    return true;
}

} // namespace dect2::cmmb
