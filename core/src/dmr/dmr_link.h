// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DMR link layer of the receiver: frame sync search on the demodulated symbols, time slot tracking, burst decoding and the call logic.
// Input is the output of the matched filter at 48 kHz in Hz (ten samples per symbol), one sample at a time. Internal to the DMR receiver.
#pragma once
#include "dect2/dmr/dmr_fec.h"
#include "dect2/dmr/dmr_proto.h"
#include "dect2/dmr/dmr_tel.h"
#include "dect2/voice/sym_eq.h"
#include "dect2/voice/heard_ids.h"
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace dect2 {
namespace dmr {

class Link {
public:
    Link();
    void reset();                                   // forget the signal; keeps nothing but the counters of telemetry that must not restart
    void push(float y);                             // one sample of the matched filter output
    // after a call to push(): Hz by which the demodulator should move its oscillator (taken once)
    double takeNcoDelta() { const double d = ncoDelta_; ncoDelta_ = 0; return d; }
    void setLog(std::function<void(const std::string&)> cb) { log_ = std::move(cb); }
    // fills everything the link knows; the front end adds its own measurements
    void snapshot(DmrTelemetry& t) const;
    double nowSec() const { return (double)n_ / 48000.0; }
    // a voice callback for a later vocoder: slot, burst position 0..5 (A..F), 216 bits VS(215)..VS(0)
    std::function<void(int, int, const Bits&)> onVoiceBurst;
    // inside onVoiceBurst: the reliability (0..255) of each of the 216 bits just delivered, from the soft symbols (for the soft vocoder frame FEC)
    uint64_t equalisedBursts() const { return eqBursts_; }   // bursts the symbol equaliser opened (it only works when the eye is closed)
    const uint8_t* voiceReliability() const { return voiceRel_; }
    // Burst timing for the transmitter's slot sync (dmr_slot_sync.h): the centre (seconds of nowSec()) of a burst, its family (0 base station,
    // 1 mobile, 2 direct), its slot (1 or 2 from a clean CACH TC, 0 not known) and the CACH access type (1 busy, 0 idle, -1 none). Base-station
    // bursts are reported only behind a CACH whose TACT decoded without a correction.
    std::function<void(double centreSec, int family, int slot, int at)> onBurstTiming;
    // the call on this slot (1 or 2) is marked private/encrypted by its service options: its voice must not be decoded
    bool slotEncrypted(int slot) const { for (const auto& t : tr_) if (t.inCall && slotOf(t) == slot && t.call.privacy) return true; return false; }
    // the call on this slot as the voice monitor lists it (voice_monitor.h): IDs, kind, flags, colour code, bit error rate (-1 not known)
    struct VoiceCtx { bool inCall = false; uint32_t src = 0, dst = 0; int kind = 0; bool emergency = false, privacy = false; int cc = -1; float ber = -1.f; std::string alias; };
    VoiceCtx slotContext(int slot) const {
        VoiceCtx v;
        for (const auto& t : tr_) {
            if (!t.used || slotOf(t) != slot || !t.inCall) continue;
            v.inCall = true; v.src = t.call.idsKnown ? t.call.src : 0; v.dst = t.call.idsKnown ? t.call.dst : 0; v.kind = t.call.kind;
            v.emergency = t.call.emergency; v.privacy = t.call.privacy; v.cc = t.cc >= 0 ? t.cc : cc_;
            v.ber = t.berDen > 50 ? (float)(t.berNum / t.berDen) : -1.f;
            v.alias = !t.call.alias.empty() ? t.call.alias : t.alias;
            break;
        }
        return v;
    }
    uint64_t samples() const { return n_; }
    double cfoResidualHz() const;                   // offset the slicer still corrects for
    bool locked() const;                            // at least one slot is being followed (a track has decoded bursts)
    void setCentre(double hz) { centre_ = hz; }   // the front end found the carrier this far from the tuned frequency (radio error), syncs are accepted around it
    void forgetCalibration();
    void dropTracks();                             // the front end changed the polarity: every track and calibration is wrong                      // the front end moved a long way: level calibrations from syncs seen before are not trusted
    // The front end replays the last `k` samples through the new oscillator (a carrier found a little late): forget the tracks and take the clock back
    // by k, so that the burst that already went by is found again and every time stays right.
    void rewind(uint64_t k);
    void shiftOffset(double hz);                    // the front end moved its oscillator by this much (up): the symbol levels move down by it
    // the call log and the messages stay through reset() (their times move back as the clock starts again); Clear and a loaded file set them
    void setLogs(std::vector<DmrCall> calls, std::vector<DmrMessage> msgs, uint64_t calls0) { tel_.callLog = std::move(calls); tel_.messages = std::move(msgs); tel_.calls = calls0; }

private:
    static constexpr int kRingBits = 14;
    static constexpr size_t kRing = 1u << kRingBits, kMask = kRing - 1;
    static constexpr int kMaxTracks = 4;

    struct Cal { double off = 0, unit = kDevUnit; bool valid = false; };
    static constexpr double kDevUnit = 648.0;

    struct Assembler {                              // data message in progress
        bool active = false;
        DataHeader hdr;
        int dt = 0;                                 // data type of the blocks
        std::vector<uint8_t> bytes;
        int got = 0, bad = 0, fecErrors = 0;
        double startSec = 0;
        bool confirmed = false;
        bool crcAllOk = true;
        std::vector<uint8_t> prop;                  // a proprietary header after the first one (#335): its ten octets, counted as a block
    };

    struct Track {
        bool used = false, confirmed = false, probe = false;
        int family = -1;                            // 0 base station, 1 mobile, 2 direct mode
        int slot = 0;                               // 1 or 2 (0 not known)
        int tcVote[2] = {0, 0};                     // clean CACH reports of the TDMA channel bit, for slot 1 and slot 2 (base station)
        double nextT0 = 0, period = 2880;
        double lastAnchor = -1;                     // t0 of the last burst whose sync re-timed the track
        int hits = 0, misses = 0, tentativeOk = 0, voiceRun = 0;
        double birthRho = 0;
        int lastSync = -1;                          // the sync pattern of the last anchor (the equaliser's training word)
        symeq::SymEq eq;                            // simulcast / multipath equaliser of this transmission (voice/sym_eq.h)
        Cal cal;
        int cc = -1;
        int vpos = -1;                              // voice burst position of the last voice burst, -1 none
        uint64_t lastVoiceSample = 0;
        int lcHave = 0;
        uint64_t embPendKey = 0; bool embPendSet = false;   // the last embedded LC (IDs + service options), to confirm risky changes
        Bits lcFrag[4];
        TalkerAlias ta;
        Assembler msg;
        // call state
        bool inCall = false;
        DmrCall call;
        std::string lastBurst;
        int state = 0;                              // as DmrSlot::state
        uint64_t bursts = 0;
        double errEma = 0.3, berNum = 0, berDen = 0;
        int sinceVoice = 0;                         // bursts since the last voice burst
        uint64_t lastCsbkKey = 0;
        double lastCsbkSec = -10;
        uint64_t lastTermKey = 0;                   // the call a terminator ended, to recognise the repeats of hang time
        double lastTermSec = -100;
        double lastSeenSec = 0;
        std::string alias;
    };

    // ---- sync search
    float ring_[kRing] = {};
    uint64_t n_ = 0;                                // samples pushed
    float tmpl_[5][24];
    int patVoice_[5], patData_[5];
    float rho_[5][5] = {};                          // the last five correlation values per pattern
    void searchSync();
    float at(uint64_t i) const { return ring_[i & kMask]; }
    float interp(double pos) const;                 // cubic interpolation of the ring at a (fractional) sample position
    struct Cand { int pat = 0; bool voice = false; double pos = 0, rho = 0; };
    void onCandidate(const Cand& c);
    bool verifySync(int sync, double centre, double& A, double& b, int& diff) const;

    // ---- tracks
    Track tr_[kMaxTracks];
    Track* findTrack(double t0, double tol);
    Track* newTrack(int family, double t0, const Cal& cal, bool probe);
    void dropTrack(Track& t, const char* why);
    void runTracks();
    void decodeBurst(Track& t);

    struct Outcome {
        bool valid = false;                         // the burst had a recognised structure and passed its checks
        bool structure = false;                     // a sync or EMB was recognised even if the payload failed
        bool voice = false;
        bool data = false;
        int dt = -1;
    };
    Outcome decodeData(Track& t, const Bits& burst, const float* z, int sync, int cc, int dt);
    uint8_t voiceRel_[216] = {};
    uint64_t eqBursts_ = 0;
    voice::HeardIds heard_;   // radio and group IDs heard on this channel: repairs a voice header whose Reed-Solomon check failed
    void voiceBurst(Track& t, int pos, const Bits& burst, int lcss, const Bits& emb32, bool hadSync, const float* z);
    void handleCach(Track& t, const float* zc, double t0);

    // ---- calls and messages
    void startCall(Track& t, int kind, uint32_t src, uint32_t dst, uint8_t svc, bool late, bool idsKnown);
    void endCall(Track& t, bool terminated);
    void finishMessage(Track& t);
    void addLog(const DmrCall& c);
    void addMessage(const DmrMessage& m);
    void say(const std::string& s) { if (log_) log_(s); }
    void noteFec(Track& t, double errors, double bits, bool toCall = true);   // bit error statistics; `toCall`: the errors also count for the call
    int slotOf(const Track& t) const { return t.slot ? t.slot : 1; }

    // ---- calibration and statistics
    Cal globalCal_;
    double ncoDelta_ = 0;
    double nco_ = 0;                                // where the front end's oscillator is (the sum of what it was told), for the acceptance limit
    double centre_ = 0;                             // where the channel is believed to be (setCentre): the acceptance limit is around it
    std::function<void(const std::string&)> log_;
    dmr::CapPlus capPlus_;                          // Capacity Plus multi-block channel status (dmr_trunk.h)
    DmrTelemetry tel_;                              // counters and logs accumulate here
    std::vector<float> eye_;
    int cc_ = -1;
    int linkFamily_ = -1;
    double snrEma_ = 0;
    bool snrValid_ = false;
    double berNum_ = 0, berDen_ = 0;
    uint64_t lastLockSample_ = 0;
    DmrSlot lastSlot_[2];
    std::string cachInfo_;
    Bits shortLcPiece_[4];
    int shortLcHave_ = 0;
    double symPpm_ = 0;
    double devHz_ = 1944;
};

} // namespace dmr
} // namespace dect2
