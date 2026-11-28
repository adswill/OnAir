// CMMB (GY/T 220.2 / GY/Z 234): multiplex-frame demux to an MPEG-TS the TV player already
// consumes. TEMPORARY bridge until the UI has a native MFS path.
//
// Real IQ (QPSK business frames) carries Mode-2 multiplex blocks (0x55…) whose video payloads are
// RFC 3984 H.264. Audio algo (GY/Z 234): 0=DRA, 1=HE-AAC, 2=AAC; HE-AAC/AAC remux to ADTS in the TS;
// DRA (algo 0) remuxes as stream_type 0x14 + DRA1 when the Mode-2 RTP payload yields 0x7FFF frames.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

namespace dect2::cmmb {

struct MfsToTsStats {
    uint64_t frames = 0;       // CRC-valid multiplex frames fed
    uint64_t subframes = 0;    // subframe headers that CRC-checked
    uint64_t videoAus = 0;     // H.264 access units remuxed
    uint64_t audioAus = 0;     // audio access units remuxed (AAC ADTS or DRA)
    uint64_t tsPackets = 0;    // 188-byte packets emitted
    uint64_t mfIdMask = 0;     // bit i set when MF_ID i was seen with video/audio
};

// One remuxer: feed complete GY/T 220.2 multiplex frames; get 188-byte TS packets out.
class MfsToTs {
public:
    using Sink = std::function<void(const uint8_t* packet188)>;
    void setSink(Sink cb) { sink_ = std::move(cb); }
    // -1: every MF_ID that carries video; else only that identifier.
    void setMfFilter(int mfId) { mfFilter_ = mfId; }
    void reset();
    // Returns false when the buffer is not a CRC-valid multiplex frame.
    bool feedFrame(const uint8_t* mfs, size_t n);
    MfsToTsStats stats() const { return st_; }

private:
    Sink sink_;
    int mfFilter_ = -1;
    MfsToTsStats st_;
    int cc_[8192] = {};
    int pmtVersion_ = 0;
    uint64_t programs_ = 0;   // bit mask of MF_IDs already in the PAT
    uint64_t audioPrograms_ = 0;  // bit mask of MF_IDs that also carry remuxed audio
    int audioStreamType_[64] = {}; // 0x0F ADTS AAC or 0x14 DRA per MF_ID
    void emit(int pid, const uint8_t* d, size_t n, int64_t pcr = -1);
    void emitTables();
    void emitPes(int pid, int streamId, const std::vector<uint8_t>& es, int64_t pts);
};

// Parse helpers shared with diagnostics (Annex A CRC).
uint32_t mfsCrc32(const uint8_t* data, size_t n);
bool mfsHeaderOk(const uint8_t* p, size_t n, int* mfId, int* headerBytes, int* payloadBytes);

} // namespace dect2::cmmb
