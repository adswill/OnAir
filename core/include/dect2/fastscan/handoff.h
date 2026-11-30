// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hand-off state machine of a hunt: Sweeping -> Confirming (a candidate, the proof deadline runs) -> Parked (proven: the radio is retuned
// live to the channel and the decoder gets the pre-roll, then live IQ) -> Hang (carrier gone: wait the hang time) -> Sweeping again.
// A candidate with no proof by its deadline goes back to Sweeping at once (never stops the sweep). Pure logic, no radio: tests/fastscan/test_handoff.cpp.
#pragma once
#include <complex>
#include <string>
#include <vector>

namespace dect2 {
namespace fastscan {

class Handoff {
public:
    enum State { Idle, Sweeping, Confirming, Parked, Hang };
    enum Act { None, Park, Resume };   // Park: retune live to freqHz() and feed takePreroll() then live IQ to the decoder of mode(); Resume: continue the sweep
    double hangSec = 1.5;   // the reply on the same frequency is still heard

    State state() const { return st_; }
    double freqHz() const { return freq_; }
    const std::string& mode() const { return mode_; }
    int falseCandidates() const { return falses_; }
    void start() { st_ = Sweeping; falses_ = 0; }
    void stop() { st_ = Idle; }
    // stage 1 found something: the proof is due at now + deadlineSec
    void candidate(double now, double freqHz, double deadlineSec) {
        if (st_ != Sweeping) return;
        st_ = Confirming; freq_ = freqHz; due_ = now + deadlineSec;
    }
    // stage 2 proved the mode: park (the caller tunes and feeds the pre-roll)
    Act proof(double now, const std::string& modeId, std::vector<std::complex<float>> preroll) {
        if (st_ != Confirming) return None;
        (void)now;
        st_ = Parked; mode_ = modeId; pre_ = std::move(preroll);
        return Park;
    }
    std::vector<std::complex<float>> takePreroll() { return std::move(pre_); }
    // once per look / frame. carrier: the parked channel still carries the signal (squelch open, frames arriving)
    Act tick(double now, bool carrier) {
        switch (st_) {
        case Confirming:
            if (now >= due_) { st_ = Sweeping; falses_++; return Resume; }   // no proof in time: a false candidate, the sweep continues
            break;
        case Parked:
            if (!carrier) { st_ = Hang; hangEnd_ = now + hangSec; }
            break;
        case Hang:
            if (carrier) st_ = Parked;
            else if (now >= hangEnd_) { st_ = Sweeping; return Resume; }
            break;
        default: break;
        }
        return None;
    }
    // The decoder of a hunted mode: the engine mode key the hand-off switches to (empty: stay in the demodulator that is on).
    // Each key is the mode's modeKey() in app/scan/scanner_ui.cpp: the row's subId, or else the ModeTuning id of its engine standard.
    static std::string decoderKey(const std::string& huntId) {
        if (huntId == "pocsag" || huntId == "dmr" || huntId == "p25" || huntId == "nxdn") return huntId;
        if (huntId == "am" || huntId == "flex") return huntId;
        if (huntId == "aprs") return "packet";     // APRS / AX.25 row, engine standard 26
        if (huntId == "ysf") return "fusion";      // Yaesu Fusion row, engine standard 130
        if (huntId == "ais" || huntId == "m17" || huntId == "dstar" || huntId == "tetra" || huntId == "dpmr") return huntId;
        if (huntId == "ble" || huntId == "adsb") return huntId;
        if (huntId == "acars" || huntId == "vdl2" || huntId == "hfdl") return huntId;
        if (huntId == "lora") return "loraraw";           // the LoRa (raw) monitor (sig_known.cpp)
        if (huntId == "meshtastic") return "meshtastic";
        if (huntId == "nfm") return "twowayfm";          // the general receiver in narrow FM
        if (huntId == "wfm") return "fm";                // the broadcast FM receiver
        return "";
    }
private:
    State st_ = Idle;
    double freq_ = 0, due_ = 0, hangEnd_ = 0;
    int falses_ = 0;
    std::string mode_;
    std::vector<std::complex<float>> pre_;
};

}  // namespace fastscan
}  // namespace dect2
